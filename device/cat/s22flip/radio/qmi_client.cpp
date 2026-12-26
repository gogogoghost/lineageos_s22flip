// SPDX-License-Identifier: Apache-2.0
#include "qmi_client.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <vector>

#ifndef AF_QIPCRTR
#define AF_QIPCRTR 42
#endif

namespace s22flip::qmi {
namespace {

struct sockaddr_qrtr {
    sa_family_t sq_family;
    uint32_t sq_node;
    uint32_t sq_port;
};

struct qrtr_ctrl_pkt_min {
    uint32_t cmd;
    uint32_t service;
    uint32_t instance;
    uint32_t node;
    uint32_t port;
} __attribute__((packed));

constexpr uint32_t kQrtrPortCtrl = 0xfffffffeu;
constexpr uint32_t kSvcWds = 1;
constexpr uint32_t kSvcDms = 2;
constexpr uint32_t kSvcNas = 3;
constexpr uint32_t kSvcWms = 5;
constexpr uint32_t kSvcVoice = 9;
constexpr uint32_t kSvcUim = 11;
constexpr uint32_t kSvcDpm = 47;

std::mutex g_mu;
uint16_t g_txn = 1;

int openSock() {
    int fd = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct timeval tv { .tv_sec = 3, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

bool lookupSvc(uint32_t svc, uint32_t* node, uint32_t* port) {
    int fd = openSock();
    if (fd < 0) return false;
    struct sockaddr_qrtr sq{};
    sq.sq_family = AF_QIPCRTR;
    socklen_t sl = sizeof(sq);
    if (getsockname(fd, reinterpret_cast<struct sockaddr*>(&sq), &sl) < 0) {
        close(fd);
        return false;
    }
    sq.sq_port = kQrtrPortCtrl;
    qrtr_ctrl_pkt_min req{};
    req.cmd = 10;
    req.service = svc;
    if (sendto(fd, &req, sizeof(req), 0, reinterpret_cast<struct sockaddr*>(&sq), sizeof(sq)) < 0) {
        close(fd);
        return false;
    }
    bool found = false;
    for (int i = 0; i < 64; i++) {
        qrtr_ctrl_pkt_min rsp{};
        ssize_t n = recv(fd, &rsp, sizeof(rsp), 0);
        if (n < static_cast<ssize_t>(sizeof(rsp))) break;
        if (rsp.cmd == 4 && rsp.service == 0 && rsp.node == 0 && rsp.port == 0) break;
        if (rsp.cmd == 4 && rsp.service == svc) {
            *node = rsp.node;
            *port = rsp.port;
            found = true;
        }
    }
    close(fd);
    return found;
}

bool transactFd(int fd, uint32_t node, uint32_t port, uint16_t msgId,
                const std::vector<uint8_t>& tlvs, std::vector<uint8_t>* rsp) {
    if (7 + tlvs.size() > 2048) return false;
    std::vector<uint8_t> pkt(7 + tlvs.size());
    uint16_t txn = g_txn++;
    pkt[0] = 0x00;
    pkt[1] = static_cast<uint8_t>(txn & 0xff);
    pkt[2] = static_cast<uint8_t>(txn >> 8);
    pkt[3] = static_cast<uint8_t>(msgId & 0xff);
    pkt[4] = static_cast<uint8_t>(msgId >> 8);
    pkt[5] = static_cast<uint8_t>(tlvs.size() & 0xff);
    pkt[6] = static_cast<uint8_t>(tlvs.size() >> 8);
    if (!tlvs.empty()) std::memcpy(pkt.data() + 7, tlvs.data(), tlvs.size());

    struct sockaddr_qrtr dst{};
    dst.sq_family = AF_QIPCRTR;
    dst.sq_node = node;
    dst.sq_port = port;
    if (sendto(fd, pkt.data(), pkt.size(), 0,
               reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst)) < 0)
        return false;

    uint8_t buf[4096];
    for (int tries = 0; tries < 10; tries++) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 7) return false;
        uint16_t rMsg = static_cast<uint16_t>(buf[3] | (buf[4] << 8));
        uint16_t rLen = static_cast<uint16_t>(buf[5] | (buf[6] << 8));
        if (buf[0] == 0x02 && rMsg == msgId && static_cast<size_t>(7 + rLen) <= static_cast<size_t>(n)) {
            rsp->assign(buf + 7, buf + 7 + rLen);
            return true;
        }
    }
    return false;
}

bool transact(uint32_t svc, uint16_t msgId, const std::vector<uint8_t>& tlvs,
              std::vector<uint8_t>* rsp) {
    uint32_t node = 0, port = 0;
    if (!lookupSvc(svc, &node, &port)) return false;
    int fd = openSock();
    if (fd < 0) return false;
    bool ok = transactFd(fd, node, port, msgId, tlvs, rsp);
    close(fd);
    return ok;
}

bool findTlv(const std::vector<uint8_t>& buf, uint8_t type, const uint8_t** val, uint16_t* vlen) {
    size_t off = 0;
    while (off + 3 <= buf.size()) {
        uint8_t t = buf[off];
        uint16_t l = static_cast<uint16_t>(buf[off + 1] | (buf[off + 2] << 8));
        if (off + 3 + l > buf.size()) break;
        if (t == type) {
            *val = buf.data() + off + 3;
            *vlen = l;
            return true;
        }
        off += 3 + l;
    }
    return false;
}

bool checkResult(const std::vector<uint8_t>& buf) {
    const uint8_t* v = nullptr;
    uint16_t vl = 0;
    if (findTlv(buf, 0x02, &v, &vl) && vl >= 4) {
        uint16_t res = static_cast<uint16_t>(v[0] | (v[1] << 8));
        return res == 0;
    }
    return true;
}

std::string ipv4FromTlv(const std::vector<uint8_t>& buf, uint8_t type) {
    const uint8_t* v = nullptr;
    uint16_t vl = 0;
    if (!findTlv(buf, type, &v, &vl) || vl < 4) return {};
    char s[32];
    std::snprintf(s, sizeof(s), "%u.%u.%u.%u", v[3], v[2], v[1], v[0]);
    return s;
}

}  // namespace

std::string getImei() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<uint8_t> rsp;
    if (!transact(kSvcDms, 0x0025, {}, &rsp) || !checkResult(rsp)) return "000000000000000";
    const uint8_t* v = nullptr;
    uint16_t vl = 0;
    if (findTlv(rsp, 0x11, &v, &vl) && vl > 0)
        return std::string(reinterpret_cast<const char*>(v), vl);
    return "000000000000000";
}

bool setRadioOnline(bool online) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<uint8_t> tlv = {0x01, 0x01, 0x00, static_cast<uint8_t>(online ? 0 : 1)};
    std::vector<uint8_t> rsp;
    return transact(kSvcDms, 0x002e, tlv, &rsp) && checkResult(rsp);
}

UimStatus getUimStatus() {
    std::lock_guard<std::mutex> lk(g_mu);
    UimStatus st;
    std::vector<uint8_t> rsp;
    if (!transact(kSvcUim, 0x002f, {}, &rsp) || !checkResult(rsp)) return st;
    const uint8_t* v = nullptr;
    uint16_t vl = 0;
    if (!findTlv(rsp, 0x10, &v, &vl) || vl < 9) return st;
    st.ok = true;
    st.numCards = v[8];
    if (st.numCards >= 1 && vl >= 14) {
        st.cardState = v[9];
        st.upinState = v[10];
        st.numApps = v[13];
    }
    return st;
}

NasStatus getNasStatus() {
    std::lock_guard<std::mutex> lk(g_mu);
    NasStatus st;
    std::vector<uint8_t> rsp;
    if (transact(kSvcNas, 0x0024, {}, &rsp) && checkResult(rsp)) {
        st.ok = true;
        const uint8_t* v = nullptr;
        uint16_t vl = 0;
        if (findTlv(rsp, 0x01, &v, &vl) && vl >= 6) {
            st.regState = v[0];
            if (v[5] > 0 && vl >= 7) st.rat = v[6];
        }
        if (findTlv(rsp, 0x12, &v, &vl) && vl >= 5) {
            st.mcc = static_cast<uint16_t>(v[0] | (v[1] << 8));
            st.mnc = static_cast<uint16_t>(v[2] | (v[3] << 8));
            uint8_t dl = v[4];
            if (dl <= vl - 5) st.desc.assign(reinterpret_cast<const char*>(v + 5), dl);
        }
    }
    if (transact(kSvcNas, 0x0020, {}, &rsp) && checkResult(rsp)) {
        const uint8_t* v = nullptr;
        uint16_t vl = 0;
        if (findTlv(rsp, 0x01, &v, &vl) && vl >= 2)
            st.rssiDbm = static_cast<int8_t>(v[0]);
    }
    return st;
}

bool openDpmPort() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<uint8_t> tlv(20, 0);
    tlv[0] = 0x11; tlv[1] = 17; tlv[2] = 0; tlv[3] = 1;
    uint32_t ep = 3, iface = 1, rx = 1, tx = 1;
    std::memcpy(tlv.data() + 4, &ep, 4);
    std::memcpy(tlv.data() + 8, &iface, 4);
    std::memcpy(tlv.data() + 12, &rx, 4);
    std::memcpy(tlv.data() + 16, &tx, 4);
    std::vector<uint8_t> rsp;
    return transact(kSvcDpm, 0x0020, tlv, &rsp) && checkResult(rsp);
}

WdsSession startDataCall(const std::string& apn) {
    std::lock_guard<std::mutex> lk(g_mu);
    WdsSession s;
    uint32_t node = 0, port = 0;
    if (!lookupSvc(kSvcWds, &node, &port)) return s;
    int fd = openSock();
    if (fd < 0) return s;

    std::vector<uint8_t> tlv;
    if (!apn.empty() && apn.size() <= 100) {
        tlv.push_back(0x14);
        tlv.push_back(static_cast<uint8_t>(apn.size() & 0xff));
        tlv.push_back(static_cast<uint8_t>(apn.size() >> 8));
        tlv.insert(tlv.end(), apn.begin(), apn.end());
    }
    tlv.push_back(0x19); tlv.push_back(1); tlv.push_back(0); tlv.push_back(4);

    std::vector<uint8_t> rsp;
    if (!transactFd(fd, node, port, 0x0020, tlv, &rsp) || !checkResult(rsp)) {
        close(fd);
        return s;
    }
    const uint8_t* v = nullptr;
    uint16_t vl = 0;
    if (findTlv(rsp, 0x01, &v, &vl) && vl >= 4) std::memcpy(&s.handle, v, 4);

    std::vector<uint8_t> stlv = {0x10, 4, 0, 0xf8, 0x1f, 0x00, 0x00};
    if (transactFd(fd, node, port, 0x002d, stlv, &rsp) && checkResult(rsp)) {
        s.ip = ipv4FromTlv(rsp, 0x1e);
        s.gw = ipv4FromTlv(rsp, 0x20);
        s.mask = ipv4FromTlv(rsp, 0x21);
        s.dns1 = ipv4FromTlv(rsp, 0x15);
        s.dns2 = ipv4FromTlv(rsp, 0x16);
        s.ok = !s.ip.empty();
    }
    close(fd);
    return s;
}

bool stopDataCall(uint32_t handle) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<uint8_t> tlv = {0x01, 4, 0, 0, 0, 0, 0};
    std::memcpy(tlv.data() + 3, &handle, 4);
    std::vector<uint8_t> rsp;
    return transact(kSvcWds, 0x0021, tlv, &rsp) && checkResult(rsp);
}

static bool hexDecode(const std::string& hex, std::vector<uint8_t>* out) {
    if (hex.size() % 2 != 0) return false;
    out->reserve(out->size() + hex.size() / 2);
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < hex.size(); i += 2) {
        int hi = nibble(hex[i]);
        int lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out->push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return true;
}

bool voiceDial(const std::string& number, uint8_t* outCallId) {
    if (number.empty() || number.size() > 64) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<uint8_t> tlv;
    tlv.push_back(0x01);
    tlv.push_back(static_cast<uint8_t>(number.size()));
    tlv.push_back(0x00);
    tlv.insert(tlv.end(), number.begin(), number.end());
    tlv.push_back(0x10);
    tlv.push_back(0x01);
    tlv.push_back(0x00);
    tlv.push_back(0x00);  // CALL_TYPE_VOICE
    std::vector<uint8_t> rsp;
    if (!transact(kSvcVoice, 0x0020, tlv, &rsp) || !checkResult(rsp)) return false;
    const uint8_t* v = nullptr;
    uint16_t vl = 0;
    if (outCallId && findTlv(rsp, 0x10, &v, &vl) && vl >= 1) *outCallId = v[0];
    return true;
}

bool voiceAnswer(uint8_t callId) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<uint8_t> tlv = {0x01, 0x01, 0x00, callId};
    std::vector<uint8_t> rsp;
    return transact(kSvcVoice, 0x0022, tlv, &rsp) && checkResult(rsp);
}

bool voiceHangup(uint8_t callId) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<uint8_t> tlv = {0x01, 0x01, 0x00, callId};
    std::vector<uint8_t> rsp;
    return transact(kSvcVoice, 0x0021, tlv, &rsp) && checkResult(rsp);
}

std::vector<VoiceCall> voiceList() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<VoiceCall> out;
    std::vector<uint8_t> rsp;
    if (!transact(kSvcVoice, 0x002f, {}, &rsp) || !checkResult(rsp)) return out;
    const uint8_t* v = nullptr;
    uint16_t vl = 0;
    if (!findTlv(rsp, 0x10, &v, &vl) || vl < 1) return out;
    uint8_t n = v[0];
    size_t off = 1;
    for (uint8_t i = 0; i < n && off + 7 <= vl; i++) {
        VoiceCall c;
        c.id = v[off];
        c.state = v[off + 1];
        c.type = v[off + 2];
        c.dir = v[off + 4];
        out.push_back(c);
        off += 7;
    }
    // Optional TLV 0x11: remote party numbers
    if (findTlv(rsp, 0x11, &v, &vl) && vl >= 1) {
        uint8_t rn = v[0];
        size_t roff = 1;
        for (uint8_t i = 0; i < rn && roff + 4 <= vl; i++) {
            uint8_t cid = v[roff];
            uint8_t nlen = v[roff + 3];
            roff += 4;
            if (roff + nlen > vl) break;
            for (auto& c : out) {
                if (c.id == cid) {
                    c.number.assign(reinterpret_cast<const char*>(v + roff), nlen);
                    break;
                }
            }
            roff += nlen;
        }
    }
    return out;
}

bool wmsSendPdu(const std::string& smscPduHex, const std::string& tpduHex,
                uint16_t* outMessageRef) {
    std::vector<uint8_t> pdu;
    if (smscPduHex.empty()) {
        pdu.push_back(0x00);
    } else if (!hexDecode(smscPduHex, &pdu)) {
        return false;
    }
    if (!hexDecode(tpduHex, &pdu) || pdu.size() > 255) return false;

    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<uint8_t> tlv;
    uint16_t vlen = static_cast<uint16_t>(3 + pdu.size());
    tlv.push_back(0x01);
    tlv.push_back(static_cast<uint8_t>(vlen & 0xff));
    tlv.push_back(static_cast<uint8_t>(vlen >> 8));
    tlv.push_back(0x06);  // MESSAGE_FORMAT_GSM_WCDMA
    uint16_t plen = static_cast<uint16_t>(pdu.size());
    tlv.push_back(static_cast<uint8_t>(plen & 0xff));
    tlv.push_back(static_cast<uint8_t>(plen >> 8));
    tlv.insert(tlv.end(), pdu.begin(), pdu.end());

    std::vector<uint8_t> rsp;
    if (!transact(kSvcWms, 0x0020, tlv, &rsp) || !checkResult(rsp)) return false;
    const uint8_t* v = nullptr;
    uint16_t vl = 0;
    if (outMessageRef && findTlv(rsp, 0x01, &v, &vl) && vl >= 2) {
        *outMessageRef = static_cast<uint16_t>(v[0] | (v[1] << 8));
    }
    return true;
}

}  // namespace s22flip::qmi
