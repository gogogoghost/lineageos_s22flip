// SPDX-License-Identifier: Apache-2.0
// Full QMI-over-QRTR CLI & library helper for Cat S22 Flip (QM215 / msm8917).
// Commands:
//   status                  - DMS + UIM + NAS summary
//   dms-info                - Operating mode, IMEI, MEID
//   dms-online / dms-lpm    - Set radio online (0) / low-power (1)
//   uim-status              - SIM card state, slots, app state (+ raw hex)
//   nas-status              - Registration, RAT, MCC/MNC, operator, RSSI dBm
//   dpm-open                - Open BAM-DMUX data port (creates wwan0)
//   wds-start [apn]         - Start packet data session and print IPv4/GW/DNS
//   wds-stop <handle>       - Stop packet data session
//   voice-dial <number>     - Originates CS/voice call via QMI Voice 0x0020
//   voice-answer <cid>      - Answer incoming call via QMI Voice 0x0022
//   voice-hangup <cid>      - End call via QMI Voice 0x0021
//   voice-list              - List active calls via QMI Voice 0x0024
//   wms-send <num> <text>   - Send GSM 7-bit SMS via QMI WMS 0x0020
//   wms-list                - List SMS messages in NV/UIM storage

#include <arpa/inet.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#ifndef AF_QIPCRTR
#define AF_QIPCRTR 42
#endif

struct sockaddr_qrtr {
    sa_family_t sq_family;
    uint32_t sq_node;
    uint32_t sq_port;
};

#define QMI_SVC_WDS   1
#define QMI_SVC_DMS   2
#define QMI_SVC_NAS   3
#define QMI_SVC_WMS   5
#define QMI_SVC_VOICE 9
#define QMI_SVC_UIM   11
#define QMI_SVC_DPM   47

#define QRTR_PORT_CTRL 0xfffffffeu

struct qrtr_ctrl_pkt_min {
    uint32_t cmd;
    uint32_t service;
    uint32_t instance;
    uint32_t node;
    uint32_t port;
} __attribute__((packed));

static int qrtr_sock(void) {
    int fd = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct timeval tv = { .tv_sec = 4, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

static int qrtr_lookup_svc(uint32_t want_svc, uint32_t *out_node, uint32_t *out_port) {
    int fd = qrtr_sock();
    if (fd < 0) return -1;
    struct sockaddr_qrtr sq;
    memset(&sq, 0, sizeof(sq));
    sq.sq_family = AF_QIPCRTR;
    socklen_t sl = sizeof(sq);
    if (getsockname(fd, (struct sockaddr *)&sq, &sl) < 0) { close(fd); return -1; }
    sq.sq_port = QRTR_PORT_CTRL;

    struct qrtr_ctrl_pkt_min req = { .cmd = 10, .service = want_svc };
    if (sendto(fd, &req, sizeof(req), 0, (struct sockaddr *)&sq, sizeof(sq)) < 0) {
        close(fd);
        return -1;
    }

    int found = -1;
    for (int i = 0; i < 64; i++) {
        struct qrtr_ctrl_pkt_min rsp;
        ssize_t n = recv(fd, &rsp, sizeof(rsp), 0);
        if (n < (ssize_t)sizeof(rsp)) break;
        if (rsp.cmd == 4 && rsp.service == 0 && rsp.node == 0 && rsp.port == 0)
            break;
        if (rsp.cmd == 4 && rsp.service == want_svc) {
            *out_node = rsp.node;
            *out_port = rsp.port;
            found = 0;
        }
    }
    close(fd);
    return found;
}

static int qmi_transact_fd(int fd, uint32_t node, uint32_t port, uint16_t msg_id,
                           const uint8_t *tlvs, size_t tlv_len,
                           uint8_t *rsp_tlvs, size_t rsp_max, size_t *out_len) {
    uint8_t pkt[2048];
    if (7 + tlv_len > sizeof(pkt)) return -1;
    static uint16_t txn = 1;
    pkt[0] = 0x00;
    pkt[1] = (uint8_t)(txn & 0xff);
    pkt[2] = (uint8_t)(txn >> 8);
    txn++;
    pkt[3] = (uint8_t)(msg_id & 0xff);
    pkt[4] = (uint8_t)(msg_id >> 8);
    pkt[5] = (uint8_t)(tlv_len & 0xff);
    pkt[6] = (uint8_t)(tlv_len >> 8);
    if (tlv_len && tlvs) memcpy(pkt + 7, tlvs, tlv_len);

    struct sockaddr_qrtr dst;
    memset(&dst, 0, sizeof(dst));
    dst.sq_family = AF_QIPCRTR;
    dst.sq_node = node;
    dst.sq_port = port;
    if (sendto(fd, pkt, 7 + tlv_len, 0, (struct sockaddr *)&dst, sizeof(dst)) < 0)
        return -1;

    uint8_t buf[4096];
    for (int tries = 0; tries < 10; tries++) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 7) return -1;
        uint16_t r_msg = (uint16_t)(buf[3] | (buf[4] << 8));
        uint16_t r_len = (uint16_t)(buf[5] | (buf[6] << 8));
        if (buf[0] == 0x02 && r_msg == msg_id && (size_t)(7 + r_len) <= (size_t)n) {
            size_t cpy = r_len < rsp_max ? r_len : rsp_max;
            memcpy(rsp_tlvs, buf + 7, cpy);
            *out_len = cpy;
            return 0;
        }
    }
    return -1;
}

static int qmi_transact(uint32_t svc, uint16_t msg_id, const uint8_t *tlvs, size_t tlv_len,
                        uint8_t *rsp_tlvs, size_t rsp_max, size_t *out_len) {
    uint32_t node = 0, port = 0;
    if (qrtr_lookup_svc(svc, &node, &port) < 0) {
        fprintf(stderr, "svc %u not found on QRTR\n", svc);
        return -1;
    }
    int fd = qrtr_sock();
    if (fd < 0) return -1;
    int r = qmi_transact_fd(fd, node, port, msg_id, tlvs, tlv_len, rsp_tlvs, rsp_max, out_len);
    close(fd);
    return r;
}

static int find_tlv(const uint8_t *buf, size_t len, uint8_t type, const uint8_t **val, uint16_t *vlen) {
    size_t off = 0;
    while (off + 3 <= len) {
        uint8_t t = buf[off];
        uint16_t l = (uint16_t)(buf[off + 1] | (buf[off + 2] << 8));
        if (off + 3 + l > len) break;
        if (t == type) {
            *val = buf + off + 3;
            *vlen = l;
            return 0;
        }
        off += 3 + l;
    }
    return -1;
}

static int check_result(const uint8_t *buf, size_t len, const char *label) {
    const uint8_t *v; uint16_t vl;
    if (find_tlv(buf, len, 0x02, &v, &vl) == 0 && vl >= 4) {
        uint16_t res = (uint16_t)(v[0] | (v[1] << 8));
        uint16_t err = (uint16_t)(v[2] | (v[3] << 8));
        if (res != 0) {
            fprintf(stderr, "%s: QMI error result=%u err=%u\n", label, res, err);
            return (int)err;
        }
    }
    return 0;
}

static void cmd_dms_info(void) {
    uint8_t rsp[512]; size_t rlen = 0;
    const uint8_t *v; uint16_t vl;
    if (qmi_transact(QMI_SVC_DMS, 0x002d, NULL, 0, rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "DMS get-op-mode") == 0 &&
        find_tlv(rsp, rlen, 0x01, &v, &vl) == 0 && vl >= 1) {
        static const char *modes[] = {"online","low-power","factory-test","offline","resetting","shutting-down","persistent-low-power","mode-only-low-power"};
        printf("dms_mode=%s(%u)\n", v[0] < 8 ? modes[v[0]] : "unknown", v[0]);
    }
    if (qmi_transact(QMI_SVC_DMS, 0x0025, NULL, 0, rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "DMS get-ids") == 0) {
        if (find_tlv(rsp, rlen, 0x11, &v, &vl) == 0 && vl > 0)
            printf("imei=%.*s\n", (int)vl, (const char *)v);
        if (find_tlv(rsp, rlen, 0x12, &v, &vl) == 0 && vl > 0)
            printf("meid=%.*s\n", (int)vl, (const char *)v);
    }
}

static int cmd_dms_mode(uint8_t mode) {
    uint8_t tlv[4] = { 0x01, 0x01, 0x00, mode };
    uint8_t rsp[256]; size_t rlen = 0;
    if (qmi_transact(QMI_SVC_DMS, 0x002e, tlv, sizeof(tlv), rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "DMS set-op-mode") == 0) {
        printf("dms_set_mode=%u ok\n", mode);
        return 0;
    }
    return 1;
}

static void cmd_uim_status(void) {
    uint8_t rsp[1024]; size_t rlen = 0;
    const uint8_t *v; uint16_t vl;
    if (qmi_transact(QMI_SVC_UIM, 0x002f, NULL, 0, rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "UIM get-card-status") == 0 &&
        find_tlv(rsp, rlen, 0x10, &v, &vl) == 0 && vl >= 9) {
        /*
         * QMI UIM Get Card Status TLV 0x10:
         *   [0..1] index_gw_pri, [2..3] index_1x_pri,
         *   [4..5] index_gw_sec, [6..7] index_1x_sec,
         *   [8]    num_cards
         *   [9]    card_state (0=absent, 1=present, 2=error)
         *   [10]   upin_state
         *   [11]   upin_retries
         *   [12]   upuk_retries
         *   [13]   num_apps
         */
        uint8_t ncards = v[8];
        printf("sim_slots=%u\n", ncards);
        if (ncards >= 1 && vl >= 14) {
            uint8_t cstate = v[9];
            printf("sim_state=%s(%u)\n",
                   cstate == 0 ? "absent" : (cstate == 1 ? "present" : "error"), cstate);
            printf("sim_upin=%u sim_apps=%u\n", v[10], v[13]);
        }
        printf("uim_raw=");
        for (uint16_t i = 0; i < vl && i < 24; i++) printf("%02x", v[i]);
        printf("\n");
    }
}

static void cmd_nas_status(void) {
    uint8_t rsp[512]; size_t rlen = 0;
    const uint8_t *v; uint16_t vl;
    if (qmi_transact(QMI_SVC_NAS, 0x0024, NULL, 0, rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "NAS serving-sys") == 0) {
        if (find_tlv(rsp, rlen, 0x01, &v, &vl) == 0 && vl >= 6) {
            static const char *regs[] = {"not-registered","registered","not-reg-searching","registration-denied","unknown"};
            uint8_t rs = v[0];
            uint8_t nrat = v[5];
            printf("nas_reg=%s(%u) nrat=%u", rs < 5 ? regs[rs] : "?", rs, nrat);
            if (nrat > 0 && vl >= 7) {
                uint8_t r = v[6];
                const char *rn = r == 4 ? "GSM" : r == 5 ? "UMTS" : r == 8 ? "LTE" : "other";
                printf(" rat=%s(%u)", rn, r);
            }
            printf("\n");
        }
        if (find_tlv(rsp, rlen, 0x12, &v, &vl) == 0 && vl >= 5) {
            uint16_t mcc = (uint16_t)(v[0] | (v[1] << 8));
            uint16_t mnc = (uint16_t)(v[2] | (v[3] << 8));
            uint8_t dlen = v[4];
            printf("plmn=%u-%u desc=%.*s\n", mcc, mnc, (int)(dlen < vl - 5 ? dlen : vl - 5), (const char *)(v + 5));
        }
    }
    if (qmi_transact(QMI_SVC_NAS, 0x0020, NULL, 0, rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "NAS signal-strength") == 0 &&
        find_tlv(rsp, rlen, 0x01, &v, &vl) == 0 && vl >= 2) {
        printf("rssi_dbm=%d\n", (int8_t)v[0]);
    }
}

static int cmd_dpm_open(void) {
    uint8_t tlv[20];
    tlv[0] = 0x11; tlv[1] = 17; tlv[2] = 0; tlv[3] = 1;
    uint32_t ep_type = 3, iface_id = 1, rx_id = 1, tx_id = 1;
    memcpy(tlv + 4, &ep_type, 4);
    memcpy(tlv + 8, &iface_id, 4);
    memcpy(tlv + 12, &rx_id, 4);
    memcpy(tlv + 16, &tx_id, 4);
    uint8_t rsp[256]; size_t rlen = 0;
    if (qmi_transact(QMI_SVC_DPM, 0x0020, tlv, sizeof(tlv), rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "DPM open-port") == 0) {
        printf("dpm_open_port=ok\n");
        return 0;
    }
    return 1;
}

static void print_ipv4_tlv(const char *name, const uint8_t *buf, size_t len, uint8_t tlv_id) {
    const uint8_t *v; uint16_t vl;
    if (find_tlv(buf, len, tlv_id, &v, &vl) == 0 && vl >= 4) {
        printf("%s=%u.%u.%u.%u\n", name, v[3], v[2], v[1], v[0]);
    }
}

static int cmd_wds_start(const char *apn) {
    uint32_t node = 0, port = 0;
    if (qrtr_lookup_svc(QMI_SVC_WDS, &node, &port) < 0) return 1;
    int fd = qrtr_sock();
    if (fd < 0) return 1;

    uint8_t tlv[128]; size_t tl = 0;
    if (apn && apn[0]) {
        size_t al = strlen(apn);
        if (al > 100) al = 100;
        tlv[tl++] = 0x14; /* apn */
        tlv[tl++] = (uint8_t)(al & 0xff);
        tlv[tl++] = (uint8_t)(al >> 8);
        memcpy(tlv + tl, apn, al);
        tl += al;
    }
    /* ip_family_preference = IPv4 (4) */
    tlv[tl++] = 0x19; tlv[tl++] = 1; tlv[tl++] = 0; tlv[tl++] = 4;

    uint8_t rsp[512]; size_t rlen = 0;
    if (qmi_transact_fd(fd, node, port, 0x0020, tlv, tl, rsp, sizeof(rsp), &rlen) != 0 ||
        check_result(rsp, rlen, "WDS start-network") != 0) {
        close(fd);
        return 1;
    }
    const uint8_t *v; uint16_t vl;
    if (find_tlv(rsp, rlen, 0x01, &v, &vl) == 0 && vl >= 4) {
        uint32_t handle;
        memcpy(&handle, v, 4);
        printf("wds_handle=%u\n", handle);
    }
    /* Get current settings (0x002d), mask=0x1ff8 */
    uint8_t stlv[7] = { 0x10, 4, 0, 0xf8, 0x1f, 0x00, 0x00 };
    if (qmi_transact_fd(fd, node, port, 0x002d, stlv, sizeof(stlv), rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "WDS get-settings") == 0) {
        print_ipv4_tlv("ip", rsp, rlen, 0x1e);
        print_ipv4_tlv("gw", rsp, rlen, 0x20);
        print_ipv4_tlv("mask", rsp, rlen, 0x21);
        print_ipv4_tlv("dns1", rsp, rlen, 0x15);
        print_ipv4_tlv("dns2", rsp, rlen, 0x16);
    }
    close(fd);
    return 0;
}

static int cmd_wds_stop(uint32_t handle) {
    uint8_t tlv[7] = { 0x01, 4, 0 };
    memcpy(tlv + 3, &handle, 4);
    uint8_t rsp[256]; size_t rlen = 0;
    if (qmi_transact(QMI_SVC_WDS, 0x0021, tlv, sizeof(tlv), rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "WDS stop-network") == 0) {
        printf("wds_stop=ok\n");
        return 0;
    }
    return 1;
}

static int cmd_voice_dial(const char *num) {
    size_t nl = strlen(num);
    if (nl == 0 || nl > 64) return 1;
    uint8_t tlv[80]; size_t tl = 0;
    tlv[tl++] = 0x01; tlv[tl++] = (uint8_t)nl; tlv[tl++] = 0;
    memcpy(tlv + tl, num, nl); tl += nl;
    tlv[tl++] = 0x10; tlv[tl++] = 1; tlv[tl++] = 0; tlv[tl++] = 0x00; /* CALL_TYPE_VOICE */
    uint8_t rsp[256]; size_t rlen = 0;
    if (qmi_transact(QMI_SVC_VOICE, 0x0020, tlv, tl, rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "VOICE dial") == 0) {
        const uint8_t *v; uint16_t vl;
        if (find_tlv(rsp, rlen, 0x10, &v, &vl) == 0 && vl >= 1)
            printf("call_id=%u\n", v[0]);
        return 0;
    }
    return 1;
}

static int cmd_voice_simple(uint16_t msg_id, uint8_t cid, const char *lbl) {
    uint8_t tlv[4] = { 0x01, 1, 0, cid };
    uint8_t rsp[256]; size_t rlen = 0;
    if (qmi_transact(QMI_SVC_VOICE, msg_id, tlv, sizeof(tlv), rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, lbl) == 0) {
        printf("%s=ok\n", lbl);
        return 0;
    }
    return 1;
}

static void cmd_voice_list(void) {
    uint8_t rsp[512]; size_t rlen = 0;
    const uint8_t *v; uint16_t vl;
    if (qmi_transact(QMI_SVC_VOICE, 0x002f, NULL, 0, rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "VOICE list") == 0 &&
        find_tlv(rsp, rlen, 0x10, &v, &vl) == 0 && vl >= 1) {
        uint8_t n = v[0];
        printf("call_count=%u\n", n);
        size_t off = 1;
        for (uint8_t i = 0; i < n && off + 7 <= vl; i++) {
            printf("call[%u] id=%u state=%u type=%u dir=%u\n",
                   i, v[off], v[off+1], v[off+2], v[off+4]);
            off += 7;
        }
    }
}

static int cmd_wms_list(void) {
    uint8_t tlv[4] = { 0x01, 1, 0, 0x01 }; /* storage_type = NV (1) */
    uint8_t rsp[1024]; size_t rlen = 0;
    const uint8_t *v; uint16_t vl;
    if (qmi_transact(QMI_SVC_WMS, 0x0031, tlv, sizeof(tlv), rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "WMS list") == 0 &&
        find_tlv(rsp, rlen, 0x01, &v, &vl) == 0 && vl >= 4) {
        uint32_t cnt;
        memcpy(&cnt, v, 4);
        printf("sms_count=%u\n", cnt);
        return 0;
    }
    return 1;
}

/* Minimal GSM 7-bit SMS-SUBMIT PDU sender (international '+' or national digits) */
static int cmd_wms_send(const char *num, const char *text) {
    uint8_t pdu[256]; size_t pl = 0;
    pdu[pl++] = 0x00; /* SMSC len = 0 (use default) */
    pdu[pl++] = 0x11; /* SMS-SUBMIT, TP-VPF relative */
    pdu[pl++] = 0x00; /* TP-MR */
    const char *p = num;
    uint8_t toa = 0x81;
    if (*p == '+') { toa = 0x91; p++; }
    size_t digits = strlen(p);
    if (digits == 0 || digits > 20) return 1;
    pdu[pl++] = (uint8_t)digits;
    pdu[pl++] = toa;
    for (size_t i = 0; i < digits; i += 2) {
        uint8_t lo = (uint8_t)(p[i] - '0') & 0x0f;
        uint8_t hi = (i + 1 < digits) ? ((uint8_t)(p[i+1] - '0') & 0x0f) : 0x0f;
        pdu[pl++] = (uint8_t)((hi << 4) | lo);
    }
    pdu[pl++] = 0x00; /* TP-PID */
    pdu[pl++] = 0x00; /* TP-DCS (GSM 7-bit) */
    pdu[pl++] = 0xaa; /* TP-VP (4 days) */
    size_t tlen = strlen(text);
    if (tlen > 160) tlen = 160;
    pdu[pl++] = (uint8_t)tlen;
    /* Pack GSM 7-bit */
    uint32_t acc = 0; int bits = 0;
    for (size_t i = 0; i < tlen; i++) {
        acc |= ((uint32_t)(text[i] & 0x7f)) << bits;
        bits += 7;
        while (bits >= 8) {
            pdu[pl++] = (uint8_t)(acc & 0xff);
            acc >>= 8;
            bits -= 8;
        }
    }
    if (bits > 0) pdu[pl++] = (uint8_t)(acc & 0xff);

    uint8_t tlv[300];
    tlv[0] = 0x01;
    uint16_t vlen = (uint16_t)(3 + pl);
    tlv[1] = (uint8_t)(vlen & 0xff);
    tlv[2] = (uint8_t)(vlen >> 8);
    tlv[3] = 0x06; /* MESSAGE_FORMAT_GSM_WCDMA */
    uint16_t plen = (uint16_t)pl;
    tlv[4] = (uint8_t)(plen & 0xff);
    tlv[5] = (uint8_t)(plen >> 8);
    memcpy(tlv + 6, pdu, pl);

    uint8_t rsp[256]; size_t rlen = 0;
    if (qmi_transact(QMI_SVC_WMS, 0x0020, tlv, 6 + pl, rsp, sizeof(rsp), &rlen) == 0 &&
        check_result(rsp, rlen, "WMS send") == 0) {
        printf("sms_send=ok\n");
        return 0;
    }
    return 1;
}

int main(int argc, char **argv) {
    const char *cmd = argc > 1 ? argv[1] : "status";
    if (strcmp(cmd, "dms-info") == 0) cmd_dms_info();
    else if (strcmp(cmd, "dms-online") == 0) return cmd_dms_mode(0);
    else if (strcmp(cmd, "dms-lpm") == 0) return cmd_dms_mode(1);
    else if (strcmp(cmd, "uim-status") == 0) cmd_uim_status();
    else if (strcmp(cmd, "nas-status") == 0) cmd_nas_status();
    else if (strcmp(cmd, "dpm-open") == 0) return cmd_dpm_open();
    else if (strcmp(cmd, "wds-start") == 0) return cmd_wds_start(argc > 2 ? argv[2] : "");
    else if (strcmp(cmd, "wds-stop") == 0 && argc > 2) return cmd_wds_stop((uint32_t)strtoul(argv[2], NULL, 10));
    else if (strcmp(cmd, "voice-dial") == 0 && argc > 2) return cmd_voice_dial(argv[2]);
    else if (strcmp(cmd, "voice-answer") == 0 && argc > 2) return cmd_voice_simple(0x0022, (uint8_t)atoi(argv[2]), "voice-answer");
    else if (strcmp(cmd, "voice-hangup") == 0 && argc > 2) return cmd_voice_simple(0x0021, (uint8_t)atoi(argv[2]), "voice-hangup");
    else if (strcmp(cmd, "voice-list") == 0) cmd_voice_list();
    else if (strcmp(cmd, "wms-list") == 0) return cmd_wms_list();
    else if (strcmp(cmd, "wms-send") == 0 && argc > 3) return cmd_wms_send(argv[2], argv[3]);
    else if (strcmp(cmd, "status") == 0) {
        cmd_dms_info();
        cmd_uim_status();
        cmd_nas_status();
    } else {
        fprintf(stderr, "Usage: %s [status|dms-info|dms-online|dms-lpm|uim-status|nas-status|dpm-open|wds-start [apn]|wds-stop <h>|voice-dial <n>|voice-answer <id>|voice-hangup <id>|voice-list|wms-list|wms-send <n> <msg>]\n", argv[0]);
        return 1;
    }
    return 0;
}
