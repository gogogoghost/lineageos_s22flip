// SPDX-License-Identifier: Apache-2.0
#include "RadioVoice.h"

#include "../qmi_client.h"

#include <android-base/logging.h>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

namespace android::hardware::radio::service {

using aidl::android::hardware::radio::RadioError;
using aidl::android::hardware::radio::RadioIndicationType;
using aidl::android::hardware::radio::RadioResponseInfo;
using aidl::android::hardware::radio::RadioResponseType;
using aidl::android::hardware::radio::voice::Call;
using aidl::android::hardware::radio::voice::ClipStatus;
using aidl::android::hardware::radio::voice::LastCallFailCause;
using aidl::android::hardware::radio::voice::LastCallFailCauseInfo;

namespace {

int mapQmiCallState(uint8_t s) {
    switch (s) {
        case 1: return Call::STATE_DIALING;
        case 2: return Call::STATE_INCOMING;
        case 3: return Call::STATE_ACTIVE;
        case 5: return Call::STATE_ALERTING;
        case 6: return Call::STATE_HOLDING;
        case 7: return Call::STATE_WAITING;
        default: return Call::STATE_ACTIVE;
    }
}

}  // namespace

RadioVoice::~RadioVoice() {
    std::lock_guard<std::mutex> lk(mu_);
    stopVoiceAudioLocked();
}

RadioResponseInfo RadioVoice::makeInfo(int32_t serial, RadioError err) {
    RadioResponseInfo info{};
    info.type = RadioResponseType::SOLICITED;
    info.serial = serial;
    info.error = err;
    return info;
}

void RadioVoice::startVoiceAudioLocked() {
    if (voicePid_ > 0) return;
    if (access("/vendor/bin/s22flip-voice", X_OK) != 0) return;
    pid_t pid = fork();
    if (pid == 0) {
        execl("/vendor/bin/s22flip-voice", "s22flip-voice", "earpiece", nullptr);
        _exit(127);
    }
    if (pid > 0) {
        voicePid_ = pid;
        LOG(INFO) << "started s22flip-voice pid=" << pid;
    }
}

void RadioVoice::stopVoiceAudioLocked() {
    if (voicePid_ <= 0) return;
    kill(voicePid_, SIGTERM);
    waitpid(voicePid_, nullptr, WNOHANG);
    LOG(INFO) << "stopped s22flip-voice pid=" << voicePid_;
    voicePid_ = -1;
}

ScopedAStatus RadioVoice::setResponseFunctions(
        const std::shared_ptr<IRadioVoiceResponse>& rsp,
        const std::shared_ptr<IRadioVoiceIndication>& ind) {
    std::lock_guard<std::mutex> lk(mu_);
    rsp_ = rsp;
    ind_ = ind;
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::responseAcknowledgement() {
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::dial(int32_t serial, const Dial& dialInfo) {
    uint8_t cid = 0;
    bool ok = s22flip::qmi::voiceDial(dialInfo.address, &cid);
    std::lock_guard<std::mutex> lk(mu_);
    if (ok) startVoiceAudioLocked();
    if (rsp_) rsp_->dialResponse(makeInfo(serial, ok ? RadioError::NONE : RadioError::MODEM_ERR));
    if (ok && ind_) ind_->callStateChanged(RadioIndicationType::UNSOLICITED);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::emergencyDial(int32_t serial, const Dial& dialInfo, int32_t,
                                        const std::vector<std::string>&, EmergencyCallRouting,
                                        bool, bool) {
    uint8_t cid = 0;
    bool ok = s22flip::qmi::voiceDial(dialInfo.address, &cid);
    std::lock_guard<std::mutex> lk(mu_);
    if (ok) startVoiceAudioLocked();
    if (rsp_) {
        rsp_->emergencyDialResponse(
                makeInfo(serial, ok ? RadioError::NONE : RadioError::MODEM_ERR));
    }
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::acceptCall(int32_t serial) {
    auto calls = s22flip::qmi::voiceList();
    bool ok = false;
    for (const auto& c : calls) {
        if (c.state == 2 || c.state == 7) {
            ok = s22flip::qmi::voiceAnswer(c.id);
            break;
        }
    }
    std::lock_guard<std::mutex> lk(mu_);
    if (ok) startVoiceAudioLocked();
    if (rsp_) {
        rsp_->acceptCallResponse(makeInfo(serial, ok ? RadioError::NONE : RadioError::INVALID_STATE));
    }
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::hangup(int32_t serial, int32_t gsmIndex) {
    bool ok = s22flip::qmi::voiceHangup(static_cast<uint8_t>(gsmIndex));
    auto rem = s22flip::qmi::voiceList();
    std::lock_guard<std::mutex> lk(mu_);
    if (rem.empty()) stopVoiceAudioLocked();
    if (rsp_) {
        rsp_->hangupConnectionResponse(
                makeInfo(serial, ok ? RadioError::NONE : RadioError::MODEM_ERR));
    }
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::rejectCall(int32_t serial) {
    auto calls = s22flip::qmi::voiceList();
    bool ok = false;
    for (const auto& c : calls) {
        if (c.state == 2 || c.state == 7) {
            ok = s22flip::qmi::voiceHangup(c.id);
            break;
        }
    }
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) {
        rsp_->rejectCallResponse(makeInfo(serial, ok ? RadioError::NONE : RadioError::INVALID_STATE));
    }
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::getCurrentCalls(int32_t serial) {
    auto qcalls = s22flip::qmi::voiceList();
    std::vector<Call> out;
    out.reserve(qcalls.size());
    for (const auto& qc : qcalls) {
        Call c{};
        c.state = mapQmiCallState(qc.state);
        c.index = qc.id;
        c.toa = (!qc.number.empty() && qc.number[0] == '+') ? 145 : 129;
        c.isMT = (qc.dir == 2);
        c.isVoice = true;
        c.number = qc.number;
        c.numberPresentation = Call::PRESENTATION_ALLOWED;
        c.namePresentation = Call::PRESENTATION_UNKNOWN;
        out.push_back(std::move(c));
    }
    std::lock_guard<std::mutex> lk(mu_);
    if (qcalls.empty()) stopVoiceAudioLocked();
    if (rsp_) rsp_->getCurrentCallsResponse(makeInfo(serial, RadioError::NONE), out);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::getLastCallFailCause(int32_t serial) {
    LastCallFailCauseInfo fc{};
    fc.causeCode = LastCallFailCause::NORMAL;
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->getLastCallFailCauseResponse(makeInfo(serial, RadioError::NONE), fc);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::setMute(int32_t serial, bool enable) {
    std::lock_guard<std::mutex> lk(mu_);
    muted_ = enable;
    if (rsp_) rsp_->setMuteResponse(makeInfo(serial, RadioError::NONE));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::getMute(int32_t serial) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->getMuteResponse(makeInfo(serial, RadioError::NONE), muted_);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::hangupForegroundResumeBackground(int32_t serial) {
    auto calls = s22flip::qmi::voiceList();
    for (const auto& c : calls) {
        if (c.state == 3 || c.state == 1 || c.state == 5) s22flip::qmi::voiceHangup(c.id);
    }
    std::lock_guard<std::mutex> lk(mu_);
    stopVoiceAudioLocked();
    if (rsp_) rsp_->hangupForegroundResumeBackgroundResponse(makeInfo(serial, RadioError::NONE));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::hangupWaitingOrBackground(int32_t serial) {
    auto calls = s22flip::qmi::voiceList();
    for (const auto& c : calls) {
        if (c.state == 6 || c.state == 7) s22flip::qmi::voiceHangup(c.id);
    }
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->hangupWaitingOrBackgroundResponse(makeInfo(serial, RadioError::NONE));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::getPreferredVoicePrivacy(int32_t serial) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->getPreferredVoicePrivacyResponse(makeInfo(serial, RadioError::NONE), false);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::setPreferredVoicePrivacy(int32_t serial, bool) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) {
        rsp_->setPreferredVoicePrivacyResponse(
                makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED));
    }
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::getTtyMode(int32_t serial) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->getTtyModeResponse(makeInfo(serial, RadioError::NONE), TtyMode::OFF);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::setTtyMode(int32_t serial, TtyMode) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->setTtyModeResponse(makeInfo(serial, RadioError::NONE));
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::isVoNrEnabled(int32_t serial) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->isVoNrEnabledResponse(makeInfo(serial, RadioError::NONE), false);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::setVoNrEnabled(int32_t serial, bool) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->setVoNrEnabledResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED));
    return ScopedAStatus::ok();
}

#define VOICE_UNSUPPORTED(fn, rspFn, ...)                                           \
    ScopedAStatus RadioVoice::fn(__VA_ARGS__) {                                     \
        std::lock_guard<std::mutex> lk(mu_);                                        \
        if (rsp_) rsp_->rspFn(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED)); \
        return ScopedAStatus::ok();                                                 \
    }

VOICE_UNSUPPORTED(cancelPendingUssd, cancelPendingUssdResponse, int32_t serial)
VOICE_UNSUPPORTED(conference, conferenceResponse, int32_t serial)
VOICE_UNSUPPORTED(exitEmergencyCallbackMode, exitEmergencyCallbackModeResponse, int32_t serial)
VOICE_UNSUPPORTED(explicitCallTransfer, explicitCallTransferResponse, int32_t serial)
VOICE_UNSUPPORTED(handleStkCallSetupRequestFromSim, handleStkCallSetupRequestFromSimResponse, int32_t serial, bool)
VOICE_UNSUPPORTED(sendBurstDtmf, sendBurstDtmfResponse, int32_t serial, const std::string&, int32_t, int32_t)
VOICE_UNSUPPORTED(sendCdmaFeatureCode, sendCdmaFeatureCodeResponse, int32_t serial, const std::string&)
VOICE_UNSUPPORTED(sendDtmf, sendDtmfResponse, int32_t serial, const std::string&)
VOICE_UNSUPPORTED(sendUssd, sendUssdResponse, int32_t serial, const std::string&)
VOICE_UNSUPPORTED(separateConnection, separateConnectionResponse, int32_t serial, int32_t)
VOICE_UNSUPPORTED(setCallForward, setCallForwardResponse, int32_t serial, const CallForwardInfo&)
VOICE_UNSUPPORTED(setCallWaiting, setCallWaitingResponse, int32_t serial, bool, int32_t)
VOICE_UNSUPPORTED(setClir, setClirResponse, int32_t serial, int32_t)
VOICE_UNSUPPORTED(startDtmf, startDtmfResponse, int32_t serial, const std::string&)
VOICE_UNSUPPORTED(stopDtmf, stopDtmfResponse, int32_t serial)
VOICE_UNSUPPORTED(switchWaitingOrHoldingAndActive, switchWaitingOrHoldingAndActiveResponse, int32_t serial)

ScopedAStatus RadioVoice::getCallForwardStatus(int32_t serial, const CallForwardInfo&) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->getCallForwardStatusResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED), {});
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::getCallWaiting(int32_t serial, int32_t) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->getCallWaitingResponse(makeInfo(serial, RadioError::REQUEST_NOT_SUPPORTED), false, 0);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::getClip(int32_t serial) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->getClipResponse(makeInfo(serial, RadioError::NONE), ClipStatus::UNKNOWN);
    return ScopedAStatus::ok();
}

ScopedAStatus RadioVoice::getClir(int32_t serial) {
    std::lock_guard<std::mutex> lk(mu_);
    if (rsp_) rsp_->getClirResponse(makeInfo(serial, RadioError::NONE), 0, 0);
    return ScopedAStatus::ok();
}

}  // namespace android::hardware::radio::service
