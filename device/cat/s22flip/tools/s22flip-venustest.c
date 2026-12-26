// SPDX-License-Identifier: Apache-2.0
// Real V4L2 M2M hardware H.264 decode test for Cat S22 Flip (qcom-venus).
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static void dump_fmts(int fd, enum v4l2_buf_type type, const char *label) {
    struct v4l2_fmtdesc f;
    printf("  %s formats:\n", label);
    for (uint32_t i = 0; ; i++) {
        memset(&f, 0, sizeof(f));
        f.index = i; f.type = type;
        if (ioctl(fd, VIDIOC_ENUM_FMT, &f) < 0) break;
        printf("    [%u] %c%c%c%c (%s)\n", i,
               f.pixelformat & 0xff, (f.pixelformat >> 8) & 0xff,
               (f.pixelformat >> 16) & 0xff, (f.pixelformat >> 24) & 0xff,
               f.description);
    }
}

static int probe_dev(const char *path) {
    int fd = open(path, O_RDWR);
    if (fd < 0) { perror(path); return -1; }
    struct v4l2_capability cap;
    memset(&cap, 0, sizeof(cap));
    if (ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0)
        printf("%s: driver=%s card=%s caps=%#x\n", path, cap.driver, cap.card, cap.device_caps);
    dump_fmts(fd, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, "OUTPUT");
    dump_fmts(fd, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, "CAPTURE");
    close(fd);
    return 0;
}

static int alloc_cap(int fd, void **cmem, size_t *clen, uint32_t *cn_out) {
    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = 8; req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd, VIDIOC_REQBUFS, &req) < 0) { perror("CAP REQBUFS"); return -1; }
    if (req.count > 16) req.count = 16;
    *cn_out = req.count;
    for (uint32_t i = 0; i < req.count; i++) {
        struct v4l2_plane cpl; struct v4l2_buffer cb;
        memset(&cb, 0, sizeof(cb)); memset(&cpl, 0, sizeof(cpl));
        cb.type = req.type; cb.memory = req.memory; cb.index = i; cb.length = 1; cb.m.planes = &cpl;
        if (ioctl(fd, VIDIOC_QUERYBUF, &cb) < 0) { perror("CAP QUERYBUF"); return -1; }
        clen[i] = cpl.length;
        cmem[i] = mmap(NULL, cpl.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, cpl.m.mem_offset);
        if (cmem[i] == MAP_FAILED) { perror("cap mmap"); return -1; }
        memset(&cb, 0, sizeof(cb)); memset(&cpl, 0, sizeof(cpl));
        cb.type = req.type; cb.memory = req.memory; cb.index = i; cb.length = 1; cb.m.planes = &cpl;
        if (ioctl(fd, VIDIOC_QBUF, &cb) < 0) { perror("CAP QBUF"); return -1; }
    }
    return 0;
}

static int decode_test(const char *dev, const char *h264_path) {
    FILE *fp = fopen(h264_path, "rb");
    if (!fp) { perror(h264_path); return 1; }
    fseek(fp, 0, SEEK_END);
    long fsz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *bs = malloc(fsz);
    if (!bs || fread(bs, 1, fsz, fp) != (size_t)fsz) { fclose(fp); free(bs); return 1; }
    fclose(fp);
    printf("Testing H.264 HW decode: %ld bytes on %s\n", fsz, dev);

    int fd = open(dev, O_RDWR | O_NONBLOCK);
    if (fd < 0) { perror("open dec"); free(bs); return 1; }

    struct v4l2_event_subscription sub;
    memset(&sub, 0, sizeof(sub));
    sub.type = V4L2_EVENT_SOURCE_CHANGE;
    ioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &sub);
    sub.type = V4L2_EVENT_EOS;
    ioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &sub);

    struct v4l2_format out_fmt;
    memset(&out_fmt, 0, sizeof(out_fmt));
    out_fmt.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    out_fmt.fmt.pix_mp.width = 320;
    out_fmt.fmt.pix_mp.height = 240;
    out_fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_H264;
    out_fmt.fmt.pix_mp.num_planes = 1;
    out_fmt.fmt.pix_mp.plane_fmt[0].sizeimage = 1024 * 1024;
    if (ioctl(fd, VIDIOC_S_FMT, &out_fmt) < 0) { perror("OUT S_FMT"); return 1; }

    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = 2; req.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE; req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd, VIDIOC_REQBUFS, &req) < 0) { perror("OUT REQBUFS"); return 1; }

    struct v4l2_plane opl; struct v4l2_buffer ob;
    memset(&ob, 0, sizeof(ob)); memset(&opl, 0, sizeof(opl));
    ob.type = req.type; ob.memory = req.memory; ob.index = 0; ob.length = 1; ob.m.planes = &opl;
    if (ioctl(fd, VIDIOC_QUERYBUF, &ob) < 0) { perror("OUT QUERYBUF"); return 1; }
    size_t olen = opl.length;
    void *omem = mmap(NULL, olen, PROT_READ | PROT_WRITE, MAP_SHARED, fd, opl.m.mem_offset);
    if (omem == MAP_FAILED) { perror("out mmap"); return 1; }

    void *cmem[16] = {0}; size_t clen[16] = {0}; uint32_t cn = 0;
    if (alloc_cap(fd, cmem, clen, &cn) < 0) return 1;
    printf("initial CAP buffers=%u\n", cn);

    enum v4l2_buf_type t_out = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    enum v4l2_buf_type t_cap = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (ioctl(fd, VIDIOC_STREAMON, &t_cap) < 0) { perror("CAP STREAMON"); return 1; }
    if (ioctl(fd, VIDIOC_STREAMON, &t_out) < 0) { perror("OUT STREAMON"); return 1; }

    size_t send = (size_t)fsz > olen ? olen : (size_t)fsz;
    memcpy(omem, bs, send);
    memset(&ob, 0, sizeof(ob)); memset(&opl, 0, sizeof(opl));
    ob.type = t_out; ob.memory = V4L2_MEMORY_MMAP; ob.index = 0; ob.length = 1; ob.m.planes = &opl;
    opl.bytesused = (uint32_t)send;
    opl.length = (uint32_t)olen;
    if (ioctl(fd, VIDIOC_QBUF, &ob) < 0) { perror("OUT QBUF"); return 1; }

    struct v4l2_decoder_cmd dcmd;
    memset(&dcmd, 0, sizeof(dcmd));
    dcmd.cmd = V4L2_DEC_CMD_STOP;
    ioctl(fd, VIDIOC_DECODER_CMD, &dcmd);

    int decoded = 0, done = 0;
    uint32_t w = 320, h = 240;
    for (int iter = 0; iter < 50 && !done; iter++) {
        struct pollfd pfd = { .fd = fd, .events = POLLIN | POLLPRI | POLLOUT };
        int pr = poll(&pfd, 1, 2000);
        if (pr <= 0) { printf("poll timeout iter=%d decoded=%d\n", iter, decoded); break; }

        if (pfd.revents & POLLPRI) {
            struct v4l2_event ev;
            while (ioctl(fd, VIDIOC_DQEVENT, &ev) == 0) {
                if (ev.type == V4L2_EVENT_SOURCE_CHANGE) {
                    struct v4l2_format gf;
                    memset(&gf, 0, sizeof(gf));
                    gf.type = t_cap;
                    ioctl(fd, VIDIOC_G_FMT, &gf);
                    w = gf.fmt.pix_mp.width; h = gf.fmt.pix_mp.height;
                    printf("SOURCE_CHANGE -> %ux%u sizeimage=%u\n", w, h, gf.fmt.pix_mp.plane_fmt[0].sizeimage);
                    ioctl(fd, VIDIOC_STREAMOFF, &t_cap);
                    for (uint32_t i = 0; i < cn; i++) if (cmem[i]) { munmap(cmem[i], clen[i]); cmem[i] = NULL; }
                    memset(&req, 0, sizeof(req));
                    req.count = 0; req.type = t_cap; req.memory = V4L2_MEMORY_MMAP;
                    ioctl(fd, VIDIOC_REQBUFS, &req);
                    if (alloc_cap(fd, cmem, clen, &cn) < 0) return 1;
                    printf("reallocated CAP buffers=%u\n", cn);
                    ioctl(fd, VIDIOC_STREAMON, &t_cap);
                } else if (ev.type == V4L2_EVENT_EOS) {
                    printf("EVENT_EOS\n");
                    done = 1;
                }
            }
        }
        if (pfd.revents & POLLIN) {
            while (1) {
                struct v4l2_plane cpl; struct v4l2_buffer cb;
                memset(&cb, 0, sizeof(cb)); memset(&cpl, 0, sizeof(cpl));
                cb.type = t_cap; cb.memory = V4L2_MEMORY_MMAP; cb.length = 1; cb.m.planes = &cpl;
                if (ioctl(fd, VIDIOC_DQBUF, &cb) < 0) break;
                uint32_t bu = cpl.bytesused;
                uint8_t *p = cmem[cb.index];
                int nz = 0; uint64_t sum = 0;
                for (uint32_t i = 0; i < bu; i++) { if (p[i]) nz++; sum += p[i]; }
                if (decoded < 5 || (cb.flags & V4L2_BUF_FLAG_LAST))
                    printf("HW DECODED FRAME %d: idx=%u bytesused=%u nonzero=%d/%u mean=%.2f flags=%#x\n",
                           decoded, cb.index, bu, nz, bu, bu ? (double)sum / bu : 0.0, cb.flags);
                if (bu > 0 && nz > 0) decoded++;
                if (cb.flags & V4L2_BUF_FLAG_LAST) { done = 1; break; }
                memset(&cb, 0, sizeof(cb)); memset(&cpl, 0, sizeof(cpl));
                cb.type = t_cap; cb.memory = V4L2_MEMORY_MMAP; cb.index = cb.index;
                cb.length = 1; cb.m.planes = &cpl;
                ioctl(fd, VIDIOC_QBUF, &cb);
            }
        }
        if (pfd.revents & POLLOUT) {
            struct v4l2_plane tmp_pl; struct v4l2_buffer tmp_b;
            memset(&tmp_b, 0, sizeof(tmp_b)); memset(&tmp_pl, 0, sizeof(tmp_pl));
            tmp_b.type = t_out; tmp_b.memory = V4L2_MEMORY_MMAP; tmp_b.length = 1; tmp_b.m.planes = &tmp_pl;
            ioctl(fd, VIDIOC_DQBUF, &tmp_b);
        }
    }

    printf("TOTAL_HW_DECODED_FRAMES=%d\n", decoded);
    ioctl(fd, VIDIOC_STREAMOFF, &t_out);
    ioctl(fd, VIDIOC_STREAMOFF, &t_cap);
    close(fd);
    free(bs);
    return decoded > 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc >= 3) return decode_test(argv[1], argv[2]);
    probe_dev("/dev/video6");
    probe_dev("/dev/video7");
    return 0;
}
