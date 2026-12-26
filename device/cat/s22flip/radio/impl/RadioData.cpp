// SPDX-License-Identifier: Apache-2.0
#include "RadioData.h"
#include "../qmi_client.h"
#include <aidl/android/hardware/radio/RadioConst.h>
#include <libminradio/debug.h>
#include <libminradio/response.h>
#include <libnetdevice/libnetdevice.h>

#define RADIO_MODULE "S22Data"

namespace android::hardware::radio::service {
using ::aidl::android::hardware::radio::RadioConst;
using ::aidl::android::hardware::radio::RadioError;
using ::android::hardware::radio::minimal::errorResponse;
using ::android::hardware::radio::minimal::noError;
using ::ndk::ScopedAStatus;
namespace aidl = ::aidl::android::hardware::radio::data;
namespace aidlCommon = ::aidl::android::hardware::radio;

ScopedAStatus RadioData::setupDataCall(
        int32_t serial, aidlCommon::AccessNetwork /*accessNetwork*/,
        const aidl::DataProfileInfo& dataProfileInfo, bool /*roamingAllowed*/,
        aidl::DataRequestReason /*reason*/, const std::vector<aidl::LinkAddress>& /*addresses*/,
        const std::vector<std::string>& /*dnses*/, int32_t /*pduSessId*/,
        const std::optional<aidl::SliceInfo>& /*sliceInfo*/, bool /*matchAllRuleAllowed*/) {
    LOG_CALL << dataProfileInfo.apn;
    auto wds = s22flip::qmi::startDataCall(dataProfileInfo.apn);
    if (!wds.ok) {
        respond()->setupDataCallResponse(errorResponse(serial, RadioError::INTERNAL_ERR), {});
        return ScopedAStatus::ok();
    }
    int prefix = 24;
    bool ifaceOk = netdevice::setAddr4("wwan0", wds.ip, prefix) && netdevice::up("wwan0");
    if (!ifaceOk) {
        s22flip::qmi::stopDataCall(wds.handle);
        respond()->setupDataCallResponse(errorResponse(serial, RadioError::INTERNAL_ERR), {});
        return ScopedAStatus::ok();
    }
    std::vector<std::string> dns;
    if (!wds.dns1.empty()) dns.push_back(wds.dns1);
    if (!wds.dns2.empty()) dns.push_back(wds.dns2);
    aidl::SetupDataCallResult result{
            .cause = aidl::DataCallFailCause::NONE,
            .suggestedRetryTime = RadioConst::VALUE_UNAVAILABLE_LONG,
            .cid = setupDataCallCid(),
            .active = aidl::SetupDataCallResult::DATA_CONNECTION_STATUS_ACTIVE,
            .type = aidl::PdpProtocolType::IP,
            .ifname = "wwan0",
            .addresses = {{
                    .address = wds.ip + "/24",
                    .addressProperties = 0,
                    .deprecationTime = RadioConst::VALUE_UNAVAILABLE_LONG,
                    .expirationTime = RadioConst::VALUE_UNAVAILABLE_LONG,
            }},
            .dnses = dns,
            .gateways = wds.gw.empty() ? std::vector<std::string>{} : std::vector<std::string>{wds.gw},
            .pcscf = {},
            .mtuV4 = 1430,
            .mtuV6 = 0,
            .defaultQos = {},
            .qosSessions = {},
            .handoverFailureMode = aidl::SetupDataCallResult::HANDOVER_FAILURE_MODE_LEGACY,
            .pduSessionId = 0,
            .sliceInfo = std::nullopt,
            .trafficDescriptors = {},
    };
    setupDataCallBase(result);
    respond()->setupDataCallResponse(noError(serial), result);
    return ScopedAStatus::ok();
}
}  // namespace android::hardware::radio::service
