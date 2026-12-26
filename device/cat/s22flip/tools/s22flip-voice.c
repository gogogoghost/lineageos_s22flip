// SPDX-License-Identifier: Apache-2.0
// Zero-dependency hostless QDSP6 CS-Voice (hw:0,3) audio keeper for Cat S22 Flip.
// Uses kernel ALSA ioctls directly so q6cvp/q6mvm (VoiceMMode1 "11C05000") keep
// the cellular vocoder linked to PRI_MI2S_RX (earpiece) or QUIN_MI2S_RX (AW88194A
// speaker) + TERT_MI2S_TX (internal mic).
//
// Usage: s22flip-voice [earpiece|speaker]
// Signals: SIGUSR1 -> earpiece, SIGUSR2 -> speaker, SIGTERM/SIGINT -> stop

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sound/asound.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_speaker = 0;
static volatile sig_atomic_t g_dirty = 0;

static void on_stop(int s) { (void)s; g_stop = 1; }
static void on_ear(int s)  { (void)s; g_speaker = 0; g_dirty = 1; }
static void on_spk(int s)  { (void)s; g_speaker = 1; g_dirty = 1; }

static void set_ctl(int cfd, const char *name, long val) {
    struct snd_ctl_elem_id id;
    struct snd_ctl_elem_info info;
    struct snd_ctl_elem_value v;
    memset(&id, 0, sizeof(id));
    id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
    strncpy((char *)id.name, name, sizeof(id.name) - 1);
    memset(&info, 0, sizeof(info));
    info.id = id;
    if (ioctl(cfd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) return;
    memset(&v, 0, sizeof(v));
    v.id = id;
    if (info.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN || info.type == SNDRV_CTL_ELEM_TYPE_INTEGER) {
        for (unsigned i = 0; i < info.count && i < 128; i++)
            v.value.integer.value[i] = val;
    } else if (info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED) {
        for (unsigned i = 0; i < info.count && i < 128; i++)
            v.value.enumerated.item[i] = (unsigned)val;
    }
    (void)ioctl(cfd, SNDRV_CTL_IOCTL_ELEM_WRITE, &v);
}

static void set_ctl_enum(int cfd, const char *name, const char *item_name) {
    struct snd_ctl_elem_info info;
    memset(&info, 0, sizeof(info));
    info.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
    strncpy((char *)info.id.name, name, sizeof(info.id.name) - 1);
    if (ioctl(cfd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) return;
    if (info.type != SNDRV_CTL_ELEM_TYPE_ENUMERATED) return;
    unsigned items = info.value.enumerated.items;
    for (unsigned i = 0; i < items; i++) {
        info.value.enumerated.item = i;
        if (ioctl(cfd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) == 0 &&
            strcmp(info.value.enumerated.name, item_name) == 0) {
            set_ctl(cfd, name, (long)i);
            return;
        }
    }
}

static void apply_route(int cfd, int speaker) {
    set_ctl(cfd, "QUIN_MI2S_RX Audio Mixer MultiMedia1", 0);
    set_ctl(cfd, "PRI_MI2S_RX Audio Mixer MultiMedia3", 0);
    set_ctl(cfd, "MultiMedia2 Mixer TERT_MI2S_TX", 0);
    set_ctl_enum(cfd, "DEC1 MUX", "ADC1");
    set_ctl(cfd, "ADC1 Volume", 8);
    set_ctl(cfd, "CS-Voice Capture Mixer TERT_MI2S_TX", 1);
    if (speaker) {
        set_ctl(cfd, "PRI_MI2S_RX Voice Mixer CS-Voice", 0);
        set_ctl_enum(cfd, "EAR_S", "ZERO");
        set_ctl_enum(cfd, "RDAC2 MUX", "ZERO");
        set_ctl_enum(cfd, "RX1 MIX1 INP1", "ZERO");
        set_ctl(cfd, "QUIN_MI2S_RX Voice Mixer CS-Voice", 1);
        set_ctl(cfd, "Speaker Playback Volume", 85);
    } else {
        set_ctl(cfd, "QUIN_MI2S_RX Voice Mixer CS-Voice", 0);
        set_ctl_enum(cfd, "RX1 MIX1 INP1", "RX1");
        set_ctl_enum(cfd, "RDAC2 MUX", "RX1");
        set_ctl(cfd, "RX1 Digital Volume", 84);
        set_ctl_enum(cfd, "EAR_S", "Switch");
        set_ctl(cfd, "PRI_MI2S_RX Voice Mixer CS-Voice", 1);
    }
}

static void teardown_route(int cfd) {
    set_ctl(cfd, "PRI_MI2S_RX Voice Mixer CS-Voice", 0);
    set_ctl(cfd, "QUIN_MI2S_RX Voice Mixer CS-Voice", 0);
    set_ctl(cfd, "CS-Voice Capture Mixer TERT_MI2S_TX", 0);
    set_ctl_enum(cfd, "EAR_S", "ZERO");
    set_ctl_enum(cfd, "RDAC2 MUX", "ZERO");
    set_ctl_enum(cfd, "RX1 MIX1 INP1", "ZERO");
    set_ctl(cfd, "QUIN_MI2S_RX Audio Mixer MultiMedia1", 1);
    set_ctl(cfd, "PRI_MI2S_RX Audio Mixer MultiMedia3", 1);
    set_ctl(cfd, "MultiMedia2 Mixer TERT_MI2S_TX", 1);
}

static void set_mask_bit(struct snd_mask *m, unsigned bit) {
    m->bits[bit >> 5] |= (1u << (bit & 31));
}

static void set_interval(struct snd_interval *iv, unsigned min, unsigned max) {
    iv->min = min;
    iv->max = max;
    iv->integer = 1;
}

static int open_hostless(const char *path) {
    int fd = open(path, O_RDWR);
    if (fd < 0) return -1;

    struct snd_pcm_hw_params hp;
    memset(&hp, 0, sizeof(hp));
    for (int i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_MASK; i++)
        memset(&hp.masks[i], 0xff, sizeof(hp.masks[i]));
    for (int i = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; i <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; i++) {
        hp.intervals[i - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].min = 0;
        hp.intervals[i - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].max = ~0u;
    }
    hp.rmask = ~0u;
    memset(&hp.masks[SNDRV_PCM_HW_PARAM_ACCESS], 0, sizeof(struct snd_mask));
    set_mask_bit(&hp.masks[SNDRV_PCM_HW_PARAM_ACCESS], SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    memset(&hp.masks[SNDRV_PCM_HW_PARAM_FORMAT], 0, sizeof(struct snd_mask));
    set_mask_bit(&hp.masks[SNDRV_PCM_HW_PARAM_FORMAT], SNDRV_PCM_FORMAT_S16_LE);
    memset(&hp.masks[SNDRV_PCM_HW_PARAM_SUBFORMAT], 0, sizeof(struct snd_mask));
    set_mask_bit(&hp.masks[SNDRV_PCM_HW_PARAM_SUBFORMAT], SNDRV_PCM_SUBFORMAT_STD);
    set_interval(&hp.intervals[SNDRV_PCM_HW_PARAM_CHANNELS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], 1, 1);
    set_interval(&hp.intervals[SNDRV_PCM_HW_PARAM_RATE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], 8000, 8000);
    set_interval(&hp.intervals[SNDRV_PCM_HW_PARAM_PERIOD_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], 1024, 2048);
    set_interval(&hp.intervals[SNDRV_PCM_HW_PARAM_PERIODS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], 2, 4);

    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_REFINE, &hp) < 0) {
        fprintf(stderr, "%s HW_REFINE failed: %s\n", path, strerror(errno));
        close(fd);
        return -1;
    }
    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hp) < 0) {
        fprintf(stderr, "%s HW_PARAMS failed: %s\n", path, strerror(errno));
        close(fd);
        return -1;
    }

    struct snd_pcm_sw_params sp;
    memset(&sp, 0, sizeof(sp));
    sp.tstamp_mode = SNDRV_PCM_TSTAMP_NONE;
    sp.period_step = 1;
    sp.avail_min = 160;
    sp.start_threshold = 0;
    sp.stop_threshold = ~0ul >> 1;
    sp.boundary = ~0ul >> 1;
    (void)ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sp);

    if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0)
        fprintf(stderr, "%s PREPARE: %s\n", path, strerror(errno));
    if (ioctl(fd, SNDRV_PCM_IOCTL_START) < 0)
        fprintf(stderr, "%s START: %s\n", path, strerror(errno));
    return fd;
}

int main(int argc, char **argv) {
    signal(SIGTERM, on_stop);
    signal(SIGINT, on_stop);
    signal(SIGUSR1, on_ear);
    signal(SIGUSR2, on_spk);

    if (argc > 1 && strcmp(argv[1], "speaker") == 0) g_speaker = 1;

    int cfd = open("/dev/snd/controlC0", O_RDWR);
    if (cfd < 0) { perror("open controlC0"); return 1; }

    int pfd = -1, capfd = -1;
    g_dirty = 1;
    while (!g_stop) {
        if (g_dirty) {
            g_dirty = 0;
            if (pfd >= 0) { close(pfd); pfd = -1; }
            if (capfd >= 0) { close(capfd); capfd = -1; }
            apply_route(cfd, g_speaker);
            pfd = open_hostless("/dev/snd/pcmC0D3p");
            capfd = open_hostless("/dev/snd/pcmC0D3c");
            fprintf(stderr, "s22flip-voice route=%s pfd=%d cfd=%d\n",
                    g_speaker ? "speaker" : "earpiece", pfd, capfd);
            if (argc > 2 && strcmp(argv[2], "--test") == 0) {
                usleep(500000);
                break;
            }
        }
        usleep(200000);
    }

    if (pfd >= 0) close(pfd);
    if (capfd >= 0) close(capfd);
    teardown_route(cfd);
    close(cfd);
    return 0;
}
