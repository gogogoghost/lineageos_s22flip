// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace s22flip::cam {

struct CamInfo {
    int id;               // 0=rear, 1=front
    bool isFront;
    const char* sensorPrefix;
    const char* csiphyPrefix;
    uint32_t rawW;
    uint32_t rawH;
    uint32_t halfW;
    uint32_t halfH;
    int32_t orientation;
};

struct RgbFrame {
    uint32_t w = 0;
    uint32_t h = 0;
    int64_t timestampNs = 0;
    std::vector<uint8_t> rgb;  // w * h * 3
};

class CamssDevice {
  public:
    explicit CamssDevice(const CamInfo& info);
    ~CamssDevice();

    bool available() const;
    bool start();
    void stop();
    bool grabRgb(RgbFrame* out);

    // Helper conversions
    static void scaleRgb(const uint8_t* src, uint32_t sw, uint32_t sh,
                         uint8_t* dst, uint32_t dw, uint32_t dh);
    static void rgbToYuv420(const uint8_t* rgb, uint32_t w, uint32_t h,
                            uint8_t* yPlane, int32_t yStride,
                            uint8_t* cbPlane, uint8_t* crPlane,
                            int32_t cStride, int32_t cPixelStride);
    static bool encodeJpeg(const uint8_t* rgb, uint32_t w, uint32_t h,
                           int quality, std::vector<uint8_t>* out);

  private:
    struct Entity {
        uint32_t id = 0;
        char name[32] = {};
        char dev[64] = {};
    };
    struct MmapBuf {
        void* addr = nullptr;
        size_t len = 0;
    };

    bool enumEntities(int mfd);
    Entity* findEnt(const char* prefix);
    void resetAllLinks(int mfd);
    bool setLink(int mfd, uint32_t srcE, uint16_t srcP, uint32_t dstE, uint16_t dstP);
    bool setSubdevFmt(const char* dev, uint32_t pad, uint32_t code, uint32_t w, uint32_t h);
    void initSensorControlsLocked();
    void updateAutoExposureLocked(float meanR, float meanG, float meanB);
    void rebuildLutsLocked();
    void stopLocked();

    CamInfo info_;
    std::mutex mu_;
    std::vector<Entity> ents_;
    int mfd_ = -1;
    int vfd_ = -1;
    int sfd_ = -1;
    uint32_t bpl_ = 0;
    bool streaming_ = false;
    std::vector<MmapBuf> bufs_;

    // Sensor hardware AE state
    bool hasExp_ = false;
    int32_t expMin_ = 0, expMax_ = 0, expCur_ = 0;
    bool hasGain_ = false;
    int32_t gainMin_ = 0, gainMax_ = 0, gainCur_ = 0;
    uint32_t frameIdx_ = 0;

    // Software ISP LUTs (black-level subtraction + AWB + fine gain + gamma)
    float swGain_ = 1.0f;
    float awbR_ = 1.0f;
    float awbB_ = 1.0f;
    uint8_t lutR_[256] = {};
    uint8_t lutG_[256] = {};
    uint8_t lutB_[256] = {};
};

}  // namespace s22flip::cam
