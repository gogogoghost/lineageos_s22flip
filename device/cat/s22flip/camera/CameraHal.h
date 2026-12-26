// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "v4l2_camss.h"

#include <aidl/android/hardware/camera/device/BnCameraDevice.h>
#include <aidl/android/hardware/camera/device/BnCameraDeviceSession.h>
#include <aidl/android/hardware/camera/device/ICameraDeviceCallback.h>
#include <aidl/android/hardware/camera/provider/BnCameraProvider.h>
#include <aidl/android/hardware/camera/provider/ICameraProviderCallback.h>
#include <cutils/native_handle.h>
#include <fmq/AidlMessageQueue.h>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace s22flip::cam {

using aidl::android::hardware::camera::common::CameraResourceCost;
using aidl::android::hardware::camera::common::VendorTagSection;
using aidl::android::hardware::camera::device::BnCameraDevice;
using aidl::android::hardware::camera::device::BnCameraDeviceSession;
using aidl::android::hardware::camera::device::BufferCache;
using aidl::android::hardware::camera::device::CameraMetadata;
using aidl::android::hardware::camera::device::CameraOfflineSessionInfo;
using aidl::android::hardware::camera::device::CaptureRequest;
using aidl::android::hardware::camera::device::HalStream;
using aidl::android::hardware::camera::device::ICameraDevice;
using aidl::android::hardware::camera::device::ICameraDeviceCallback;
using aidl::android::hardware::camera::device::ICameraDeviceSession;
using aidl::android::hardware::camera::device::ICameraInjectionSession;
using aidl::android::hardware::camera::device::ICameraOfflineSession;
using aidl::android::hardware::camera::device::RequestTemplate;
using aidl::android::hardware::camera::device::Stream;
using aidl::android::hardware::camera::device::StreamConfiguration;
using aidl::android::hardware::camera::provider::BnCameraProvider;
using aidl::android::hardware::camera::provider::CameraIdAndStreamCombination;
using aidl::android::hardware::camera::provider::ConcurrentCameraIdCombination;
using aidl::android::hardware::camera::provider::ICameraProviderCallback;
using aidl::android::hardware::common::fmq::MQDescriptor;
using aidl::android::hardware::common::fmq::SynchronizedReadWrite;
using android::AidlMessageQueue;
using ndk::ScopedAStatus;

struct SupportedSize {
    int32_t w;
    int32_t h;
};

class S22FlipCameraSession : public BnCameraDeviceSession {
  public:
    S22FlipCameraSession(std::shared_ptr<CamssDevice> dev,
                         std::shared_ptr<ICameraDeviceCallback> cb);
    ~S22FlipCameraSession() override;

    ScopedAStatus close() override;
    ScopedAStatus configureStreams(const StreamConfiguration& requested,
                                   std::vector<HalStream>* out) override;
    ScopedAStatus constructDefaultRequestSettings(RequestTemplate type,
                                                  CameraMetadata* out) override;
    ScopedAStatus flush() override;
    ScopedAStatus getCaptureRequestMetadataQueue(
            MQDescriptor<int8_t, SynchronizedReadWrite>* out) override;
    ScopedAStatus getCaptureResultMetadataQueue(
            MQDescriptor<int8_t, SynchronizedReadWrite>* out) override;
    ScopedAStatus isReconfigurationRequired(const CameraMetadata& oldParams,
                                            const CameraMetadata& newParams,
                                            bool* out) override;
    ScopedAStatus processCaptureRequest(const std::vector<CaptureRequest>& requests,
                                        const std::vector<BufferCache>& cachesToRemove,
                                        int32_t* outCount) override;
    ScopedAStatus signalStreamFlush(const std::vector<int32_t>& streamIds,
                                    int32_t streamConfigCounter) override;
    ScopedAStatus switchToOffline(const std::vector<int32_t>& streamsToKeep,
                                  CameraOfflineSessionInfo* offlineInfo,
                                  std::shared_ptr<ICameraOfflineSession>* out) override;
    ScopedAStatus repeatingRequestEnd(int32_t frameNumber,
                                      const std::vector<int32_t>& streamIds) override;

  private:
    using StreamBufferKey = std::pair<int32_t, int64_t>;
    buffer_handle_t importOrGetLocked(int32_t streamId, int64_t bufId,
                                      const aidl::android::hardware::common::NativeHandle& aidlH);
    void clearCacheLocked();
    CameraMetadata makeResultMetadata(int64_t timestampNs, const CameraMetadata& reqMeta);

    std::shared_ptr<CamssDevice> dev_;
    std::shared_ptr<ICameraDeviceCallback> cb_;
    std::mutex mu_;
    bool closed_ = false;
    std::map<int32_t, Stream> streams_;
    std::map<StreamBufferKey, buffer_handle_t> bufCache_;
    std::unique_ptr<AidlMessageQueue<int8_t, SynchronizedReadWrite>> reqQueue_;
    std::unique_ptr<AidlMessageQueue<int8_t, SynchronizedReadWrite>> resQueue_;
};

class S22FlipCameraDevice : public BnCameraDevice {
  public:
    explicit S22FlipCameraDevice(const CamInfo& info);
    ~S22FlipCameraDevice() override = default;

    bool available() const { return dev_->available(); }
    int id() const { return info_.id; }

    ScopedAStatus getCameraCharacteristics(CameraMetadata* out) override;
    ScopedAStatus getPhysicalCameraCharacteristics(const std::string& physicalId,
                                                   CameraMetadata* out) override;
    ScopedAStatus getResourceCost(CameraResourceCost* out) override;
    ScopedAStatus isStreamCombinationSupported(const StreamConfiguration& streams,
                                               bool* out) override;
    ScopedAStatus open(const std::shared_ptr<ICameraDeviceCallback>& cb,
                       std::shared_ptr<ICameraDeviceSession>* out) override;
    ScopedAStatus openInjectionSession(
            const std::shared_ptr<ICameraDeviceCallback>& cb,
            std::shared_ptr<ICameraInjectionSession>* out) override;
    ScopedAStatus setTorchMode(bool on) override;
    ScopedAStatus turnOnTorchWithStrengthLevel(int32_t strength) override;
    ScopedAStatus getTorchStrengthLevel(int32_t* out) override;

  private:
    CamInfo info_;
    std::shared_ptr<CamssDevice> dev_;
};

class S22FlipCameraProvider : public BnCameraProvider {
  public:
    S22FlipCameraProvider();
    ~S22FlipCameraProvider() override = default;

    ScopedAStatus setCallback(const std::shared_ptr<ICameraProviderCallback>& cb) override;
    ScopedAStatus getVendorTags(std::vector<VendorTagSection>* out) override;
    ScopedAStatus getCameraIdList(std::vector<std::string>* out) override;
    ScopedAStatus getCameraDeviceInterface(const std::string& name,
                                           std::shared_ptr<ICameraDevice>* out) override;
    ScopedAStatus notifyDeviceStateChange(int64_t state) override;
    ScopedAStatus getConcurrentCameraIds(
            std::vector<ConcurrentCameraIdCombination>* out) override;
    ScopedAStatus isConcurrentStreamCombinationSupported(
            const std::vector<CameraIdAndStreamCombination>& configs, bool* out) override;

  private:
    std::mutex mu_;
    std::shared_ptr<ICameraProviderCallback> cb_;
    std::map<std::string, std::shared_ptr<S22FlipCameraDevice>> devices_;
};

}  // namespace s22flip::cam
