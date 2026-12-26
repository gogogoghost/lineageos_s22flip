// SPDX-License-Identifier: Apache-2.0
#include "RadioModem.h"
#include "../qmi_client.h"
#include <libminradio/debug.h>
#include <libminradio/response.h>

#define RADIO_MODULE "S22Modem"

namespace android::hardware::radio::service {
using ::aidl::android::hardware::radio::RadioTechnology;
using ::android::hardware::radio::minimal::noError;
using ::ndk::ScopedAStatus;
namespace aidl = ::aidl::android::hardware::radio::modem;

RadioModem::RadioModem(std::shared_ptr<minimal::SlotContext> context)
    : minimal::RadioModem(context, {{RadioTechnology::LTE, RadioTechnology::HSPA,
                                     RadioTechnology::UMTS, RadioTechnology::GSM}}) {}

ScopedAStatus RadioModem::getImei(int32_t serial) {
    LOG_CALL;
    aidl::ImeiInfo info{
            .type = aidl::ImeiInfo::ImeiType::PRIMARY,
            .imei = s22flip::qmi::getImei(),
            .svn = "01",
    };
    respond()->getImeiResponse(noError(serial), info);
    return ScopedAStatus::ok();
}
}  // namespace android::hardware::radio::service
