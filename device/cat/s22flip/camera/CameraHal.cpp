// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "s22flip-camera"

#include "CameraHal.h"

#include <aidl/android/hardware/camera/common/Status.h>
#include <aidl/android/hardware/camera/device/BufferStatus.h>
#include <aidl/android/hardware/camera/device/CameraBlob.h>
#include <aidl/android/hardware/camera/device/CameraBlobId.h>
#include <aidl/android/hardware/camera/device/CaptureResult.h>
#include <aidl/android/hardware/camera/device/ErrorCode.h>
#include <aidl/android/hardware/camera/device/ErrorMsg.h>
#include <aidl/android/hardware/camera/device/NotifyMsg.h>
#include <aidl/android/hardware/camera/device/ShutterMsg.h>
#include <aidl/android/hardware/camera/device/StreamBuffer.h>
#include <aidl/android/hardware/graphics/common/BufferUsage.h>
#include <aidl/android/hardware/graphics/common/Dataspace.h>
#include <aidl/android/hardware/graphics/common/PixelFormat.h>
#include <aidlcommonsupport/NativeHandle.h>
#include <algorithm>
#include <cstring>
#include <hardware/gralloc.h>
#include <log/log.h>
#include <sync/sync.h>
#include <system/camera_metadata.h>
#include <ui/GraphicBufferMapper.h>
#include <ui/Rect.h>
#include <unistd.h>

namespace s22flip::cam {
namespace {

using aidl::android::hardware::camera::common::Status;
using aidl::android::hardware::camera::device::BufferStatus;
using aidl::android::hardware::camera::device::CameraBlob;
using aidl::android::hardware::camera::device::CameraBlobId;
using aidl::android::hardware::camera::device::CaptureResult;
using aidl::android::hardware::camera::device::NotifyMsg;
using aidl::android::hardware::camera::device::ShutterMsg;
using aidl::android::hardware::camera::device::StreamBuffer;
using aidl::android::hardware::graphics::common::BufferUsage;
using aidl::android::hardware::graphics::common::Dataspace;
using aidl::android::hardware::graphics::common::PixelFormat;

constexpr size_t kMetadataQueueBytes = 1024 * 1024;
constexpr int32_t kMaxJpegBytes = 1024 * 1024;

ScopedAStatus errStatus(Status st, const char* msg) {
    return ScopedAStatus::fromServiceSpecificErrorWithMessage(static_cast<int32_t>(st), msg);
}

std::vector<SupportedSize> sizesForCam(const CamInfo& info) {
    if (info.isFront) {
        return {{640, 360}, {320, 240}};
    }
    return {{640, 480}, {320, 240}};
}

class MetaBuilder {
  public:
    explicit MetaBuilder(size_t entries = 96, size_t data = 4096) {
        m_ = allocate_camera_metadata(entries, data);
    }
    ~MetaBuilder() {
        if (m_) free_camera_metadata(m_);
    }

    template <typename T>
    void add(uint32_t tag, const T* vals, size_t count) {
        if (add_camera_metadata_entry(m_, tag, vals, count) != 0) {
            size_t newEntries = get_camera_metadata_entry_capacity(m_) * 2;
            size_t newData = get_camera_metadata_data_capacity(m_) * 2 + count * sizeof(T) + 64;
            camera_metadata_t* n = allocate_camera_metadata(newEntries, newData);
            if (!n) return;
            append_camera_metadata(n, m_);
            free_camera_metadata(m_);
            m_ = n;
            add_camera_metadata_entry(m_, tag, vals, count);
        }
    }
    void addU8(uint32_t tag, uint8_t v) { add(tag, &v, 1); }
    void addI32(uint32_t tag, int32_t v) { add(tag, &v, 1); }
    void addF32(uint32_t tag, float v) { add(tag, &v, 1); }

    CameraMetadata finish() {
        sort_camera_metadata(m_);
        size_t sz = get_camera_metadata_size(m_);
        CameraMetadata out;
        out.metadata.resize(sz);
        std::memcpy(out.metadata.data(), m_, sz);
        return out;
    }

  private:
    camera_metadata_t* m_ = nullptr;
};

CameraMetadata buildTemplate(RequestTemplate type) {
    MetaBuilder b(64, 1024);
    uint8_t intent = ANDROID_CONTROL_CAPTURE_INTENT_PREVIEW;
    if (type == RequestTemplate::STILL_CAPTURE) {
        intent = ANDROID_CONTROL_CAPTURE_INTENT_STILL_CAPTURE;
    } else if (type == RequestTemplate::VIDEO_RECORD) {
        intent = ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_RECORD;
    } else if (type == RequestTemplate::VIDEO_SNAPSHOT) {
        intent = ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_SNAPSHOT;
    }
    b.addU8(ANDROID_COLOR_CORRECTION_ABERRATION_MODE,
            ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF);
    b.addU8(ANDROID_CONTROL_AE_ANTIBANDING_MODE, ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO);
    b.addI32(ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, 0);
    b.addU8(ANDROID_CONTROL_AE_LOCK, ANDROID_CONTROL_AE_LOCK_OFF);
    b.addU8(ANDROID_CONTROL_AE_MODE, ANDROID_CONTROL_AE_MODE_ON);
    b.addU8(ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE);
    const int32_t fps[] = {15, 30};
    b.add(ANDROID_CONTROL_AE_TARGET_FPS_RANGE, fps, 2);
    b.addU8(ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_MODE_OFF);
    b.addU8(ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AF_TRIGGER_IDLE);
    b.addU8(ANDROID_CONTROL_AWB_LOCK, ANDROID_CONTROL_AWB_LOCK_OFF);
    b.addU8(ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_AWB_MODE_AUTO);
    b.addU8(ANDROID_CONTROL_CAPTURE_INTENT, intent);
    b.addU8(ANDROID_CONTROL_EFFECT_MODE, ANDROID_CONTROL_EFFECT_MODE_OFF);
    b.addU8(ANDROID_CONTROL_MODE, ANDROID_CONTROL_MODE_AUTO);
    b.addU8(ANDROID_CONTROL_SCENE_MODE, ANDROID_CONTROL_SCENE_MODE_DISABLED);
    b.addU8(ANDROID_CONTROL_VIDEO_STABILIZATION_MODE, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF);
    b.addU8(ANDROID_FLASH_MODE, ANDROID_FLASH_MODE_OFF);
    b.addI32(ANDROID_JPEG_ORIENTATION, 0);
    b.addU8(ANDROID_JPEG_QUALITY, 85);
    b.addU8(ANDROID_JPEG_THUMBNAIL_QUALITY, 85);
    const int32_t thumb[] = {0, 0};
    b.add(ANDROID_JPEG_THUMBNAIL_SIZE, thumb, 2);
    b.addU8(ANDROID_LENS_OPTICAL_STABILIZATION_MODE, ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF);
    b.addU8(ANDROID_NOISE_REDUCTION_MODE, ANDROID_NOISE_REDUCTION_MODE_OFF);
    b.addI32(ANDROID_SENSOR_TEST_PATTERN_MODE, ANDROID_SENSOR_TEST_PATTERN_MODE_OFF);
    b.addU8(ANDROID_STATISTICS_FACE_DETECT_MODE, ANDROID_STATISTICS_FACE_DETECT_MODE_OFF);
    b.addU8(ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE, ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF);
    return b.finish();
}

}  // namespace

// ---- S22FlipCameraSession ----

S22FlipCameraSession::S22FlipCameraSession(std::shared_ptr<CamssDevice> dev,
                                           std::shared_ptr<ICameraDeviceCallback> cb)
    : dev_(std::move(dev)), cb_(std::move(cb)) {
    reqQueue_ = std::make_unique<AidlMessageQueue<int8_t, SynchronizedReadWrite>>(
            kMetadataQueueBytes, true);
    resQueue_ = std::make_unique<AidlMessageQueue<int8_t, SynchronizedReadWrite>>(
            kMetadataQueueBytes, true);
}

S22FlipCameraSession::~S22FlipCameraSession() {
    close();
}

void S22FlipCameraSession::clearCacheLocked() {
    auto& mapper = android::GraphicBufferMapper::get();
    for (auto& kv : bufCache_) {
        mapper.freeBuffer(kv.second);
    }
    bufCache_.clear();
}

ScopedAStatus S22FlipCameraSession::close() {
    std::lock_guard<std::mutex> lk(mu_);
    if (!closed_) {
        closed_ = true;
        dev_->stop();
        clearCacheLocked();
        streams_.clear();
    }
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraSession::configureStreams(const StreamConfiguration& requested,
                                                     std::vector<HalStream>* out) {
    std::lock_guard<std::mutex> lk(mu_);
    if (closed_) return errStatus(Status::INTERNAL_ERROR, "session closed");
    if (requested.streams.empty()) return errStatus(Status::ILLEGAL_ARGUMENT, "no streams");

    out->clear();
    streams_.clear();
    clearCacheLocked();

    for (const auto& s : requested.streams) {
        HalStream hs{};
        hs.id = s.id;
        hs.producerUsage = static_cast<BufferUsage>(
                static_cast<int64_t>(BufferUsage::CPU_WRITE_OFTEN) |
                static_cast<int64_t>(BufferUsage::CPU_READ_OFTEN));
        hs.consumerUsage = static_cast<BufferUsage>(0);
        hs.maxBuffers = 4;
        hs.supportOffline = false;
        if (s.format == PixelFormat::IMPLEMENTATION_DEFINED) {
            hs.overrideFormat = PixelFormat::YCBCR_420_888;
            hs.overrideDataSpace = Dataspace::JFIF;
        } else if (s.format == PixelFormat::YCBCR_420_888) {
            hs.overrideFormat = PixelFormat::YCBCR_420_888;
            hs.overrideDataSpace = s.dataSpace;
        } else if (s.format == PixelFormat::BLOB) {
            hs.overrideFormat = PixelFormat::BLOB;
            hs.overrideDataSpace = Dataspace::JFIF;
            hs.maxBuffers = 2;
        } else {
            ALOGW("unsupported stream format %d", static_cast<int>(s.format));
            return errStatus(Status::ILLEGAL_ARGUMENT, "unsupported format");
        }
        streams_[s.id] = s;
        out->push_back(hs);
    }

    if (!dev_->start()) {
        return errStatus(Status::INTERNAL_ERROR, "camss start failed");
    }
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraSession::constructDefaultRequestSettings(RequestTemplate type,
                                                                    CameraMetadata* out) {
    *out = buildTemplate(type);
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraSession::flush() {
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraSession::getCaptureRequestMetadataQueue(
        MQDescriptor<int8_t, SynchronizedReadWrite>* out) {
    *out = reqQueue_->dupeDesc();
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraSession::getCaptureResultMetadataQueue(
        MQDescriptor<int8_t, SynchronizedReadWrite>* out) {
    *out = resQueue_->dupeDesc();
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraSession::isReconfigurationRequired(const CameraMetadata&,
                                                              const CameraMetadata&,
                                                              bool* out) {
    *out = false;
    return ScopedAStatus::ok();
}

buffer_handle_t S22FlipCameraSession::importOrGetLocked(
        int32_t streamId, int64_t bufId,
        const aidl::android::hardware::common::NativeHandle& aidlH) {
    StreamBufferKey key{streamId, bufId};
    auto it = bufCache_.find(key);
    if (it != bufCache_.end()) return it->second;
    if (aidlH.fds.empty()) return nullptr;
    native_handle_t* raw = android::dupFromAidl(aidlH);
    if (!raw) return nullptr;
    buffer_handle_t imported = nullptr;
    android::status_t st =
            android::GraphicBufferMapper::get().importBufferNoValidate(raw, &imported);
    native_handle_close(raw);
    native_handle_delete(raw);
    if (st != android::OK || !imported) {
        ALOGE("importBufferNoValidate failed: %d", st);
        return nullptr;
    }
    bufCache_[key] = imported;
    return imported;
}

CameraMetadata S22FlipCameraSession::makeResultMetadata(int64_t timestampNs,
                                                        const CameraMetadata&) {
    MetaBuilder b(48, 1024);
    b.addU8(ANDROID_COLOR_CORRECTION_ABERRATION_MODE,
            ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF);
    b.addU8(ANDROID_CONTROL_AE_ANTIBANDING_MODE, ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO);
    b.addI32(ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, 0);
    b.addU8(ANDROID_CONTROL_AE_LOCK, ANDROID_CONTROL_AE_LOCK_OFF);
    b.addU8(ANDROID_CONTROL_AE_MODE, ANDROID_CONTROL_AE_MODE_ON);
    b.addU8(ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE);
    b.addU8(ANDROID_CONTROL_AE_STATE, ANDROID_CONTROL_AE_STATE_CONVERGED);
    const int32_t fps[] = {15, 30};
    b.add(ANDROID_CONTROL_AE_TARGET_FPS_RANGE, fps, 2);
    b.addU8(ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_MODE_OFF);
    b.addU8(ANDROID_CONTROL_AF_STATE, ANDROID_CONTROL_AF_STATE_INACTIVE);
    b.addU8(ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AF_TRIGGER_IDLE);
    b.addU8(ANDROID_CONTROL_AWB_LOCK, ANDROID_CONTROL_AWB_LOCK_OFF);
    b.addU8(ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_AWB_MODE_AUTO);
    b.addU8(ANDROID_CONTROL_AWB_STATE, ANDROID_CONTROL_AWB_STATE_CONVERGED);
    b.addU8(ANDROID_CONTROL_CAPTURE_INTENT, ANDROID_CONTROL_CAPTURE_INTENT_PREVIEW);
    b.addU8(ANDROID_CONTROL_EFFECT_MODE, ANDROID_CONTROL_EFFECT_MODE_OFF);
    b.addU8(ANDROID_CONTROL_MODE, ANDROID_CONTROL_MODE_AUTO);
    b.addU8(ANDROID_CONTROL_SCENE_MODE, ANDROID_CONTROL_SCENE_MODE_DISABLED);
    b.addU8(ANDROID_CONTROL_VIDEO_STABILIZATION_MODE, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF);
    b.addU8(ANDROID_FLASH_MODE, ANDROID_FLASH_MODE_OFF);
    b.addU8(ANDROID_FLASH_STATE, ANDROID_FLASH_STATE_UNAVAILABLE);
    b.addU8(ANDROID_LENS_OPTICAL_STABILIZATION_MODE, ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF);
    b.addU8(ANDROID_NOISE_REDUCTION_MODE, ANDROID_NOISE_REDUCTION_MODE_OFF);
    b.addU8(ANDROID_REQUEST_PIPELINE_DEPTH, 2);
    b.add(ANDROID_SENSOR_TIMESTAMP, &timestampNs, 1);
    b.addU8(ANDROID_STATISTICS_FACE_DETECT_MODE, ANDROID_STATISTICS_FACE_DETECT_MODE_OFF);
    b.addU8(ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE, ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF);
    b.addU8(ANDROID_STATISTICS_LENS_SHADING_MAP_MODE, ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF);
    b.addU8(ANDROID_STATISTICS_SCENE_FLICKER, ANDROID_STATISTICS_SCENE_FLICKER_NONE);
    return b.finish();
}

ScopedAStatus S22FlipCameraSession::processCaptureRequest(
        const std::vector<CaptureRequest>& requests,
        const std::vector<BufferCache>& cachesToRemove, int32_t* outCount) {
    std::lock_guard<std::mutex> lk(mu_);
    auto& mapper = android::GraphicBufferMapper::get();
    for (const auto& c : cachesToRemove) {
        StreamBufferKey key{c.streamId, c.bufferId};
        auto it = bufCache_.find(key);
        if (it != bufCache_.end()) {
            mapper.freeBuffer(it->second);
            bufCache_.erase(it);
        }
    }
    if (closed_) return errStatus(Status::INTERNAL_ERROR, "session closed");

    int32_t processed = 0;
    for (const auto& req : requests) {
        RgbFrame frame;
        bool ok = dev_->grabRgb(&frame);
        int64_t ts = ok ? frame.timestampNs : 0;

        NotifyMsg shutterMsg;
        ShutterMsg sh{};
        sh.frameNumber = req.frameNumber;
        sh.timestamp = ts;
        shutterMsg.set<NotifyMsg::Tag::shutter>(sh);
        if (cb_) cb_->notify({shutterMsg});

        CaptureResult res{};
        res.frameNumber = req.frameNumber;
        res.fmqResultSize = 0;
        res.partialResult = 1;
        res.inputBuffer.streamId = -1;
        res.result = makeResultMetadata(ts, req.settings);

        for (const auto& ob : req.outputBuffers) {
            StreamBuffer sb{};
            sb.streamId = ob.streamId;
            sb.bufferId = ob.bufferId;
            sb.status = BufferStatus::ERROR;

            if (!ob.acquireFence.fds.empty()) {
                int afd = ob.acquireFence.fds[0].get();
                if (afd >= 0) sync_wait(afd, 1000);
            }

            auto sit = streams_.find(ob.streamId);
            buffer_handle_t handle = importOrGetLocked(ob.streamId, ob.bufferId, ob.buffer);
            if (!ok || sit == streams_.end() || !handle) {
                ALOGE("req %d stream %d failed: ok=%d found=%d handle=%p",
                      req.frameNumber, ob.streamId, ok, sit != streams_.end(), handle);
            } else {
                const auto& st = sit->second;
                uint32_t dw = static_cast<uint32_t>(st.width);
                uint32_t dh = static_cast<uint32_t>(st.height);
                const uint8_t* srcRgb = frame.rgb.data();
                std::vector<uint8_t> scaled;
                if (dw != frame.w || dh != frame.h) {
                    scaled.resize(static_cast<size_t>(dw) * dh * 3);
                    CamssDevice::scaleRgb(frame.rgb.data(), frame.w, frame.h,
                                          scaled.data(), dw, dh);
                    srcRgb = scaled.data();
                }

                if (st.format == PixelFormat::BLOB) {
                    std::vector<uint8_t> jpg;
                    if (CamssDevice::encodeJpeg(srcRgb, dw, dh, 85, &jpg)) {
                        void* vaddr = nullptr;
                        uint64_t capBytes = 0;
                        mapper.getAllocationSize(handle, &capBytes);
                        if (capBytes == 0) capBytes = kMaxJpegBytes;
                        if (mapper.lock(handle, GRALLOC_USAGE_SW_WRITE_OFTEN,
                                        android::Rect(static_cast<int32_t>(capBytes), 1),
                                        &vaddr) == android::OK && vaddr) {
                            if (jpg.size() + sizeof(CameraBlob) <= capBytes) {
                                std::memcpy(vaddr, jpg.data(), jpg.size());
                                CameraBlob blob{};
                                blob.blobId = CameraBlobId::JPEG;
                                blob.blobSizeBytes = static_cast<int32_t>(jpg.size());
                                std::memcpy(static_cast<uint8_t*>(vaddr) + capBytes - sizeof(blob),
                                            &blob, sizeof(blob));
                                sb.status = BufferStatus::OK;
                            }
                            mapper.unlock(handle);
                        } else {
                            ALOGE("req %d stream %d BLOB lock failed", req.frameNumber, ob.streamId);
                        }
                    }
                } else {
                    android_ycbcr ycbcr{};
                    android::status_t lret = mapper.lockYCbCr(
                            handle, GRALLOC_USAGE_SW_WRITE_OFTEN,
                            android::Rect(static_cast<int32_t>(dw),
                                          static_cast<int32_t>(dh)),
                            &ycbcr);
                    if (lret == android::OK && ycbcr.y) {
                        CamssDevice::rgbToYuv420(
                                srcRgb, dw, dh,
                                static_cast<uint8_t*>(ycbcr.y),
                                static_cast<int32_t>(ycbcr.ystride),
                                static_cast<uint8_t*>(ycbcr.cb),
                                static_cast<uint8_t*>(ycbcr.cr),
                                static_cast<int32_t>(ycbcr.cstride),
                                static_cast<int32_t>(ycbcr.chroma_step));
                        mapper.unlock(handle);
                        sb.status = BufferStatus::OK;
                    } else {
                        ALOGE("req %d stream %d %ux%u lockYCbCr failed: ret=%d y=%p",
                              req.frameNumber, ob.streamId, dw, dh, lret, ycbcr.y);
                    }
                }
            }
            res.outputBuffers.push_back(std::move(sb));
        }

        if (cb_) {
            std::vector<CaptureResult> results;
            results.push_back(std::move(res));
            cb_->processCaptureResult(results);
        }
        processed++;
    }
    *outCount = processed;
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraSession::signalStreamFlush(const std::vector<int32_t>&, int32_t) {
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraSession::switchToOffline(
        const std::vector<int32_t>&, CameraOfflineSessionInfo*,
        std::shared_ptr<ICameraOfflineSession>* out) {
    *out = nullptr;
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraSession::repeatingRequestEnd(int32_t, const std::vector<int32_t>&) {
    return ScopedAStatus::ok();
}

// ---- S22FlipCameraDevice ----

S22FlipCameraDevice::S22FlipCameraDevice(const CamInfo& info)
    : info_(info), dev_(std::make_shared<CamssDevice>(info)) {}

ScopedAStatus S22FlipCameraDevice::getCameraCharacteristics(CameraMetadata* out) {
    MetaBuilder b(96, 4096);
    const uint8_t caps[] = {ANDROID_REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE};
    b.add(ANDROID_REQUEST_AVAILABLE_CAPABILITIES, caps, 1);
    b.addU8(ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL, ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL_LIMITED);
    b.addU8(ANDROID_COLOR_CORRECTION_AVAILABLE_ABERRATION_MODES,
            ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF);
    b.addU8(ANDROID_CONTROL_AE_AVAILABLE_ANTIBANDING_MODES,
            ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO);
    const int32_t aeRange[] = {0, 0};
    b.add(ANDROID_CONTROL_AE_COMPENSATION_RANGE, aeRange, 2);
    const camera_metadata_rational_t aeStep[] = {{0, 1}};
    b.add(ANDROID_CONTROL_AE_COMPENSATION_STEP, aeStep, 1);
    const int32_t fpsRanges[] = {15, 15, 15, 30, 30, 30};
    b.add(ANDROID_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, fpsRanges, 6);
    b.addU8(ANDROID_CONTROL_AE_AVAILABLE_MODES, ANDROID_CONTROL_AE_MODE_ON);
    b.addU8(ANDROID_CONTROL_AE_LOCK_AVAILABLE, ANDROID_CONTROL_AE_LOCK_AVAILABLE_FALSE);
    b.addU8(ANDROID_CONTROL_AF_AVAILABLE_MODES, ANDROID_CONTROL_AF_MODE_OFF);
    b.addU8(ANDROID_CONTROL_AWB_AVAILABLE_MODES, ANDROID_CONTROL_AWB_MODE_AUTO);
    b.addU8(ANDROID_CONTROL_AWB_LOCK_AVAILABLE, ANDROID_CONTROL_AWB_LOCK_AVAILABLE_FALSE);
    b.addU8(ANDROID_DISTORTION_CORRECTION_AVAILABLE_MODES,
            ANDROID_DISTORTION_CORRECTION_MODE_OFF);
    const uint8_t ctrlModes[] = {ANDROID_CONTROL_MODE_OFF, ANDROID_CONTROL_MODE_AUTO};
    b.add(ANDROID_CONTROL_AVAILABLE_MODES, ctrlModes, 2);
    b.addU8(ANDROID_CONTROL_AVAILABLE_EFFECTS, ANDROID_CONTROL_EFFECT_MODE_OFF);
    b.addU8(ANDROID_CONTROL_AVAILABLE_SCENE_MODES, ANDROID_CONTROL_SCENE_MODE_DISABLED);
    b.addU8(ANDROID_CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES,
            ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF);
    const int32_t maxRegions[] = {0, 0, 0};
    b.add(ANDROID_CONTROL_MAX_REGIONS, maxRegions, 3);
    b.addU8(ANDROID_EDGE_AVAILABLE_EDGE_MODES, ANDROID_EDGE_MODE_OFF);
    b.addU8(ANDROID_FLASH_INFO_AVAILABLE, ANDROID_FLASH_INFO_AVAILABLE_FALSE);
    b.addU8(ANDROID_HOT_PIXEL_AVAILABLE_HOT_PIXEL_MODES, ANDROID_HOT_PIXEL_MODE_OFF);
    const int32_t thumbSizes[] = {0, 0, 176, 144};
    b.add(ANDROID_JPEG_AVAILABLE_THUMBNAIL_SIZES, thumbSizes, 4);
    b.addI32(ANDROID_JPEG_MAX_SIZE, kMaxJpegBytes);
    b.addU8(ANDROID_LENS_FACING, info_.isFront ? ANDROID_LENS_FACING_FRONT
                                               : ANDROID_LENS_FACING_BACK);
    const float focal[] = {3.5f};
    b.add(ANDROID_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, focal, 1);
    b.addU8(ANDROID_LENS_INFO_AVAILABLE_OPTICAL_STABILIZATION,
            ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF);
    b.addU8(ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION,
            ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION_UNCALIBRATED);
    b.addF32(ANDROID_LENS_INFO_MINIMUM_FOCUS_DISTANCE, 0.0f);
    b.addU8(ANDROID_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES,
            ANDROID_NOISE_REDUCTION_MODE_OFF);
    b.addI32(ANDROID_REQUEST_PARTIAL_RESULT_COUNT, 1);
    b.addU8(ANDROID_REQUEST_PIPELINE_MAX_DEPTH, 4);
    const int32_t maxOut[] = {0, 2, 1};  // RAW, YUV, JPEG
    b.add(ANDROID_REQUEST_MAX_NUM_OUTPUT_STREAMS, maxOut, 3);
    b.addI32(ANDROID_REQUEST_MAX_NUM_INPUT_STREAMS, 0);
    b.addF32(ANDROID_SCALER_AVAILABLE_MAX_DIGITAL_ZOOM, 1.0f);
    b.addU8(ANDROID_SCALER_CROPPING_TYPE, ANDROID_SCALER_CROPPING_TYPE_CENTER_ONLY);

    std::vector<int32_t> sc, minDur, stallDur;
    const int32_t fmts[] = {HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED,
                            HAL_PIXEL_FORMAT_YCBCR_420_888, HAL_PIXEL_FORMAT_BLOB};
    auto sizes = sizesForCam(info_);
    for (int32_t f : fmts) {
        for (const auto& sz : sizes) {
            sc.push_back(f);
            sc.push_back(sz.w);
            sc.push_back(sz.h);
            sc.push_back(ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT);
            minDur.push_back(f);
            minDur.push_back(sz.w);
            minDur.push_back(sz.h);
            minDur.push_back(33333333);  // ~30fps
            stallDur.push_back(f);
            stallDur.push_back(sz.w);
            stallDur.push_back(sz.h);
            stallDur.push_back(f == HAL_PIXEL_FORMAT_BLOB ? 300000000 : 0);
        }
    }
    b.add(ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, sc.data(), sc.size());
    std::vector<int64_t> minDur64(minDur.begin(), minDur.end());
    std::vector<int64_t> stallDur64(stallDur.begin(), stallDur.end());
    b.add(ANDROID_SCALER_AVAILABLE_MIN_FRAME_DURATIONS, minDur64.data(), minDur64.size());
    b.add(ANDROID_SCALER_AVAILABLE_STALL_DURATIONS, stallDur64.data(), stallDur64.size());

    const int32_t activeArr[] = {0, 0, static_cast<int32_t>(info_.halfW),
                                 static_cast<int32_t>(info_.halfH)};
    b.add(ANDROID_SENSOR_INFO_ACTIVE_ARRAY_SIZE, activeArr, 4);
    const int32_t pixArr[] = {static_cast<int32_t>(info_.halfW),
                              static_cast<int32_t>(info_.halfH)};
    b.add(ANDROID_SENSOR_INFO_PIXEL_ARRAY_SIZE, pixArr, 2);
    const float physSize[] = {3.6f, 2.7f};
    b.add(ANDROID_SENSOR_INFO_PHYSICAL_SIZE, physSize, 2);
    b.addU8(ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE, ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE_UNKNOWN);
    b.addI32(ANDROID_SENSOR_ORIENTATION, info_.orientation);
    const int32_t testPat[] = {ANDROID_SENSOR_TEST_PATTERN_MODE_OFF};
    b.add(ANDROID_SENSOR_AVAILABLE_TEST_PATTERN_MODES, testPat, 1);
    b.addU8(ANDROID_SHADING_AVAILABLE_MODES, ANDROID_SHADING_MODE_OFF);
    b.addU8(ANDROID_STATISTICS_INFO_AVAILABLE_FACE_DETECT_MODES,
            ANDROID_STATISTICS_FACE_DETECT_MODE_OFF);
    b.addI32(ANDROID_STATISTICS_INFO_MAX_FACE_COUNT, 0);
    b.addU8(ANDROID_STATISTICS_INFO_AVAILABLE_HOT_PIXEL_MAP_MODES,
            ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF);
    b.addU8(ANDROID_STATISTICS_INFO_AVAILABLE_LENS_SHADING_MAP_MODES,
            ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF);
    b.addI32(ANDROID_SYNC_MAX_LATENCY, ANDROID_SYNC_MAX_LATENCY_UNKNOWN);

    *out = b.finish();
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraDevice::getPhysicalCameraCharacteristics(const std::string&,
                                                                    CameraMetadata*) {
    return errStatus(Status::ILLEGAL_ARGUMENT, "not a logical multi-camera");
}

ScopedAStatus S22FlipCameraDevice::getResourceCost(CameraResourceCost* out) {
    out->resourceCost = 100;
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraDevice::isStreamCombinationSupported(const StreamConfiguration& s,
                                                                bool* out) {
    *out = !s.streams.empty();
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraDevice::open(const std::shared_ptr<ICameraDeviceCallback>& cb,
                                        std::shared_ptr<ICameraDeviceSession>* out) {
    if (!cb) return errStatus(Status::ILLEGAL_ARGUMENT, "null callback");
    *out = ndk::SharedRefBase::make<S22FlipCameraSession>(dev_, cb);
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraDevice::openInjectionSession(
        const std::shared_ptr<ICameraDeviceCallback>&,
        std::shared_ptr<ICameraInjectionSession>*) {
    return errStatus(Status::OPERATION_NOT_SUPPORTED, "unsupported");
}

ScopedAStatus S22FlipCameraDevice::setTorchMode(bool) {
    return errStatus(Status::OPERATION_NOT_SUPPORTED, "no torch");
}

ScopedAStatus S22FlipCameraDevice::turnOnTorchWithStrengthLevel(int32_t) {
    return errStatus(Status::OPERATION_NOT_SUPPORTED, "no torch");
}

ScopedAStatus S22FlipCameraDevice::getTorchStrengthLevel(int32_t*) {
    return errStatus(Status::OPERATION_NOT_SUPPORTED, "no torch");
}

// ---- S22FlipCameraProvider ----

S22FlipCameraProvider::S22FlipCameraProvider() {
    static const CamInfo kCams[] = {
            {0, false, "gc5035", "msm_csiphy0", 1296, 972, 648, 486, 90},
            {1, true, "gc02m2", "msm_csiphy1", 1280, 720, 640, 360, 270},
    };
    for (const auto& info : kCams) {
        auto dev = ndk::SharedRefBase::make<S22FlipCameraDevice>(info);
        if (dev->available()) {
            std::string name = "device@1.1/internal/" + std::to_string(info.id);
            devices_[name] = dev;
            ALOGI("registered %s (%s)", name.c_str(), info.sensorPrefix);
        } else {
            ALOGW("camera %d (%s) not available", info.id, info.sensorPrefix);
        }
    }
}

ScopedAStatus S22FlipCameraProvider::setCallback(
        const std::shared_ptr<ICameraProviderCallback>& cb) {
    std::lock_guard<std::mutex> lk(mu_);
    cb_ = cb;
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraProvider::getVendorTags(std::vector<VendorTagSection>* out) {
    out->clear();
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraProvider::getCameraIdList(std::vector<std::string>* out) {
    std::lock_guard<std::mutex> lk(mu_);
    out->clear();
    for (const auto& kv : devices_) out->push_back(kv.first);
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraProvider::getCameraDeviceInterface(
        const std::string& name, std::shared_ptr<ICameraDevice>* out) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = devices_.find(name);
    if (it == devices_.end()) {
        return errStatus(Status::ILLEGAL_ARGUMENT, "unknown device");
    }
    *out = it->second;
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraProvider::notifyDeviceStateChange(int64_t) {
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraProvider::getConcurrentCameraIds(
        std::vector<ConcurrentCameraIdCombination>* out) {
    out->clear();
    return ScopedAStatus::ok();
}

ScopedAStatus S22FlipCameraProvider::isConcurrentStreamCombinationSupported(
        const std::vector<CameraIdAndStreamCombination>&, bool* out) {
    *out = false;
    return ScopedAStatus::ok();
}

}  // namespace s22flip::cam
