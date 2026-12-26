// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "s22flip-camera-svc"

#include "CameraHal.h"

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <log/log.h>

int main() {
    ALOGI("Cat S22 Flip AIDL Camera Provider starting...");
    ABinderProcess_setThreadPoolMaxThreadCount(4);

    auto provider = ndk::SharedRefBase::make<s22flip::cam::S22FlipCameraProvider>();
    const std::string serviceName =
            std::string(s22flip::cam::S22FlipCameraProvider::descriptor) + "/internal/0";
    binder_exception_t ret =
            AServiceManager_addService(provider->asBinder().get(), serviceName.c_str());
    LOG_ALWAYS_FATAL_IF(ret != EX_NONE, "addService(%s) failed: %d", serviceName.c_str(), ret);
    ALOGI("registered %s", serviceName.c_str());

    ABinderProcess_joinThreadPool();
    return 1;
}
