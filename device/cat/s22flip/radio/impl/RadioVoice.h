// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <aidl/android/hardware/radio/voice/BnRadioVoice.h>
#include <aidl/android/hardware/radio/voice/IRadioVoiceIndication.h>
#include <aidl/android/hardware/radio/voice/IRadioVoiceResponse.h>
#include <atomic>
#include <mutex>
#include <sys/types.h>

namespace android::hardware::radio::service {

using aidl::android::hardware::radio::RadioError;
using aidl::android::hardware::radio::RadioResponseInfo;
using aidl::android::hardware::radio::voice::BnRadioVoice;
using aidl::android::hardware::radio::voice::CallForwardInfo;
using aidl::android::hardware::radio::voice::Dial;
using aidl::android::hardware::radio::voice::EmergencyCallRouting;
using aidl::android::hardware::radio::voice::IRadioVoiceIndication;
using aidl::android::hardware::radio::voice::IRadioVoiceResponse;
using aidl::android::hardware::radio::voice::TtyMode;
using ndk::ScopedAStatus;

class RadioVoice : public BnRadioVoice {
  public:
    RadioVoice() = default;
    ~RadioVoice() override;

    ScopedAStatus acceptCall(int32_t serial) override;
    ScopedAStatus cancelPendingUssd(int32_t serial) override;
    ScopedAStatus conference(int32_t serial) override;
    ScopedAStatus dial(int32_t serial, const Dial& dialInfo) override;
    ScopedAStatus emergencyDial(int32_t serial, const Dial& dialInfo, int32_t categories,
                                const std::vector<std::string>& urns,
                                EmergencyCallRouting routing, bool hasKnownUserIntentEmergency,
                                bool isTesting) override;
    ScopedAStatus exitEmergencyCallbackMode(int32_t serial) override;
    ScopedAStatus explicitCallTransfer(int32_t serial) override;
    ScopedAStatus getCallForwardStatus(int32_t serial, const CallForwardInfo& info) override;
    ScopedAStatus getCallWaiting(int32_t serial, int32_t serviceClass) override;
    ScopedAStatus getClip(int32_t serial) override;
    ScopedAStatus getClir(int32_t serial) override;
    ScopedAStatus getCurrentCalls(int32_t serial) override;
    ScopedAStatus getLastCallFailCause(int32_t serial) override;
    ScopedAStatus getMute(int32_t serial) override;
    ScopedAStatus getPreferredVoicePrivacy(int32_t serial) override;
    ScopedAStatus getTtyMode(int32_t serial) override;
    ScopedAStatus handleStkCallSetupRequestFromSim(int32_t serial, bool accept) override;
    ScopedAStatus hangup(int32_t serial, int32_t gsmIndex) override;
    ScopedAStatus hangupForegroundResumeBackground(int32_t serial) override;
    ScopedAStatus hangupWaitingOrBackground(int32_t serial) override;
    ScopedAStatus isVoNrEnabled(int32_t serial) override;
    ScopedAStatus rejectCall(int32_t serial) override;
    ScopedAStatus responseAcknowledgement() override;
    ScopedAStatus sendBurstDtmf(int32_t serial, const std::string& dtmf, int32_t on,
                                int32_t off) override;
    ScopedAStatus sendCdmaFeatureCode(int32_t serial, const std::string& featureCode) override;
    ScopedAStatus sendDtmf(int32_t serial, const std::string& s) override;
    ScopedAStatus sendUssd(int32_t serial, const std::string& ussd) override;
    ScopedAStatus separateConnection(int32_t serial, int32_t gsmIndex) override;
    ScopedAStatus setCallForward(int32_t serial, const CallForwardInfo& info) override;
    ScopedAStatus setCallWaiting(int32_t serial, bool enable, int32_t serviceClass) override;
    ScopedAStatus setClir(int32_t serial, int32_t status) override;
    ScopedAStatus setMute(int32_t serial, bool enable) override;
    ScopedAStatus setPreferredVoicePrivacy(int32_t serial, bool enable) override;
    ScopedAStatus setResponseFunctions(
            const std::shared_ptr<IRadioVoiceResponse>& rsp,
            const std::shared_ptr<IRadioVoiceIndication>& ind) override;
    ScopedAStatus setTtyMode(int32_t serial, TtyMode mode) override;
    ScopedAStatus setVoNrEnabled(int32_t serial, bool enable) override;
    ScopedAStatus startDtmf(int32_t serial, const std::string& s) override;
    ScopedAStatus stopDtmf(int32_t serial) override;
    ScopedAStatus switchWaitingOrHoldingAndActive(int32_t serial) override;

  private:
    RadioResponseInfo makeInfo(int32_t serial, RadioError err);
    void startVoiceAudioLocked();
    void stopVoiceAudioLocked();

    std::mutex mu_;
    std::shared_ptr<IRadioVoiceResponse> rsp_;
    std::shared_ptr<IRadioVoiceIndication> ind_;
    bool muted_ = false;
    pid_t voicePid_ = -1;
};

}  // namespace android::hardware::radio::service
