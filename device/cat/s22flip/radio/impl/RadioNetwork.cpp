// SPDX-License-Identifier: Apache-2.0
#include "RadioNetwork.h"
#include "../qmi_client.h"
#include <cstdio>
#include <libminradio/debug.h>
#include <libminradio/network/structs.h>
#include <libminradio/response.h>

#define RADIO_MODULE "S22Network"

namespace android::hardware::radio::service {
using ::aidl::android::hardware::radio::AccessNetwork;
using ::aidl::android::hardware::radio::RadioConst;
using ::aidl::android::hardware::radio::RadioTechnology;
using ::android::hardware::radio::minimal::noError;
using ::ndk::ScopedAStatus;
namespace aidl = ::aidl::android::hardware::radio::network;

ScopedAStatus RadioNetwork::getDataRegistrationState(int32_t serial) {
    LOG_CALL;
    auto nas = s22flip::qmi::getNasStatus();
    char mccStr[8] = {}, mncStr[8] = {}, plmn[16] = {};
    if (nas.mcc) {
        std::snprintf(mccStr, sizeof(mccStr), "%03u", nas.mcc);
        std::snprintf(mncStr, sizeof(mncStr), "%02u", nas.mnc);
        std::snprintf(plmn, sizeof(plmn), "%03u%02u", nas.mcc, nas.mnc);
    }
    aidl::RegState reg = aidl::RegState::NOT_REG_MT_NOT_SEARCHING_OP;
    if (nas.regState == 1) reg = aidl::RegState::REG_HOME;
    else if (nas.regState == 2) reg = aidl::RegState::NOT_REG_MT_SEARCHING_OP;
    else if (nas.regState == 3) reg = aidl::RegState::REG_DENIED;

    RadioTechnology rat = RadioTechnology::UNKNOWN;
    if (nas.rat == 8) rat = RadioTechnology::LTE;
    else if (nas.rat == 5) rat = RadioTechnology::UMTS;
    else if (nas.rat == 4) rat = RadioTechnology::GSM;

    aidl::CellIdentityLte cellid{
            .mcc = mccStr,
            .mnc = mncStr,
            .ci = RadioConst::VALUE_UNAVAILABLE,
            .pci = RadioConst::VALUE_UNAVAILABLE,
            .tac = RadioConst::VALUE_UNAVAILABLE,
            .earfcn = RadioConst::VALUE_UNAVAILABLE,
            .operatorNames = {
                    .alphaLong = nas.desc.empty() ? plmn : nas.desc,
                    .alphaShort = nas.desc.empty() ? plmn : nas.desc,
                    .operatorNumeric = plmn,
                    .status = aidl::OperatorInfo::STATUS_CURRENT,
            },
            .bandwidth = RadioConst::VALUE_UNAVAILABLE,
            .additionalPlmns = {},
            .csgInfo = std::nullopt,
            .bands = {},
    };
    aidl::RegStateResult res{
            .regState = reg,
            .rat = rat,
            .reasonForDenial = aidl::RegistrationFailCause::NONE,
            .cellIdentity = cellid,
            .registeredPlmn = plmn,
            .accessTechnologySpecificInfo = aidl::EutranRegistrationInfo{},
    };
    respond()->getDataRegistrationStateResponse(noError(serial), res);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioNetwork::getNetworkSelectionMode(int32_t serial) {
    LOG_CALL;
    respond()->getNetworkSelectionModeResponse(noError(serial), mManual);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioNetwork::setNetworkSelectionModeAutomatic(int32_t serial) {
    LOG_CALL;
    mManual = false;
    respond()->setNetworkSelectionModeAutomaticResponse(noError(serial));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioNetwork::setNetworkSelectionModeManual(int32_t serial,
                                                          const std::string& /*op*/,
                                                          AccessNetwork /*ran*/) {
    LOG_CALL;
    mManual = true;
    respond()->setNetworkSelectionModeManualResponse(noError(serial));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioNetwork::getSignalStrength(int32_t serial) {
    LOG_CALL;
    auto nas = s22flip::qmi::getNasStatus();
    auto signal = minimal::structs::makeSignalStrength();
    int rsrp = (nas.rssiDbm < 0 && nas.rssiDbm > -140) ? -nas.rssiDbm : RadioConst::VALUE_UNAVAILABLE;
    int asu = (nas.rssiDbm > -113 && nas.rssiDbm <= -51) ? (nas.rssiDbm + 113) / 2 : 99;
    signal.lte = {
            asu,
            rsrp,
            RadioConst::VALUE_UNAVAILABLE,
            RadioConst::VALUE_UNAVAILABLE,
            RadioConst::VALUE_UNAVAILABLE,
            RadioConst::VALUE_UNAVAILABLE,
            RadioConst::VALUE_UNAVAILABLE,
    };
    respond()->getSignalStrengthResponse(noError(serial), signal);
    return ScopedAStatus::ok();
}
}  // namespace android::hardware::radio::service
