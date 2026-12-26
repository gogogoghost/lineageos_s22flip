// SPDX-License-Identifier: Apache-2.0
// Minimal self-contained V4L2 media-graph + MPLANE RAW10 capture test for Cat S22 Flip.
// Usage: s22flip-camtest <rear|front> <out.ppm>

#include <errno.h>
#include <fcntl.h>
#include <linux/media.h>
#include <linux/v4l2-subdev.h>
#include <linux/videodev2.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static int xioctl(int fd, unsigned long req, void *arg) {
    int r;
    do { r = ioctl(fd, req, arg); } while (r == -1 && errno == EINTR);
    return r;
}

struct ent {
    uint32_t id;
    char name[32];
    char dev[64];
};

static struct ent g_ents[64];
static int g_nents = 0;

static int enum_entities(int mfd) {
    struct media_entity_desc ed;
    uint32_t id = 0;
    while (g_nents < 64) {
        memset(&ed, 0, sizeof(ed));
        ed.id = id | MEDIA_ENT_ID_FLAG_NEXT;
        if (xioctl(mfd, MEDIA_IOC_ENUM_ENTITIES, &ed) < 0)
            break;
        id = ed.id;
        g_ents[g_nents].id = ed.id;
        strncpy(g_ents[g_nents].name, ed.name, 31);
        g_ents[g_nents].dev[0] = 0;
        if (ed.type & MEDIA_ENT_T_DEVNODE || ed.type & MEDIA_ENT_T_V4L2_SUBDEV) {
            char sys[128], buf[64];
            for (int i = 0; i < 32; i++) {
                snprintf(sys, sizeof(sys), "/sys/class/video4linux/v4l-subdev%d/name", i);
                FILE *f = fopen(sys, "r");
                if (f) {
                    if (fgets(buf, sizeof(buf), f)) {
                        buf[strcspn(buf, "\r\n")] = 0;
                        if (strcmp(buf, ed.name) == 0)
                            snprintf(g_ents[g_nents].dev, 64, "/dev/v4l-subdev%d", i);
                    }
                    fclose(f);
                }
                snprintf(sys, sizeof(sys), "/sys/class/video4linux/video%d/name", i);
                f = fopen(sys, "r");
                if (f) {
                    if (fgets(buf, sizeof(buf), f)) {
                        buf[strcspn(buf, "\r\n")] = 0;
                        if (strcmp(buf, ed.name) == 0)
                            snprintf(g_ents[g_nents].dev, 64, "/dev/video%d", i);
                    }
                    fclose(f);
                }
            }
        }
        g_nents++;
    }
    return g_nents;
}

static struct ent *find_ent(const char *prefix) {
    for (int i = 0; i < g_nents; i++) {
        if (strncmp(g_ents[i].name, prefix, strlen(prefix)) == 0)
            return &g_ents[i];
    }
    return NULL;
}

static int reset_all_links(int mfd) {
    for (int i = 0; i < g_nents; i++) {
        struct media_links_enum le;
        struct media_link_desc links[16];
        memset(&le, 0, sizeof(le));
        memset(links, 0, sizeof(links));
        le.entity = g_ents[i].id;
        le.links = links;
        if (xioctl(mfd, MEDIA_IOC_ENUM_LINKS, &le) < 0)
            continue;
        for (int j = 0; j < 16; j++) {
            if (!links[j].source.entity)
                break;
            if (links[j].flags & MEDIA_LNK_FL_IMMUTABLE)
                continue;
            if (links[j].flags & MEDIA_LNK_FL_ENABLED) {
                links[j].flags &= ~MEDIA_LNK_FL_ENABLED;
                xioctl(mfd, MEDIA_IOC_SETUP_LINK, &links[j]);
            }
        }
    }
    return 0;
}

static int set_link(int mfd, uint32_t src_e, uint16_t src_p, uint32_t dst_e, uint16_t dst_p) {
    struct media_link_desc ld;
    memset(&ld, 0, sizeof(ld));
    ld.source.entity = src_e;
    ld.source.index = src_p;
    ld.source.flags = MEDIA_PAD_FL_SOURCE;
    ld.sink.entity = dst_e;
    ld.sink.index = dst_p;
    ld.sink.flags = MEDIA_PAD_FL_SINK;
    ld.flags = MEDIA_LNK_FL_ENABLED;
    if (xioctl(mfd, MEDIA_IOC_SETUP_LINK, &ld) < 0) {
        fprintf(stderr, "SETUP_LINK %u:%u->%u:%u failed: %s\n", src_e, src_p, dst_e, dst_p, strerror(errno));
        return -1;
    }
    return 0;
}

static int set_subdev_fmt(const char *dev, uint32_t pad, uint32_t code, uint32_t w, uint32_t h) {
    int fd = open(dev, O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "open %s failed: %s\n", dev, strerror(errno));
        return -1;
    }
    struct v4l2_subdev_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.which = V4L2_SUBDEV_FORMAT_ACTIVE;
    fmt.pad = pad;
    fmt.format.width = w;
    fmt.format.height = h;
    fmt.format.code = code;
    fmt.format.field = V4L2_FIELD_NONE;
    int r = xioctl(fd, VIDIOC_SUBDEV_S_FMT, &fmt);
    if (r < 0)
        fprintf(stderr, "S_FMT %s pad=%u %ux%u failed: %s\n", dev, pad, w, h, strerror(errno));
    else
        fprintf(stderr, "S_FMT %s pad=%u -> %ux%u code=0x%x\n", dev, pad, fmt.format.width, fmt.format.height, fmt.format.code);
    close(fd);
    return r;
}

static inline uint8_t clamp8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <rear|front> <out.ppm>\n", argv[0]);
        return 1;
    }
    int is_front = (strcmp(argv[1], "front") == 0);
    const char *sensor_pfx = is_front ? "gc02m2" : "gc5035";
    const char *csiphy_pfx = is_front ? "msm_csiphy1" : "msm_csiphy0";
    uint32_t w = is_front ? 1280 : 1296;
    uint32_t h = is_front ? 720 : 972;
    uint32_t mbus = 0x300f; /* MEDIA_BUS_FMT_SRGGB10_1X10 */

    int mfd = open("/dev/media0", O_RDWR);
    if (mfd < 0) { perror("open /dev/media0"); return 1; }
    int n = enum_entities(mfd);
    fprintf(stderr, "found %d media entities\n", n);

    struct ent *e_sen = find_ent(sensor_pfx);
    struct ent *e_phy = find_ent(csiphy_pfx);
    struct ent *e_csid = find_ent("msm_csid1");
    struct ent *e_ispif = find_ent("msm_ispif0");
    struct ent *e_vfe = find_ent("msm_vfe0_rdi0");
    struct ent *e_vid = find_ent("msm_vfe0_video0");
    if (!e_sen || !e_phy || !e_csid || !e_ispif || !e_vfe || !e_vid) {
        fprintf(stderr, "missing entity!\n");
        return 1;
    }
    fprintf(stderr, "pipeline: %s(%s)->%s(%s)->%s(%s)->%s(%s)->%s(%s)->%s(%s)\n",
            e_sen->name, e_sen->dev, e_phy->name, e_phy->dev,
            e_csid->name, e_csid->dev, e_ispif->name, e_ispif->dev,
            e_vfe->name, e_vfe->dev, e_vid->name, e_vid->dev);

    reset_all_links(mfd);
    if (set_link(mfd, e_phy->id, 1, e_csid->id, 0) < 0) return 1;
    if (set_link(mfd, e_csid->id, 1, e_ispif->id, 0) < 0) return 1;
    if (set_link(mfd, e_ispif->id, 1, e_vfe->id, 0) < 0) return 1;

    set_subdev_fmt(e_sen->dev, 0, mbus, w, h);
    set_subdev_fmt(e_phy->dev, 0, mbus, w, h);
    set_subdev_fmt(e_csid->dev, 0, mbus, w, h);
    set_subdev_fmt(e_ispif->dev, 0, mbus, w, h);
    set_subdev_fmt(e_vfe->dev, 0, mbus, w, h);

    int vfd = open(e_vid->dev, O_RDWR);
    if (vfd < 0) { perror("open video"); return 1; }

    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    fmt.fmt.pix_mp.width = w;
    fmt.fmt.pix_mp.height = h;
    fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_SRGGB10P;
    fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
    fmt.fmt.pix_mp.num_planes = 1;
    if (xioctl(vfd, VIDIOC_S_FMT, &fmt) < 0) { perror("VIDIOC_S_FMT"); return 1; }
    uint32_t bpl = fmt.fmt.pix_mp.plane_fmt[0].bytesperline;
    uint32_t sz = fmt.fmt.pix_mp.plane_fmt[0].sizeimage;
    fprintf(stderr, "VIDEO S_FMT: %ux%u bpl=%u size=%u\n",
            fmt.fmt.pix_mp.width, fmt.fmt.pix_mp.height, bpl, sz);

    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = 4;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(vfd, VIDIOC_REQBUFS, &req) < 0) { perror("REQBUFS"); return 1; }

    void *mems[4] = {0};
    size_t lens[4] = {0};
    for (uint32_t i = 0; i < req.count; i++) {
        struct v4l2_buffer buf;
        struct v4l2_plane pl;
        memset(&buf, 0, sizeof(buf));
        memset(&pl, 0, sizeof(pl));
        buf.type = req.type;
        buf.memory = req.memory;
        buf.index = i;
        buf.m.planes = &pl;
        buf.length = 1;
        if (xioctl(vfd, VIDIOC_QUERYBUF, &buf) < 0) { perror("QUERYBUF"); return 1; }
        lens[i] = pl.length;
        mems[i] = mmap(NULL, pl.length, PROT_READ | PROT_WRITE, MAP_SHARED, vfd, pl.m.mem_offset);
        if (mems[i] == MAP_FAILED) { perror("mmap"); return 1; }
        if (xioctl(vfd, VIDIOC_QBUF, &buf) < 0) { perror("QBUF"); return 1; }
    }

    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (xioctl(vfd, VIDIOC_STREAMON, &type) < 0) { perror("STREAMON"); return 1; }

    /* Grab 5th frame so sensor AE settles */
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    for (int k = 0; k < 5; k++) {
        struct v4l2_buffer buf;
        struct v4l2_plane pl;
        memset(&buf, 0, sizeof(buf));
        memset(&pl, 0, sizeof(pl));
        buf.type = type;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.m.planes = &pl;
        buf.length = 1;
        if (xioctl(vfd, VIDIOC_DQBUF, &buf) < 0) { perror("DQBUF"); return 1; }
        raw = mems[buf.index];
        raw_len = pl.bytesused ? pl.bytesused : lens[buf.index];
        fprintf(stderr, "frame %d: idx=%u bytesused=%zu seq=%u\n", k, buf.index, raw_len, buf.sequence);
        if (k < 4)
            xioctl(vfd, VIDIOC_QBUF, &buf);
    }

    /* Simple MIPI RAW10 -> 1/2-res RGB PPM (fast + verifies real image!) */
    uint32_t ow = w / 2, oh = h / 2;
    uint8_t *rgb = calloc((size_t)ow * oh * 3, 1);
    uint64_t sum = 0;
    int nz = 0;
    for (uint32_t y = 0; y < oh; y++) {
        const uint8_t *r0 = raw + (size_t)(y * 2) * bpl;
        const uint8_t *r1 = raw + (size_t)(y * 2 + 1) * bpl;
        for (uint32_t x = 0; x < ow; x++) {
            /* In MIPI RAW10 packed: 4 pixels = 5 bytes, MSBs in bytes 0..3 */
            uint32_t c0 = x * 2, c1 = x * 2 + 1;
            int p_r  = r0[(c0 / 4) * 5 + (c0 % 4)];
            int p_g1 = r0[(c1 / 4) * 5 + (c1 % 4)];
            int p_g2 = r1[(c0 / 4) * 5 + (c0 % 4)];
            int p_b  = r1[(c1 / 4) * 5 + (c1 % 4)];
            int g = (p_g1 + p_g2) / 2;
            uint8_t *o = rgb + ((size_t)y * ow + x) * 3;
            o[0] = clamp8(p_r * 2);
            o[1] = clamp8(g * 2);
            o[2] = clamp8(p_b * 2);
            sum += p_r + g + p_b;
            if (p_r || g || p_b) nz++;
        }
    }
    fprintf(stderr, "mean_raw8=%.2f nonzero_px=%d/%u\n", (double)sum / (3.0 * ow * oh), nz, ow * oh);

    FILE *fp = fopen(argv[2], "wb");
    if (!fp) { perror("fopen out"); return 1; }
    fprintf(fp, "P6\n%u %u\n255\n", ow, oh);
    fwrite(rgb, 1, (size_t)ow * oh * 3, fp);
    fclose(fp);

    xioctl(vfd, VIDIOC_STREAMOFF, &type);
    free(rgb);
    close(vfd);
    close(mfd);
    fprintf(stderr, "SAVED %s (%ux%u)\n", argv[2], ow, oh);
    return 0;
}
