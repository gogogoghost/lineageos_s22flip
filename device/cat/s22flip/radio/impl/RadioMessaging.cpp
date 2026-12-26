// SPDX-License-Identifier: Apache-2.0
#include "RadioMessaging.h"

#include "../qmi_client.h"

namespace android::hardware::radio::service {

using aidl::android::hardware::radio::RadioError;
using aidl::android::hardware::radio::RadioResponseInfo;
using aidl::android::hardware::radio::RadioResponseType;
using aidl::android::hardware::radio::messaging::SendSmsResult;

RadioResponseInfo RadioMessaging::makeInfo(int32_t serial, RadioError err) {
    RadioResponseInfo info{};
    info.type = RadioResponseType::SOLICITED;
    info.serial = serial;
    info.error = err;
    return info;
}

ScopedAStatus RadioMessaging::setResponseFunctions(
        const std::shared_ptr<IRadioMessagingResponse>& rsp,
        const std::shared_ptr<IRadioMessagingIndication>& ind) {
    std::lock_guard<std::mutex> lk(mu_);
    rsp_ = rsp;
    ind_ = ind;
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::responseAcknowledgement() {
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::sendSms(int32_t serial, const GsmSmsMessage& message) {
    uint16_t ref = 0;
    bool ok = s22flip::qmi::wmsSendPdu(message.smscPdu, message.pdu, &ref);
    SendSmsResult res{};
    res.messageRef = ok ? static_cast<int32_t>(ref) : -1;
    res.errorCode = ok ? 0 : -1;
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) {
        rsp_->sendSmsResponse(makeInfo(serial, ok ? RadioError::NONE : RadioError::GENERIC_FAILURE),
                              res);
    }
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::sendSmsExpectMore(int32_t serial, const GsmSmsMessage& message) {
    uint16_t ref = 0;
    bool ok = s22flip::qmi::wmsSendPdu(message.smscPdu, message.pdu, &ref);
    SendSmsResult res{};
    res.messageRef = ok ? static_cast<int32_t>(ref) : -1;
    res.errorCode = ok ? 0 : -1;
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) {
        rsp_->sendSmsExpectMoreResponse(
                makeInfo(serial, ok ? RadioError::NONE : RadioError::GENERIC_FAILURE), res);
    }
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::sendImsSms(int32_t serial, const ImsSmsMessage&) {
    SendSmsResult res{};
    res.errorCode = -1;
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->sendImsSmsResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED), res);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::acknowledgeLastIncomingGsmSms(int32_t serial, bool,
                                                            SmsAcknowledgeFailCause) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->acknowledgeLastIncomingGsmSmsResponse(makeInfo(serial, RadioError::NONE));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::acknowledgeIncomingGsmSmsWithPdu(int32_t serial, bool,
                                                               const std::string&) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->acknowledgeIncomingGsmSmsWithPduResponse(makeInfo(serial, RadioError::NONE));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::reportSmsMemoryStatus(int32_t serial, bool) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->reportSmsMemoryStatusResponse(makeInfo(serial, RadioError::NONE));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::getSmscAddress(int32_t serial) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->getSmscAddressResponse(makeInfo(serial, RadioError::NONE), smsc_);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::setSmscAddress(int32_t serial, const std::string& smsc) {
    std::lock_guard<std::mutex> lk(mu_);
    smsc_ = smsc;
    if (rsp_) rsp_->setSmscAddressResponse(makeInfo(serial, RadioError::NONE));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::getGsmBroadcastConfig(int32_t serial) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->getGsmBroadcastConfigResponse(makeInfo(serial, RadioError::NONE), {});
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::setGsmBroadcastConfig(
        int32_t serial, const std::vector<GsmBroadcastSmsConfigInfo>&) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->setGsmBroadcastConfigResponse(makeInfo(serial, RadioError::NONE));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::setGsmBroadcastActivation(int32_t serial, bool) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->setGsmBroadcastActivationResponse(makeInfo(serial, RadioError::NONE));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::deleteSmsOnSim(int32_t serial, int32_t) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->deleteSmsOnSimResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::writeSmsToSim(int32_t serial, const SmsWriteArgs&) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->writeSmsToSimResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED), -1);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::acknowledgeLastIncomingCdmaSms(int32_t serial, const CdmaSmsAck&) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->acknowledgeLastIncomingCdmaSmsResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::deleteSmsOnRuim(int32_t serial, int32_t) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->deleteSmsOnRuimResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::getCdmaBroadcastConfig(int32_t serial) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->getCdmaBroadcastConfigResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED), {});
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::sendCdmaSms(int32_t serial, const CdmaSmsMessage&) {
    SendSmsResult res{};
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->sendCdmaSmsResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED), res);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::sendCdmaSmsExpectMore(int32_t serial, const CdmaSmsMessage&) {
    SendSmsResult res{};
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->sendCdmaSmsExpectMoreResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED), res);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::setCdmaBroadcastActivation(int32_t serial, bool) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->setCdmaBroadcastActivationResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::setCdmaBroadcastConfig(
        int32_t serial, const std::vector<CdmaBroadcastSmsConfigInfo>&) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->setCdmaBroadcastConfigResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioMessaging::writeSmsToRuim(int32_t serial, const CdmaSmsWriteArgs&) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->writeSmsToRuimResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED), -1);
    return ScopedAStatus::ok();
}

}  // namespace android::hardware::radio::service
