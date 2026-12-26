// SPDX-License-Identifier: Apache-2.0
// Lightweight 128x128 SPI outer cover display clock & status daemon for Cat S22 Flip.
// - Stock-inspired minimal layout: weekday + battery %/icon, centered HH:MM, MM-DD.
// - Scales RGB565 luminance from the main screen backlight (remembering last non-zero
//   brightness so closing the lid does not collapse it to minimum).
// - Uses CLOCK_MONOTONIC, EVIOCGSW, edge detection, 80ms debounce, and clears fb1
//   when blanked to prevent spurious wake flashes while closed.

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define W 128
#define H 128
#define FB_DEV "/dev/graphics/fb1"
#define FB_BLANK "/sys/class/graphics/fb1/blank"
#define EXT_BL "/sys/class/leds/white:ext_backlight/brightness"
#define EXT_BL_MAX "/sys/class/leds/white:ext_backlight/max_brightness"
#define WAKE_LOCK "/sys/power/wake_lock"
#define WAKE_UNLOCK "/sys/power/wake_unlock"
#define WAKE_LOCK_NAME "s22flip_coverd\n"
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

static void write_str(const char *path, const char *val) {
    int fd = open(path, O_WRONLY);
    if (fd >= 0) {
        (void)write(fd, val, strlen(val));
        close(fd);
    }
}

static int64_t monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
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
    write_str(on ? WAKE_LOCK : WAKE_UNLOCK, WAKE_LOCK_NAME);
}

static void set_ext_bl(int pwm_val) {
    char buf[16];
    if (pwm_val <= 0) {
        write_str(EXT_BL, "0\n");
        return;
    }
    int ext_max = read_int(EXT_BL_MAX, 1);
    int out = (ext_max <= 1) ? 1 : ((pwm_val * ext_max) / 255);
    if (out < 1) out = 1;
    if (out > ext_max) out = ext_max;
    snprintf(buf, sizeof(buf), "%d\n", out);
    write_str(EXT_BL, buf);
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

    /* Ensure cover backlight is off, wakelock released, and fb1 is black on startup */
    set_ext_bl(0);
    hold_wakelock(0);
    clear_fb(fb_fd);

    int lid_fd = find_lid_fd();
    int lid_closed = read_lid_state(lid_fd);
    int bl_on = 0;
    int64_t bl_off_ms = 0;
    int last_min = -1;

    while (!g_stop) {
        int timeout_ms = 15000;
        if (bl_on && bl_off_ms > 0) {
            int64_t rem = bl_off_ms - monotonic_ms();
            if (rem <= 0) rem = 1;
            if (rem < timeout_ms) timeout_ms = (int)rem;
        } else if (lid_closed) {
            timeout_ms = 30000;
        }

        if (lid_fd >= 0) {
            struct pollfd pfd = { .fd = lid_fd, .events = POLLIN };
            int pr = poll(&pfd, 1, timeout_ms);
            if (pr > 0 && (pfd.revents & POLLIN)) {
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
                    if (new_val) {
                        /* Debounce Hall sensor 0 -> 1 close edge */
                        usleep(LID_DEBOUNCE_MS * 1000);
                        drain_lid_events(lid_fd);
                        if (read_lid_state(lid_fd)) {
                            lid_closed = 1;
                            cover_pwm = sample_cover_pwm(cover_pwm);
                            time_t now = time(NULL);
                            struct tm tm;
                            localtime_r(&now, &tm);
                            last_min = tm.tm_min;
                            hold_wakelock(1);
                            render_frame(fb_fd);
                            set_ext_bl(cover_pwm);
                            bl_on = 1;
                            bl_off_ms = monotonic_ms() + BL_TIMEOUT_SEC * 1000LL;
                        }
                    } else {
                        /* Debounce Hall sensor 1 -> 0 bounce while closed */
                        usleep(50 * 1000);
                        drain_lid_events(lid_fd);
                        if (!read_lid_state(lid_fd)) {
                            lid_closed = 0;
                            set_ext_bl(0);
                            clear_fb(fb_fd);
                            hold_wakelock(0);
                            bl_on = 0;
                            bl_off_ms = 0;
                        }
                    }
                }
            }
        } else {
            sleep(5);
            lid_fd = find_lid_fd();
            if (lid_fd >= 0) lid_closed = read_lid_state(lid_fd);
        }

        if (!lid_closed) {
            /* Track active main screen brightness while phone is open */
            cover_pwm = sample_cover_pwm(cover_pwm);
            continue;
        }

        if (bl_on) {
            int64_t mono = monotonic_ms();
            if (bl_off_ms > 0 && mono >= bl_off_ms) {
                set_ext_bl(0);
                clear_fb(fb_fd);
                hold_wakelock(0);
                bl_on = 0;
                bl_off_ms = 0;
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
    hold_wakelock(0);
    if (lid_fd >= 0) close(lid_fd);
    close(fb_fd);
    return 0;
}
