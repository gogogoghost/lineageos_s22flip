// SPDX-License-Identifier: Apache-2.0
#include "RadioConfig.h"
#include "../qmi_client.h"
#include <aidl/android/hardware/radio/sim/CardStatus.h>
#include <libminradio/debug.h>
#include <libminradio/response.h>

#define RADIO_MODULE "S22Config"

namespace android::hardware::radio::service {
using ::android::hardware::radio::minimal::noError;
using ::ndk::ScopedAStatus;
namespace aidl = ::aidl::android::hardware::radio::config;
namespace aidlSim = ::aidl::android::hardware::radio::sim;

ScopedAStatus RadioConfig::getSimSlotsStatus(int32_t serial) {
    LOG_CALL;
    auto uim = s22flip::qmi::getUimStatus();
    int32_t cardState = (uim.ok && uim.numCards > 0 && uim.cardState == 1)
                                ? aidlSim::CardStatus::STATE_PRESENT
                                : aidlSim::CardStatus::STATE_ABSENT;
    aidl::SimSlotStatus slot{
            .cardState = cardState,
            .atr = "",
            .eid = "",
            .portInfo = {{
                    .iccId = "",
                    .logicalSlotId = 0,
                    .portActive = true,
            }},
    };
    respond()->getSimSlotsStatusResponse(noError(serial), {slot});
    return ScopedAStatus::ok();
}
}  // namespace android::hardware::radio::service
