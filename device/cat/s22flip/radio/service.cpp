// SPDX-License-Identifier: Apache-2.0
#include "impl/RadioConfig.h"
#include "impl/RadioData.h"
#include "impl/RadioMessaging.h"
#include "impl/RadioModem.h"
#include "impl/RadioNetwork.h"
#include "impl/RadioSim.h"
#include "impl/RadioVoice.h"
#include "qmi_client.h"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

namespace android::hardware::radio::service {
using namespace std::string_literals;

static std::vector<std::shared_ptr<ndk::ICInterface>> gPublishedHals;

static void publishRadioConfig() {
    const auto instance = RadioConfig::descriptor + "/default"s;
    auto aidlHal = ndk::SharedRefBase::make<RadioConfig>();
    gPublishedHals.push_back(aidlHal);
    CHECK_EQ(AServiceManager_addService(aidlHal->asBinder().get(), instance.c_str()), STATUS_OK);
}

template <typename T>
static void publishStandaloneHal(const std::string& slot) {
    const auto instance = T::descriptor + "/"s + slot;
    if (!AServiceManager_isDeclared(instance.c_str())) {
        LOG(INFO) << instance << " is not declared in VINTF";
        return;
    }
    auto aidlHal = ndk::SharedRefBase::make<T>();
    gPublishedHals.push_back(aidlHal);
    CHECK_EQ(AServiceManager_addService(aidlHal->asBinder().get(), instance.c_str()), STATUS_OK);
}

template <typename T>
static void publishRadioHal(const std::string& slot,
                            std::shared_ptr<minimal::SlotContext> context) {
    const auto instance = T::descriptor + "/"s + slot;
    if (!AServiceManager_isDeclared(instance.c_str())) {
        LOG(INFO) << instance << " is not declared in VINTF";
        return;
    }
    auto aidlHal = ndk::SharedRefBase::make<T>(context);
    gPublishedHals.push_back(aidlHal);
    context->addHal(aidlHal);
    CHECK_EQ(AServiceManager_addService(aidlHal->asBinder().get(), instance.c_str()), STATUS_OK);
}

void run() {
    base::InitLogging(nullptr, base::LogdLogger(base::RADIO));
    base::SetDefaultTag("s22flip-radio");
    LOG(INFO) << "Cat S22 Flip QMI Radio HAL starting...";
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();

    s22flip::qmi::setRadioOnline(true);
    s22flip::qmi::openDpmPort();

    auto slot1Context = std::make_shared<minimal::SlotContext>(1);
    publishRadioConfig();
    publishRadioHal<RadioData>("slot1", slot1Context);
    publishRadioHal<RadioModem>("slot1", slot1Context);
    publishRadioHal<RadioNetwork>("slot1", slot1Context);
    publishRadioHal<RadioSim>("slot1", slot1Context);
    publishStandaloneHal<RadioVoice>("slot1");
    publishStandaloneHal<RadioMessaging>("slot1");

    slot1Context->setConnected();
    LOG(INFO) << "Cat S22 Flip QMI Radio HAL operational";
    ABinderProcess_joinThreadPool();
}
}  // namespace android::hardware::radio::service

int main() {
    android::hardware::radio::service::run();
    return 1;
}
