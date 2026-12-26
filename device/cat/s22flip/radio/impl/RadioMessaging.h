// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <aidl/android/hardware/radio/messaging/BnRadioMessaging.h>
#include <aidl/android/hardware/radio/messaging/IRadioMessagingIndication.h>
#include <aidl/android/hardware/radio/messaging/IRadioMessagingResponse.h>
#include <mutex>

namespace android::hardware::radio::service {

using aidl::android::hardware::radio::RadioError;
using aidl::android::hardware::radio::RadioResponseInfo;
using aidl::android::hardware::radio::messaging::BnRadioMessaging;
using aidl::android::hardware::radio::messaging::CdmaBroadcastSmsConfigInfo;
using aidl::android::hardware::radio::messaging::CdmaSmsAck;
using aidl::android::hardware::radio::messaging::CdmaSmsMessage;
using aidl::android::hardware::radio::messaging::CdmaSmsWriteArgs;
using aidl::android::hardware::radio::messaging::GsmBroadcastSmsConfigInfo;
using aidl::android::hardware::radio::messaging::GsmSmsMessage;
using aidl::android::hardware::radio::messaging::IRadioMessagingIndication;
using aidl::android::hardware::radio::messaging::IRadioMessagingResponse;
using aidl::android::hardware::radio::messaging::ImsSmsMessage;
using aidl::android::hardware::radio::messaging::SmsAcknowledgeFailCause;
using aidl::android::hardware::radio::messaging::SmsWriteArgs;
using ndk::ScopedAStatus;

class RadioMessaging : public BnRadioMessaging {
  public:
    RadioMessaging() = default;
    ~RadioMessaging() override = default;

    ScopedAStatus acknowledgeIncomingGsmSmsWithPdu(int32_t serial, bool success,
                                                   const std::string& ackPdu) override;
    ScopedAStatus acknowledgeLastIncomingCdmaSms(int32_t serial, const CdmaSmsAck& ack) override;
    ScopedAStatus acknowledgeLastIncomingGsmSms(int32_t serial, bool success,
                                                SmsAcknowledgeFailCause cause) override;
    ScopedAStatus deleteSmsOnRuim(int32_t serial, int32_t index) override;
    ScopedAStatus deleteSmsOnSim(int32_t serial, int32_t index) override;
    ScopedAStatus getCdmaBroadcastConfig(int32_t serial) override;
    ScopedAStatus getGsmBroadcastConfig(int32_t serial) override;
    ScopedAStatus getSmscAddress(int32_t serial) override;
    ScopedAStatus reportSmsMemoryStatus(int32_t serial, bool available) override;
    ScopedAStatus responseAcknowledgement() override;
    ScopedAStatus sendCdmaSms(int32_t serial, const CdmaSmsMessage& sms) override;
    ScopedAStatus sendCdmaSmsExpectMore(int32_t serial, const CdmaSmsMessage& sms) override;
    ScopedAStatus sendImsSms(int32_t serial, const ImsSmsMessage& message) override;
    ScopedAStatus sendSms(int32_t serial, const GsmSmsMessage& message) override;
    ScopedAStatus sendSmsExpectMore(int32_t serial, const GsmSmsMessage& message) override;
    ScopedAStatus setCdmaBroadcastActivation(int32_t serial, bool activate) override;
    ScopedAStatus setCdmaBroadcastConfig(
            int32_t serial, const std::vector<CdmaBroadcastSmsConfigInfo>& info) override;
    ScopedAStatus setGsmBroadcastActivation(int32_t serial, bool activate) override;
    ScopedAStatus setGsmBroadcastConfig(
            int32_t serial, const std::vector<GsmBroadcastSmsConfigInfo>& info) override;
    ScopedAStatus setResponseFunctions(
            const std::shared_ptr<IRadioMessagingResponse>& rsp,
            const std::shared_ptr<IRadioMessagingIndication>& ind) override;
    ScopedAStatus setSmscAddress(int32_t serial, const std::string& smsc) override;
    ScopedAStatus writeSmsToRuim(int32_t serial, const CdmaSmsWriteArgs& sms) override;
    ScopedAStatus writeSmsToSim(int32_t serial, const SmsWriteArgs& args) override;

  private:
    RadioResponseInfo makeInfo(int32_t serial, RadioError err);

    std::mutex mu_;
    std::shared_ptr<IRadioMessagingResponse> rsp_;
    std::shared_ptr<IRadioMessagingIndication> ind_;
    std::string smsc_;
};

}  // namespace android::hardware::radio::service
