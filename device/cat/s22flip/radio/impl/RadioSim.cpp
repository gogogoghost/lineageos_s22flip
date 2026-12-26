// SPDX-License-Identifier: Apache-2.0
#include "RadioSim.h"
#include "../qmi_client.h"
#include <libminradio/debug.h>
#include <libminradio/response.h>

#define RADIO_MODULE "S22Sim"

namespace android::hardware::radio::service {
using ::android::hardware::radio::minimal::noError;
using ::ndk::ScopedAStatus;
namespace aidl = ::aidl::android::hardware::radio::sim;
namespace aidlConfig = ::aidl::android::hardware::radio::config;

RadioSim::RadioSim(std::shared_ptr<minimal::SlotContext> context) : minimal::RadioSim(context) {}

ScopedAStatus RadioSim::getIccCardStatus(int32_t serial) {
    LOG_CALL;
    auto uim = s22flip::qmi::getUimStatus();
    bool present = uim.ok && uim.numCards > 0 && uim.cardState == 1;
    aidl::CardStatus cardStatus{
            .cardState = present ? aidl::CardStatus::STATE_PRESENT
                                 : aidl::CardStatus::STATE_ABSENT,
            .universalPinState = aidl::PinState::UNKNOWN,
            .gsmUmtsSubscriptionAppIndex = present ? 0 : -1,
            .imsSubscriptionAppIndex = -1,
            .applications = {},
            .atr = "",
            .iccid = "",
            .eid = "",
            .slotMap = {.physicalSlotId = 0, .portId = 0},
            .supportedMepMode = aidlConfig::MultipleEnabledProfilesMode::NONE,
    };
    if (present) {
        cardStatus.universalPinState = aidl::PinState::DISABLED;
        cardStatus.applications.push_back(aidl::AppStatus{
                .appType = aidl::AppStatus::APP_TYPE_USIM,
                .appState = aidl::AppStatus::APP_STATE_READY,
                .persoSubstate = aidl::PersoSubstate::READY,
        });
    }
    respond()->getIccCardStatusResponse(noError(serial), cardStatus);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioSim::getImsiForApp(int32_t serial, const std::string& aid) {
    LOG_CALL << aid;
    respond()->getImsiForAppResponse(noError(serial), "");
    return ScopedAStatus::ok();
}
}  // namespace android::hardware::radio::service
