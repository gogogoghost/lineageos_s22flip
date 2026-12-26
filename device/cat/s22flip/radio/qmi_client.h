// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace s22flip::qmi {

struct VoiceCall {
    uint8_t id = 0;
    uint8_t state = 0;  // QMI: 1=orig, 2=incoming, 3=conv, 5=alert, 6=hold, 7=wait
    uint8_t type = 0;
    uint8_t dir = 0;    // 1=MO, 2=MT
    std::string number;
};

struct UimStatus {
    bool ok = false;
    uint8_t numCards = 0;
    uint8_t cardState = 0;  // 0=absent, 1=present, 2=error
    uint8_t upinState = 0;
    uint8_t numApps = 0;
};

struct NasStatus {
    bool ok = false;
    uint8_t regState = 0;  // 0=not-reg, 1=reg, 2=searching, 3=denied
    uint8_t rat = 0;       // 4=GSM, 5=UMTS, 8=LTE
    uint16_t mcc = 0;
    uint16_t mnc = 0;
    std::string desc;
    int rssiDbm = -128;
};

struct WdsSession {
    bool ok = false;
    uint32_t handle = 0;
    std::string ip;
    std::string gw;
    std::string mask;
    std::string dns1;
    std::string dns2;
};

std::string getImei();
bool setRadioOnline(bool online);
UimStatus getUimStatus();
NasStatus getNasStatus();
bool openDpmPort();
WdsSession startDataCall(const std::string& apn);
bool stopDataCall(uint32_t handle);

// QMI Voice (svc 9)
bool voiceDial(const std::string& number, uint8_t* outCallId);
bool voiceAnswer(uint8_t callId);
bool voiceHangup(uint8_t callId);
std::vector<VoiceCall> voiceList();

// QMI WMS (svc 5) — raw GSM/WCDMA PDU hex strings
bool wmsSendPdu(const std::string& smscPduHex, const std::string& tpduHex,
                uint16_t* outMessageRef);

}  // namespace s22flip::qmi
