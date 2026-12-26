// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "s22flip-camss"

#include "v4l2_camss.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <jpeglib.h>
#include <linux/media.h>
#include <linux/v4l2-subdev.h>
#include <linux/videodev2.h>
#include <log/log.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

namespace s22flip::cam {
namespace {

int xioctl(int fd, unsigned long req, void* arg) {
    int r;
    do {
        r = ioctl(fd, req, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

inline uint8_t clamp8(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

int64_t nowBoottimeNs() {
    struct timespec ts{};
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

constexpr uint32_t kMbusSrggb10 = 0x300f;  // MEDIA_BUS_FMT_SRGGB10_1X10
// Serialize camera HW access because both sensors share msm_csid1/ispif0/vfe0.
std::mutex g_camssHwLock;

}  // namespace

CamssDevice::CamssDevice(const CamInfo& info) : info_(info) {}

CamssDevice::~CamssDevice() {
    stop();
}

bool CamssDevice::available() const {
    if (access("/dev/media0", R_OK | W_OK) != 0) return false;
    char sys[128], buf[64];
    for (int i = 0; i < 32; i++) {
        std::snprintf(sys, sizeof(sys), "/sys/class/video4linux/v4l-subdev%d/name", i);
        FILE* f = std::fopen(sys, "r");
        if (!f) continue;
        bool match = false;
        if (std::fgets(buf, sizeof(buf), f)) {
            buf[std::strcspn(buf, "\r\n")] = 0;
            if (std::strncmp(buf, info_.sensorPrefix, std::strlen(info_.sensorPrefix)) == 0) {
                match = true;
            }
        }
        std::fclose(f);
        if (match) return true;
    }
    return false;
}

bool CamssDevice::enumEntities(int mfd) {
    ents_.clear();
    struct media_entity_desc ed{};
    uint32_t id = 0;
    while (ents_.size() < 64) {
        std::memset(&ed, 0, sizeof(ed));
        ed.id = id | MEDIA_ENT_ID_FLAG_NEXT;
        if (xioctl(mfd, MEDIA_IOC_ENUM_ENTITIES, &ed) < 0) break;
        id = ed.id;
        Entity e{};
        e.id = ed.id;
        std::strncpy(e.name, ed.name, sizeof(e.name) - 1);
        if (ed.type & (MEDIA_ENT_T_DEVNODE | MEDIA_ENT_T_V4L2_SUBDEV)) {
            char sys[128], buf[64];
            for (int i = 0; i < 32 && e.dev[0] == 0; i++) {
                std::snprintf(sys, sizeof(sys), "/sys/class/video4linux/v4l-subdev%d/name", i);
                if (FILE* f = std::fopen(sys, "r")) {
                    if (std::fgets(buf, sizeof(buf), f)) {
                        buf[std::strcspn(buf, "\r\n")] = 0;
                        if (std::strcmp(buf, ed.name) == 0) {
                            std::snprintf(e.dev, sizeof(e.dev), "/dev/v4l-subdev%d", i);
                        }
                    }
                    std::fclose(f);
                }
                if (e.dev[0]) break;
                std::snprintf(sys, sizeof(sys), "/sys/class/video4linux/video%d/name", i);
                if (FILE* f = std::fopen(sys, "r")) {
                    if (std::fgets(buf, sizeof(buf), f)) {
                        buf[std::strcspn(buf, "\r\n")] = 0;
                        if (std::strcmp(buf, ed.name) == 0) {
                            std::snprintf(e.dev, sizeof(e.dev), "/dev/video%d", i);
                        }
                    }
                    std::fclose(f);
                }
            }
        }
        ents_.push_back(e);
    }
    return !ents_.empty();
}

CamssDevice::Entity* CamssDevice::findEnt(const char* prefix) {
    size_t len = std::strlen(prefix);
    for (auto& e : ents_) {
        if (std::strncmp(e.name, prefix, len) == 0) return &e;
    }
    return nullptr;
}

void CamssDevice::resetAllLinks(int mfd) {
    for (const auto& e : ents_) {
        struct media_link_desc links[16];
        std::memset(links, 0, sizeof(links));
        struct media_links_enum le{};
        le.entity = e.id;
        le.links = links;
        if (xioctl(mfd, MEDIA_IOC_ENUM_LINKS, &le) < 0) continue;
        for (int j = 0; j < 16; j++) {
            if (!links[j].source.entity) break;
            if (links[j].flags & MEDIA_LNK_FL_IMMUTABLE) continue;
            if (links[j].flags & MEDIA_LNK_FL_ENABLED) {
                links[j].flags &= ~MEDIA_LNK_FL_ENABLED;
                xioctl(mfd, MEDIA_IOC_SETUP_LINK, &links[j]);
            }
        }
    }
}

bool CamssDevice::setLink(int mfd, uint32_t srcE, uint16_t srcP, uint32_t dstE, uint16_t dstP) {
    struct media_link_desc ld{};
    ld.source.entity = srcE;
    ld.source.index = srcP;
    ld.source.flags = MEDIA_PAD_FL_SOURCE;
    ld.sink.entity = dstE;
    ld.sink.index = dstP;
    ld.sink.flags = MEDIA_PAD_FL_SINK;
    ld.flags = MEDIA_LNK_FL_ENABLED;
    if (xioctl(mfd, MEDIA_IOC_SETUP_LINK, &ld) < 0) {
        ALOGE("SETUP_LINK %u:%u->%u:%u failed: %s", srcE, srcP, dstE, dstP, strerror(errno));
        return false;
    }
    return true;
}

bool CamssDevice::setSubdevFmt(const char* dev, uint32_t pad, uint32_t code,
                               uint32_t w, uint32_t h) {
    int fd = open(dev, O_RDWR);
    if (fd < 0) {
        ALOGE("open %s failed: %s", dev, strerror(errno));
        return false;
    }
    struct v4l2_subdev_format fmt{};
    fmt.which = V4L2_SUBDEV_FORMAT_ACTIVE;
    fmt.pad = pad;
    fmt.format.width = w;
    fmt.format.height = h;
    fmt.format.code = code;
    fmt.format.field = V4L2_FIELD_NONE;
    int r = xioctl(fd, VIDIOC_SUBDEV_S_FMT, &fmt);
    if (r < 0) {
        ALOGW("S_FMT %s pad=%u %ux%u failed: %s", dev, pad, w, h, strerror(errno));
    }
    close(fd);
    return r >= 0;
}

bool CamssDevice::start() {
    std::lock_guard<std::mutex> hwLk(g_camssHwLock);
    std::lock_guard<std::mutex> lk(mu_);
    if (streaming_) return true;

    mfd_ = open("/dev/media0", O_RDWR);
    if (mfd_ < 0) {
        ALOGE("open /dev/media0 failed: %s", strerror(errno));
        return false;
    }
    if (!enumEntities(mfd_)) {
        stopLocked();
        return false;
    }
    Entity* eSen = findEnt(info_.sensorPrefix);
    Entity* ePhy = findEnt(info_.csiphyPrefix);
    Entity* eCsid = findEnt("msm_csid1");
    Entity* eIspif = findEnt("msm_ispif0");
    Entity* eVfe = findEnt("msm_vfe0_rdi0");
    Entity* eVid = findEnt("msm_vfe0_video0");
    if (!eSen || !ePhy || !eCsid || !eIspif || !eVfe || !eVid) {
        ALOGE("missing pipeline entity for cam %d (%s)", info_.id, info_.sensorPrefix);
        stopLocked();
        return false;
    }

    resetAllLinks(mfd_);
    if (!setLink(mfd_, ePhy->id, 1, eCsid->id, 0) ||
        !setLink(mfd_, eCsid->id, 1, eIspif->id, 0) ||
        !setLink(mfd_, eIspif->id, 1, eVfe->id, 0)) {
        stopLocked();
        return false;
    }

    setSubdevFmt(eSen->dev, 0, kMbusSrggb10, info_.rawW, info_.rawH);
    setSubdevFmt(ePhy->dev, 0, kMbusSrggb10, info_.rawW, info_.rawH);
    setSubdevFmt(eCsid->dev, 0, kMbusSrggb10, info_.rawW, info_.rawH);
    setSubdevFmt(eIspif->dev, 0, kMbusSrggb10, info_.rawW, info_.rawH);
    setSubdevFmt(eVfe->dev, 0, kMbusSrggb10, info_.rawW, info_.rawH);

    sfd_ = open(eSen->dev, O_RDWR);
    initSensorControlsLocked();

    vfd_ = open(eVid->dev, O_RDWR);
    if (vfd_ < 0) {
        ALOGE("open %s failed: %s", eVid->dev, strerror(errno));
        stopLocked();
        return false;
    }

    struct v4l2_format fmt{};
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    fmt.fmt.pix_mp.width = info_.rawW;
    fmt.fmt.pix_mp.height = info_.rawH;
    fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_SRGGB10P;
    fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
    fmt.fmt.pix_mp.num_planes = 1;
    if (xioctl(vfd_, VIDIOC_S_FMT, &fmt) < 0) {
        ALOGE("VIDIOC_S_FMT failed: %s", strerror(errno));
        stopLocked();
        return false;
    }
    bpl_ = fmt.fmt.pix_mp.plane_fmt[0].bytesperline;

    struct v4l2_requestbuffers req{};
    req.count = 4;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(vfd_, VIDIOC_REQBUFS, &req) < 0 || req.count == 0) {
        ALOGE("VIDIOC_REQBUFS failed: %s", strerror(errno));
        stopLocked();
        return false;
    }

    bufs_.resize(req.count);
    for (uint32_t i = 0; i < req.count; i++) {
        struct v4l2_plane pl{};
        struct v4l2_buffer buf{};
        buf.type = req.type;
        buf.memory = req.memory;
        buf.index = i;
        buf.m.planes = &pl;
        buf.length = 1;
        if (xioctl(vfd_, VIDIOC_QUERYBUF, &buf) < 0) {
            ALOGE("QUERYBUF failed: %s", strerror(errno));
            stopLocked();
            return false;
        }
        bufs_[i].len = pl.length;
        bufs_[i].addr = mmap(nullptr, pl.length, PROT_READ | PROT_WRITE, MAP_SHARED, vfd_,
                             pl.m.mem_offset);
        if (bufs_[i].addr == MAP_FAILED) {
            bufs_[i].addr = nullptr;
            ALOGE("mmap failed: %s", strerror(errno));
            stopLocked();
            return false;
        }
        if (xioctl(vfd_, VIDIOC_QBUF, &buf) < 0) {
            ALOGE("QBUF failed: %s", strerror(errno));
            stopLocked();
            return false;
        }
    }

    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (xioctl(vfd_, VIDIOC_STREAMON, &type) < 0) {
        ALOGE("STREAMON failed: %s", strerror(errno));
        stopLocked();
        return false;
    }
    streaming_ = true;
    swGain_ = 1.0f;
    awbR_ = 1.0f;
    awbB_ = 1.0f;
    frameIdx_ = 0;
    rebuildLutsLocked();
    ALOGI("cam %d (%s) started %ux%u bpl=%u exp=%d[%d..%d] gain=%d[%d..%d]",
          info_.id, info_.sensorPrefix, info_.rawW, info_.rawH, bpl_,
          expCur_, expMin_, expMax_, gainCur_, gainMin_, gainMax_);
    return true;
}

void CamssDevice::initSensorControlsLocked() {
    hasExp_ = false;
    hasGain_ = false;
    expMin_ = expMax_ = expCur_ = 0;
    gainMin_ = gainMax_ = gainCur_ = 0;
    if (sfd_ < 0) return;

    struct v4l2_queryctrl qc{};
    qc.id = V4L2_CID_EXPOSURE;
    if (xioctl(sfd_, VIDIOC_QUERYCTRL, &qc) == 0 && qc.maximum > qc.minimum) {
        hasExp_ = true;
        expMin_ = qc.minimum;
        expMax_ = qc.maximum;
        struct v4l2_control c{.id = V4L2_CID_EXPOSURE};
        expCur_ = (xioctl(sfd_, VIDIOC_G_CTRL, &c) == 0) ? c.value : qc.default_value;
    }

    std::memset(&qc, 0, sizeof(qc));
    qc.id = V4L2_CID_ANALOGUE_GAIN;
    if (xioctl(sfd_, VIDIOC_QUERYCTRL, &qc) == 0 && qc.maximum > qc.minimum) {
        hasGain_ = true;
        gainMin_ = qc.minimum;
        gainMax_ = qc.maximum;
        struct v4l2_control c{.id = V4L2_CID_ANALOGUE_GAIN};
        gainCur_ = (xioctl(sfd_, VIDIOC_G_CTRL, &c) == 0) ? c.value : qc.default_value;
    }
}

void CamssDevice::rebuildLutsLocked() {
    // Optical black pedestal for GC5035 / GC02M2 is ~64 (10-bit) == ~16 (8-bit MSB).
    constexpr float kBlackLevel = 16.0f;
    constexpr float kNorm = 255.0f / (255.0f - kBlackLevel);
    constexpr float kInvGamma = 1.0f / 2.0f;

    auto build = [&](uint8_t* lut, float chGain) {
        const float total = swGain_ * chGain * kNorm;
        for (int i = 0; i < 256; i++) {
            float v = (static_cast<float>(i) - kBlackLevel) * total;
            if (v <= 0.0f) {
                lut[i] = 0;
            } else {
                float norm = std::min(v / 255.0f, 1.0f);
                lut[i] = clamp8(static_cast<int>(std::pow(norm, kInvGamma) * 255.0f + 0.5f));
            }
        }
    };
    build(lutR_, awbR_);
    build(lutG_, 1.0f);
    build(lutB_, awbB_);
}

void CamssDevice::updateAutoExposureLocked(float meanR, float meanG, float meanB) {
    // Substract black level (~16) to measure real scene brightness.
    constexpr float kBlackLevel = 16.0f;
    constexpr float kTargetLinear = 70.0f;  // ~134 after gamma 1/2.0
    const float sigG = std::max(0.0f, meanG - kBlackLevel);
    const float sigR = std::max(0.0f, meanR - kBlackLevel);
    const float sigB = std::max(0.0f, meanB - kBlackLevel);

    bool changed = false;

    // Hardware exposure / analog gain update every 4 frames so sensor settles.
    if ((frameIdx_ & 3) == 0 && (hasExp_ || hasGain_)) {
        float ratio = 1.0f;
        if (sigG < 1.0f) {
            ratio = 1.6f;
        } else if (sigG < 45.0f || sigG > 115.0f) {
            ratio = std::clamp(kTargetLinear / sigG, 0.55f, 1.8f);
        }

        if (ratio > 1.05f) {
            // Brighten: prefer exposure first, then analog gain.
            int32_t newExp = expCur_;
            if (hasExp_ && expCur_ < expMax_) {
                newExp = std::clamp(static_cast<int32_t>(std::max<float>(expCur_ * ratio, expCur_ + 8)),
                                    expMin_, expMax_);
                ratio /= static_cast<float>(std::max(1, newExp)) / static_cast<float>(std::max(1, expCur_));
            }
            if (hasExp_ && newExp != expCur_) {
                struct v4l2_control c{.id = V4L2_CID_EXPOSURE, .value = newExp};
                if (xioctl(sfd_, VIDIOC_S_CTRL, &c) == 0) expCur_ = newExp;
            }
            if (hasGain_ && ratio > 1.05f && gainCur_ < gainMax_) {
                int32_t step = std::max<int32_t>(1, (gainMax_ - gainMin_) / 16);
                int32_t newGain = std::clamp(
                        static_cast<int32_t>(std::max<float>(gainCur_ * ratio, gainCur_ + step)),
                        gainMin_, gainMax_);
                if (newGain != gainCur_) {
                    struct v4l2_control c{.id = V4L2_CID_ANALOGUE_GAIN, .value = newGain};
                    if (xioctl(sfd_, VIDIOC_S_CTRL, &c) == 0) gainCur_ = newGain;
                }
            }
        } else if (ratio < 0.95f) {
            // Darken: prefer lowering analog gain first, then exposure.
            int32_t newGain = gainCur_;
            if (hasGain_ && gainCur_ > gainMin_) {
                int32_t step = std::max<int32_t>(1, (gainMax_ - gainMin_) / 16);
                newGain = std::clamp(
                        static_cast<int32_t>(std::min<float>(gainCur_ * ratio, gainCur_ - step)),
                        gainMin_, gainMax_);
                ratio /= static_cast<float>(std::max(1, newGain)) / static_cast<float>(std::max(1, gainCur_));
            }
            if (hasGain_ && newGain != gainCur_) {
                struct v4l2_control c{.id = V4L2_CID_ANALOGUE_GAIN, .value = newGain};
                if (xioctl(sfd_, VIDIOC_S_CTRL, &c) == 0) gainCur_ = newGain;
            }
            if (hasExp_ && ratio < 0.95f && expCur_ > expMin_) {
                int32_t newExp = std::clamp(static_cast<int32_t>(std::min<float>(expCur_ * ratio, expCur_ - 8)),
                                            expMin_, expMax_);
                if (newExp != expCur_) {
                    struct v4l2_control c{.id = V4L2_CID_EXPOSURE, .value = newExp};
                    if (xioctl(sfd_, VIDIOC_S_CTRL, &c) == 0) expCur_ = newExp;
                }
            }
        }
    }

    // Gentle software fine gain (capped at 3.0x so dark noise stays dark black).
    if (sigG >= 2.0f) {
        float targetSw = std::clamp(kTargetLinear / sigG, 1.0f, 3.0f);
        float nextSw = swGain_ * 0.8f + targetSw * 0.2f;
        if (std::fabs(nextSw - swGain_) > 0.03f) {
            swGain_ = nextSw;
            changed = true;
        }
    } else if (swGain_ > 1.05f) {
        swGain_ = swGain_ * 0.7f + 1.0f * 0.3f;
        changed = true;
    }

    // Gentle gray-world AWB only when signal is meaningfully above black level.
    if (sigG >= 10.0f && sigR >= 4.0f && sigB >= 4.0f) {
        float tR = std::clamp(sigG / sigR, 0.75f, 1.45f);
        float tB = std::clamp(sigG / sigB, 0.75f, 1.45f);
        float nR = awbR_ * 0.85f + tR * 0.15f;
        float nB = awbB_ * 0.85f + tB * 0.15f;
        if (std::fabs(nR - awbR_) > 0.02f || std::fabs(nB - awbB_) > 0.02f) {
            awbR_ = nR;
            awbB_ = nB;
            changed = true;
        }
    }

    if (changed) rebuildLutsLocked();
}

void CamssDevice::stopLocked() {
    if (streaming_ && vfd_ >= 0) {
        enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        xioctl(vfd_, VIDIOC_STREAMOFF, &type);
        streaming_ = false;
    }
    for (auto& b : bufs_) {
        if (b.addr) munmap(b.addr, b.len);
    }
    bufs_.clear();
    if (sfd_ >= 0) {
        close(sfd_);
        sfd_ = -1;
    }
    if (vfd_ >= 0) {
        close(vfd_);
        vfd_ = -1;
    }
    if (mfd_ >= 0) {
        close(mfd_);
        mfd_ = -1;
    }
}

void CamssDevice::stop() {
    std::lock_guard<std::mutex> hwLk(g_camssHwLock);
    std::lock_guard<std::mutex> lk(mu_);
    stopLocked();
}

bool CamssDevice::grabRgb(RgbFrame* out) {
    std::lock_guard<std::mutex> lk(mu_);
    if (!streaming_ || vfd_ < 0 || !out) return false;

    struct pollfd pfd{};
    pfd.fd = vfd_;
    pfd.events = POLLIN;
    int pr = poll(&pfd, 1, 2000);
    if (pr <= 0) {
        ALOGW("cam %d poll timeout/err=%d", info_.id, pr);
        return false;
    }

    struct v4l2_plane pl{};
    struct v4l2_buffer buf{};
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.m.planes = &pl;
    buf.length = 1;
    if (xioctl(vfd_, VIDIOC_DQBUF, &buf) < 0) {
        ALOGW("cam %d DQBUF failed: %s", info_.id, strerror(errno));
        return false;
    }

    const uint8_t* raw = static_cast<const uint8_t*>(bufs_[buf.index].addr);
    const uint32_t ow = info_.halfW;
    const uint32_t oh = info_.halfH;
    out->w = ow;
    out->h = oh;
    out->timestampNs = nowBoottimeNs();
    out->rgb.resize(static_cast<size_t>(ow) * oh * 3);

    // Fast MIPI RAW10 packed SRGGB10P -> half-res RGB via precomputed
    // black-level-subtracted + AWB + gamma LUTs (4 pixels per 5 bytes).
    uint64_t sumR = 0, sumG = 0, sumB = 0;
    const uint8_t* lutR = lutR_;
    const uint8_t* lutG = lutG_;
    const uint8_t* lutB = lutB_;
    for (uint32_t y = 0; y < oh; y++) {
        const uint8_t* r0 = raw + static_cast<size_t>(y * 2) * bpl_;
        const uint8_t* r1 = raw + static_cast<size_t>(y * 2 + 1) * bpl_;
        uint8_t* dst = out->rgb.data() + static_cast<size_t>(y) * ow * 3;
        for (uint32_t x = 0; x < ow; x += 2) {
            // Two Bayer quads fit inside a single 5-byte MIPI RAW10 group!
            const size_t off = static_cast<size_t>(x >> 1) * 5;
            const int pR0 = r0[off], pG10 = r0[off + 1];
            const int pG20 = r1[off], pB0 = r1[off + 1];
            const int pG0 = (pG10 + pG20) >> 1;
            sumR += pR0;
            sumG += pG0;
            sumB += pB0;
            dst[0] = lutR[pR0];
            dst[1] = lutG[pG0];
            dst[2] = lutB[pB0];
            dst += 3;

            if (x + 1 < ow) {
                const int pR1 = r0[off + 2], pG11 = r0[off + 3];
                const int pG21 = r1[off + 2], pB1 = r1[off + 3];
                const int pG1 = (pG11 + pG21) >> 1;
                sumR += pR1;
                sumG += pG1;
                sumB += pB1;
                dst[0] = lutR[pR1];
                dst[1] = lutG[pG1];
                dst[2] = lutB[pB1];
                dst += 3;
            }
        }
    }

    const float invPx = 1.0f / static_cast<float>(static_cast<size_t>(ow) * oh);
    frameIdx_++;
    updateAutoExposureLocked(sumR * invPx, sumG * invPx, sumB * invPx);

    xioctl(vfd_, VIDIOC_QBUF, &buf);
    return true;
}

void CamssDevice::scaleRgb(const uint8_t* src, uint32_t sw, uint32_t sh,
                           uint8_t* dst, uint32_t dw, uint32_t dh) {
    if (sw == dw && sh == dh) {
        std::memcpy(dst, src, static_cast<size_t>(dw) * dh * 3);
        return;
    }
    for (uint32_t y = 0; y < dh; y++) {
        uint32_t sy = (y * sh) / dh;
        const uint8_t* srow = src + static_cast<size_t>(sy) * sw * 3;
        uint8_t* drow = dst + static_cast<size_t>(y) * dw * 3;
        for (uint32_t x = 0; x < dw; x++) {
            uint32_t sx = (x * sw) / dw;
            const uint8_t* sp = srow + sx * 3;
            drow[0] = sp[0];
            drow[1] = sp[1];
            drow[2] = sp[2];
            drow += 3;
        }
    }
}

void CamssDevice::rgbToYuv420(const uint8_t* rgb, uint32_t w, uint32_t h,
                              uint8_t* yPlane, int32_t yStride,
                              uint8_t* cbPlane, uint8_t* crPlane,
                              int32_t cStride, int32_t cPixelStride) {
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t* r = rgb + static_cast<size_t>(y) * w * 3;
        uint8_t* yp = yPlane + static_cast<size_t>(y) * yStride;
        for (uint32_t x = 0; x < w; x++) {
            int R = r[0], G = r[1], B = r[2];
            yp[x] = clamp8(((66 * R + 129 * G + 25 * B + 128) >> 8) + 16);
            r += 3;
        }
        if ((y & 1) == 0 && cbPlane && crPlane) {
            const uint8_t* r0 = rgb + static_cast<size_t>(y) * w * 3;
            uint8_t* urow = cbPlane + static_cast<size_t>(y / 2) * cStride;
            uint8_t* vrow = crPlane + static_cast<size_t>(y / 2) * cStride;
            for (uint32_t x = 0; x < w; x += 2) {
                int R = r0[0], G = r0[1], B = r0[2];
                urow[(x / 2) * cPixelStride] =
                        clamp8(((-38 * R - 74 * G + 112 * B + 128) >> 8) + 128);
                vrow[(x / 2) * cPixelStride] =
                        clamp8(((112 * R - 94 * G - 18 * B + 128) >> 8) + 128);
                r0 += 6;
            }
        }
    }
}

bool CamssDevice::encodeJpeg(const uint8_t* rgb, uint32_t w, uint32_t h,
                             int quality, std::vector<uint8_t>* out) {
    if (!rgb || !out) return false;
    struct jpeg_compress_struct cinfo{};
    struct jpeg_error_mgr jerr{};
    cinfo.err = jpeg_std_error(&jerr);
    jpeg_create_compress(&cinfo);

    unsigned char* mem = nullptr;
    unsigned long memSize = 0;
    jpeg_mem_dest(&cinfo, &mem, &memSize);

    cinfo.image_width = w;
    cinfo.image_height = h;
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, std::clamp(quality, 10, 98), TRUE);
    jpeg_start_compress(&cinfo, TRUE);

    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW row = const_cast<JSAMPROW>(
                rgb + static_cast<size_t>(cinfo.next_scanline) * w * 3);
        jpeg_write_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);

    if (mem && memSize > 0) {
        out->assign(mem, mem + memSize);
        std::free(mem);
        return true;
    }
    return false;
}

}  // namespace s22flip::cam
