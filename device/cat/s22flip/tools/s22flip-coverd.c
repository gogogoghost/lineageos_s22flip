// SPDX-License-Identifier: Apache-2.0
// Lightweight 128x128 SPI outer cover display clock & status daemon for Cat S22 Flip.
// - Stock-inspired minimal layout: weekday + battery %/icon, centered HH:MM, MM-DD.
// - Scales RGB565 luminance from the main screen backlight (remembering last non-zero
//   brightness so closing the lid does not collapse it to minimum).
// - Uses CLOCK_BOOTTIME, EVIOCGSW, edge detection, 80ms debounce, wakelock held
//   immediately on close edge (with kernel safety timeout), and clears fb1
//   when blanked to prevent spurious wake flashes while closed.

#define LOG_TAG "s22flip-coverd"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/netlink.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __ANDROID__
#include <log/log.h>
#else
#define ALOGI(fmt, ...) fprintf(stderr, "I " LOG_TAG ": " fmt "\n", ##__VA_ARGS__)
#define ALOGW(fmt, ...) fprintf(stderr, "W " LOG_TAG ": " fmt "\n", ##__VA_ARGS__)
#endif

#define W 128
#define H 128
#define FB_DEV "/dev/graphics/fb1"
#define FB_BLANK "/sys/class/graphics/fb1/blank"
#define EXT_BL "/sys/class/leds/white:ext_backlight/brightness"
#define EXT_BL_MAX "/sys/class/leds/white:ext_backlight/max_brightness"
#define WAKE_LOCK "/sys/power/wake_lock"
#define WAKE_UNLOCK "/sys/power/wake_unlock"
/* 10s kernel safety timeout so the wakelock can never leak indefinitely. */
#define WAKE_LOCK_NAME "s22flip_coverd 10000000000\n"
#define WAKE_UNLOCK_NAME "s22flip_coverd\n"
#define MAIN_BL "/sys/class/backlight/backlight/brightness"
#define MAIN_BL_MAX "/sys/class/backlight/backlight/max_brightness"
#define BAT_CAP "/sys/class/power_supply/pm8916-bms-vm/capacity"
#define CHG_ON "/sys/class/power_supply/pm8916-lbc-chgr/online"

#define BL_TIMEOUT_SEC 6
#define LID_DEBOUNCE_MS 80
/* Cover PWM brightness range on 0..255 pwm-leds (tracked from main screen). */
#define PWM_MIN 20
#define PWM_MAX 110
#define PWM_DEFAULT 45

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s) { (void)s; g_stop = 1; }

struct glyph {
    char ch;
    uint8_t width;
    uint8_t rows[7];
};

static const struct glyph GLYPHS[] = {
    {'0', 5, {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
    {'1', 5, {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', 5, {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}},
    {'3', 5, {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}},
    {'4', 5, {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', 5, {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6', 5, {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}},
    {'7', 5, {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', 5, {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', 5, {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
    {':', 3, {0x00,0x04,0x04,0x00,0x04,0x04,0x00}},
    {'-', 5, {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'%', 5, {0x18,0x19,0x02,0x04,0x08,0x13,0x03}},
    {'+', 5, {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
    {'A', 5, {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'D', 5, {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}},
    {'E', 5, {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', 5, {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'H', 5, {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', 3, {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'M', 5, {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', 5, {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O', 5, {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'R', 5, {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', 5, {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', 5, {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', 5, {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'W', 5, {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
};

static const char *WEEKDAYS[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};

static const struct glyph *find_glyph(char c) {
    for (size_t i = 0; i < sizeof(GLYPHS) / sizeof(GLYPHS[0]); i++) {
        if (GLYPHS[i].ch == c) return &GLYPHS[i];
    }
    return NULL;
}

static int str_width(const char *s, int scale) {
    int w = 0;
    for (; *s; s++) {
        const struct glyph *g = find_glyph(*s);
        int gw = g ? g->width : 3;
        w += gw * scale;
        if (s[1]) w += scale;
    }
    return w;
}

static inline uint16_t rgb565_scaled(int r, int g, int b, int pct) {
    r = (r * pct) / 100;
    g = (g * pct) / 100;
    b = (b * pct) / 100;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static void draw_px(uint16_t *fb, int x, int y, uint16_t c) {
    if (x >= 0 && x < W && y >= 0 && y < H) fb[y * W + x] = c;
}

static void draw_str(uint16_t *fb, int x, int y, const char *s, int scale, uint16_t c) {
    for (; *s; s++) {
        const struct glyph *g = find_glyph(*s);
        int gw = g ? g->width : 3;
        if (g) {
            for (int r = 0; r < 7; r++) {
                uint8_t row = g->rows[r];
                for (int col = 0; col < 5; col++) {
                    if (row & (1 << (4 - col))) {
                        int ox = col - ((gw == 3) ? 1 : 0);
                        if (ox >= 0 && ox < gw) {
                            for (int dy = 0; dy < scale; dy++)
                                for (int dx = 0; dx < scale; dx++)
                                    draw_px(fb, x + ox * scale + dx, y + r * scale + dy, c);
                        }
                    }
                }
            }
        }
        x += (gw + 1) * scale;
    }
}

static int read_int(const char *path, int def) {
    FILE *f = fopen(path, "r");
    if (!f) return def;
    int v = def;
    if (fscanf(f, "%d", &v) != 1) v = def;
    fclose(f);
    return v;
}

static int write_str(const char *path, const char *val) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) {
        return -errno;
    }
    size_t len = strlen(val);
    ssize_t wr = write(fd, val, len);
    int err = (wr == (ssize_t)len) ? 0 : -(errno ? errno : EIO);
    close(fd);
    return err;
}

static int64_t boottime_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

/* Returns target PWM brightness (PWM_MIN..PWM_MAX) scaled from main backlight. */
static int sample_cover_pwm(int current_pwm) {
    int max_bl = read_int(MAIN_BL_MAX, 0);
    int cur_bl = read_int(MAIN_BL, -1);
    if (max_bl > 0 && cur_bl > 0) {
        if (cur_bl > max_bl) cur_bl = max_bl;
        int pwm = PWM_MIN + ((PWM_MAX - PWM_MIN) * cur_bl) / max_bl;
        if (pwm < PWM_MIN) pwm = PWM_MIN;
        if (pwm > PWM_MAX) pwm = PWM_MAX;
        return pwm;
    }
    return current_pwm;
}

static void hold_wakelock(int on) {
    int err = on ? write_str(WAKE_LOCK, WAKE_LOCK_NAME)
                 : write_str(WAKE_UNLOCK, WAKE_UNLOCK_NAME);
    if (err != 0) {
        ALOGW("wake_%s failed: %s (%d)", on ? "lock" : "unlock",
              strerror(-err), -err);
    } else {
        ALOGI("wake_%s ok", on ? "lock" : "unlock");
    }
}

static void set_ext_bl(int pwm_val) {
    char buf[16];
    int err;
    if (pwm_val <= 0) {
        err = write_str(EXT_BL, "0\n");
        if (err != 0) ALOGW("set_ext_bl(0) failed: %s (%d)", strerror(-err), -err);
        return;
    }
    int ext_max = read_int(EXT_BL_MAX, 1);
    int out = (ext_max <= 1) ? 1 : ((pwm_val * ext_max) / 255);
    if (out < 1) out = 1;
    if (out > ext_max) out = ext_max;
    snprintf(buf, sizeof(buf), "%d\n", out);
    err = write_str(EXT_BL, buf);
    if (err != 0) {
        ALOGW("set_ext_bl(%d/%d) failed: %s (%d)", out, ext_max,
              strerror(-err), -err);
    } else {
        ALOGI("set_ext_bl(%d/%d) ok", out, ext_max);
    }
}

static void clear_fb(int fb_fd) {
    uint16_t fb[W * H];
    memset(fb, 0, sizeof(fb));
    lseek(fb_fd, 0, SEEK_SET);
    (void)write(fb_fd, fb, sizeof(fb));
}

static void render_frame(int fb_fd) {
    uint16_t fb[W * H];
    memset(fb, 0, sizeof(fb));

    /* Clean stock-inspired palette; hardware PWM on GPIO12 controls backlight glow */
    uint16_t fg_main = rgb565_scaled(230, 235, 240, 100);
    uint16_t fg_dim  = rgb565_scaled(135, 180, 200, 100);
    uint16_t fg_bat  = rgb565_scaled(85, 220, 120, 100);
    uint16_t fg_low  = rgb565_scaled(235, 105, 85, 100);
    uint16_t fg_line = rgb565_scaled(55, 105, 120, 100);

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);

    char hhmm[8], date[16], bat[16];
    snprintf(hhmm, sizeof(hhmm), "%02d:%02d", tm.tm_hour, tm.tm_min);
    snprintf(date, sizeof(date), "%02d-%02d", tm.tm_mon + 1, tm.tm_mday);
    const char *wday = WEEKDAYS[(tm.tm_wday >= 0 && tm.tm_wday < 7) ? tm.tm_wday : 0];

    int cap = read_int(BAT_CAP, 0);
    int chg = read_int(CHG_ON, 0);
    if (cap < 0) cap = 0;
    if (cap > 100) cap = 100;
    snprintf(bat, sizeof(bat), "%d%%", cap);

    uint16_t bat_col = chg ? fg_bat : (cap <= 15 ? fg_low : fg_dim);

    /* Top status row: weekday on left, battery % + compact icon on right */
    draw_str(fb, 10, 9, wday, 1, fg_dim);

    int bx = 96, by = 8, bw = 20, bh = 9;
    int pct_w = str_width(bat, 1);
    draw_str(fb, bx - 4 - pct_w, 9, bat, 1, chg ? fg_bat : fg_dim);

    for (int x = bx; x < bx + bw; x++) {
        draw_px(fb, x, by, bat_col);
        draw_px(fb, x, by + bh - 1, bat_col);
    }
    for (int y = by; y < by + bh; y++) {
        draw_px(fb, bx, y, bat_col);
        draw_px(fb, bx + bw - 1, y, bat_col);
    }
    /* Battery terminal nub */
    for (int y = by + 2; y < by + bh - 2; y++) {
        draw_px(fb, bx + bw, y, bat_col);
        draw_px(fb, bx + bw + 1, y, bat_col);
    }
    int fill = ((bw - 4) * cap + 50) / 100;
    if (cap > 0 && fill == 0) fill = 1;
    if (fill > bw - 4) fill = bw - 4;
    for (int y = by + 2; y < by + bh - 2; y++)
        for (int x = bx + 2; x < bx + 2 + fill; x++)
            draw_px(fb, x, y, bat_col);

    /* Subtle top divider */
    for (int x = 10; x < W - 10; x++)
        fb[22 * W + x] = fg_line;

    /* Centered large HH:MM (narrow colon -> 108px wide at scale=4) */
    int tw = str_width(hhmm, 4);
    draw_str(fb, (W - tw) / 2, 42, hhmm, 4, fg_main);

    /* Centered MM-DD */
    int dw = str_width(date, 2);
    draw_str(fb, (W - dw) / 2, 82, date, 2, fg_dim);

    /* Subtle charging indicator bar near bottom only when charging */
    if (chg) {
        for (int y = 113; y <= 114; y++)
            for (int x = 36; x < W - 36; x++)
                fb[y * W + x] = fg_bat;
    }

    lseek(fb_fd, 0, SEEK_SET);
    (void)write(fb_fd, fb, sizeof(fb));
}

static int find_lid_fd(void) {
    for (int i = 0; i < 16; i++) {
        char path[64], name[64];
        snprintf(path, sizeof(path), "/sys/class/input/event%d/device/name", i);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        name[0] = 0;
        if (fgets(name, sizeof(name), f)) name[strcspn(name, "\r\n")] = 0;
        fclose(f);
        if (strstr(name, "gpio-keys")) {
            snprintf(path, sizeof(path), "/dev/input/event%d", i);
            return open(path, O_RDONLY | O_NONBLOCK);
        }
    }
    return -1;
}

static int read_lid_state(int lid_fd) {
    if (lid_fd < 0) return 0;
    unsigned long sw[(SW_MAX + 8 * sizeof(unsigned long)) / (8 * sizeof(unsigned long))];
    memset(sw, 0, sizeof(sw));
    if (ioctl(lid_fd, EVIOCGSW(sizeof(sw)), sw) < 0) return 0;
    return (sw[SW_LID / (8 * sizeof(unsigned long))] >> (SW_LID % (8 * sizeof(unsigned long)))) & 1;
}

static void drain_lid_events(int lid_fd) {
    struct input_event ev;
    while (read(lid_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        /* discard */
    }
}

static int open_uevent_fd(void) {
    int fd = socket(PF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK,
                    NETLINK_KOBJECT_UEVENT);
    if (fd < 0) {
        ALOGW("open netlink uevent failed: %s (%d)", strerror(errno), errno);
        return -1;
    }
    struct sockaddr_nl addr;
    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_pid = getpid();
    addr.nl_groups = 1;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ALOGW("bind netlink uevent failed: %s (%d)", strerror(errno), errno);
        close(fd);
        return -1;
    }
    return fd;
}

static int read_power_supply_uevent(int uevent_fd) {
    /* bit 0: any power_supply uevent, bit 1: specifically pm8916-lbc-chgr */
    int flags = 0;
    char buf[2048];
    for (;;) {
        ssize_t n = recv(uevent_fd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) break;
        buf[n] = '\0';
        int is_psu = 0, is_chgr = 0;
        for (ssize_t i = 0; i < n; ) {
            const char *tok = buf + i;
            if (strcmp(tok, "SUBSYSTEM=power_supply") == 0) is_psu = 1;
            else if (strcmp(tok, "POWER_SUPPLY_NAME=pm8916-lbc-chgr") == 0) is_chgr = 1;
            i += strlen(tok) + 1;
        }
        if (is_psu) flags |= 1;
        if (is_psu && is_chgr) flags |= 2;
    }
    return flags;
}

static void show_cover(int fb_fd, int *cover_pwm, int *wl_held, int *bl_on,
                       int64_t *bl_off_ms, int *last_min, const char *reason) {
    /* Always refresh kernel wakelock timeout on every show/extend event. */
    hold_wakelock(1);
    *wl_held = 1;
    *cover_pwm = sample_cover_pwm(*cover_pwm);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    *last_min = tm.tm_min;
    render_frame(fb_fd);
    set_ext_bl(*cover_pwm);
    *bl_on = 1;
    *bl_off_ms = boottime_ms() + BL_TIMEOUT_SEC * 1000LL;
    ALOGI("cover ON (%s) pwm=%d timeout=%ds", reason, *cover_pwm, BL_TIMEOUT_SEC);
}

static void hide_cover(int fb_fd, int *wl_held, int *bl_on, int64_t *bl_off_ms,
                       const char *reason) {
    set_ext_bl(0);
    clear_fb(fb_fd);
    usleep(20 * 1000);
    if (*wl_held) {
        hold_wakelock(0);
        *wl_held = 0;
    }
    *bl_on = 0;
    *bl_off_ms = 0;
    ALOGI("cover OFF (%s)", reason);
}

int main(int argc, char **argv) {
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);
    int oneshot = (argc > 1 && strcmp(argv[1], "--once") == 0);

    int fb_fd = open(FB_DEV, O_RDWR);
    if (fb_fd < 0) {
        perror("open " FB_DEV);
        return 1;
    }

    int cover_pwm = sample_cover_pwm(PWM_DEFAULT);
    write_str(FB_BLANK, "0\n");

    if (oneshot) {
        render_frame(fb_fd);
        set_ext_bl(cover_pwm);
        close(fb_fd);
        return 0;
    }

    /* Ensure cover backlight is off and fb1 is black on startup */
    set_ext_bl(0);
    clear_fb(fb_fd);

    int lid_fd = find_lid_fd();
    int uevent_fd = open_uevent_fd();
    int lid_closed = read_lid_state(lid_fd);
    int last_chg = read_int(CHG_ON, 0) ? 1 : 0;
    int bl_on = 0;
    int wl_held = 0;
    int64_t bl_off_ms = 0;
    int last_min = -1;
    ALOGI("started lid_fd=%d uevent_fd=%d lid_closed=%d chg=%d ext_max=%d cover_pwm=%d",
          lid_fd, uevent_fd, lid_closed, last_chg, read_int(EXT_BL_MAX, -1), cover_pwm);

    while (!g_stop) {
        int timeout_ms = 15000;
        if (bl_on && bl_off_ms > 0) {
            int64_t rem = bl_off_ms - boottime_ms();
            if (rem <= 0) rem = 1;
            if (rem < timeout_ms) timeout_ms = (int)rem;
        } else if (lid_closed) {
            timeout_ms = 30000;
        }

        if (lid_fd >= 0 || uevent_fd >= 0) {
            struct pollfd pfds[2];
            nfds_t nfds = 0;
            int lid_idx = -1, uev_idx = -1;
            if (lid_fd >= 0) {
                lid_idx = (int)nfds;
                pfds[nfds].fd = lid_fd;
                pfds[nfds].events = POLLIN;
                nfds++;
            }
            if (uevent_fd >= 0) {
                uev_idx = (int)nfds;
                pfds[nfds].fd = uevent_fd;
                pfds[nfds].events = POLLIN;
                nfds++;
            }
            int pr = poll(pfds, nfds, timeout_ms);
            if (pr > 0 && lid_idx >= 0 && (pfds[lid_idx].revents & POLLIN)) {
                int saw_lid = 0;
                int new_val = lid_closed;
                struct input_event ev;
                while (read(lid_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                    if (ev.type == EV_SW && ev.code == SW_LID) {
                        saw_lid = 1;
                        new_val = ev.value ? 1 : 0;
                    }
                }
                if (saw_lid && new_val != lid_closed) {
                    ALOGI("lid edge %d -> %d", lid_closed, new_val);
                    if (new_val) {
                        /* Grab wakelock BEFORE debounce so suspend cannot race us */
                        if (!wl_held) {
                            hold_wakelock(1);
                            wl_held = 1;
                        }
                        /* Debounce Hall sensor 0 -> 1 close edge */
                        usleep(LID_DEBOUNCE_MS * 1000);
                        drain_lid_events(lid_fd);
                        if (read_lid_state(lid_fd)) {
                            lid_closed = 1;
                            last_chg = read_int(CHG_ON, 0) ? 1 : 0;
                            show_cover(fb_fd, &cover_pwm, &wl_held, &bl_on,
                                       &bl_off_ms, &last_min, "lid close");
                        } else {
                            ALOGI("lid close rejected by debounce");
                            if (wl_held && !bl_on) {
                                hold_wakelock(0);
                                wl_held = 0;
                            }
                        }
                    } else {
                        /* Debounce Hall sensor 1 -> 0 bounce while closed */
                        usleep(50 * 1000);
                        drain_lid_events(lid_fd);
                        if (!read_lid_state(lid_fd)) {
                            lid_closed = 0;
                            hide_cover(fb_fd, &wl_held, &bl_on, &bl_off_ms,
                                       "lid open");
                        } else {
                            ALOGI("lid open rejected by debounce");
                        }
                    }
                }
            }
            if (pr > 0 && uev_idx >= 0 && (pfds[uev_idx].revents & POLLIN)) {
                int psu_flags = read_power_supply_uevent(uevent_fd);
                if (psu_flags) {
                    int new_chg = read_int(CHG_ON, 0) ? 1 : 0;
                    if (new_chg == last_chg && (psu_flags & 2)) {
                        /* Re-sample briefly in case online sysfs lagged behind uevent */
                        usleep(50 * 1000);
                        new_chg = read_int(CHG_ON, 0) ? 1 : 0;
                    }
                    if (new_chg != last_chg) {
                        last_chg = new_chg;
                        if (lid_closed) {
                            show_cover(fb_fd, &cover_pwm, &wl_held, &bl_on,
                                       &bl_off_ms, &last_min,
                                       new_chg ? "charger plug" : "charger unplug");
                        } else {
                            ALOGI("charger %s (lid open)",
                                  new_chg ? "plug" : "unplug");
                        }
                    } else if (psu_flags & 2) {
                        ALOGI("chgr uevent with chg=%d unchanged", new_chg);
                    }
                }
            }
        } else {
            sleep(5);
        }

        if (lid_fd < 0) {
            lid_fd = find_lid_fd();
            if (lid_fd >= 0) {
                lid_closed = read_lid_state(lid_fd);
                ALOGI("reopened lid_fd=%d lid_closed=%d", lid_fd, lid_closed);
            }
        }

        if (!lid_closed) {
            /* Track active main screen brightness and charger state while open */
            cover_pwm = sample_cover_pwm(cover_pwm);
            last_chg = read_int(CHG_ON, 0) ? 1 : 0;
            continue;
        }

        if (bl_on) {
            int64_t now_bt = boottime_ms();
            if (bl_off_ms > 0 && now_bt >= bl_off_ms) {
                char reason[48];
                snprintf(reason, sizeof(reason), "timeout, late=%lldms",
                         (long long)(now_bt - bl_off_ms));
                hide_cover(fb_fd, &wl_held, &bl_on, &bl_off_ms, reason);
            } else {
                time_t now = time(NULL);
                struct tm tm;
                localtime_r(&now, &tm);
                if (tm.tm_min != last_min) {
                    last_min = tm.tm_min;
                    render_frame(fb_fd);
                }
            }
        }
    }

    set_ext_bl(0);
    clear_fb(fb_fd);
    if (wl_held) hold_wakelock(0);
    if (uevent_fd >= 0) close(uevent_fd);
    if (lid_fd >= 0) close(lid_fd);
    close(fb_fd);
    return 0;
}
