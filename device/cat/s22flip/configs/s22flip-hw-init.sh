#!/system/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Runtime firmware loader & kernel module bring-up for Cat S22 Flip (QM215).
# Reads proprietary modem/wcnss/adsp firmware directly from on-device read-only
# partitions so no device-specific blobs are stored in the LineageOS source tree.

MOD_DIR=/vendor/lib/modules
FW_MNT_MODEM=/mnt/modem_fw
FW_MNT_PERSIST=/mnt/vendor/persist_fw
FW_TARGET=/mnt/s22flip_fw

# Mount points and subdirectories are created and mounted by init.s22flip.rc.

for f in "$FW_MNT_MODEM"/image/*; do
    [ -e "$f" ] || continue
    bn=$(basename "$f")
    [ -d "$f" ] && continue
    ln -sf "$f" "$FW_TARGET/$bn"
done
# Copy small persist NV files into /mnt/s22flip_fw so kernel firmware loader
# never needs to traverse mnt_vendor_file (enforced by AOSP neverallow).
for f in WCNSS_qcom_wlan_nv.bin WCNSS_wlan_dictionary.dat; do
    if [ -e "$FW_MNT_PERSIST/$f" ]; then
        cp -f "$FW_MNT_PERSIST/$f" "$FW_TARGET/$f"
        ln -sf "$FW_TARGET/$f" "$FW_TARGET/wlan/prima/$f"
    fi
done
for f in a300_pm4.fw a300_pfp.fw; do
    [ -e "/vendor/firmware/qcom/$f" ] && ln -sf "/vendor/firmware/qcom/$f" "$FW_TARGET/qcom/$f"
done
for f in /data/vendor/firmware/aw881xx_acf.bin /vendor/firmware/aw881xx_acf.bin; do
    if [ -e "$f" ]; then
        ln -sf "$f" "$FW_TARGET/aw881xx_acf.bin"
        break
    fi
done

if [ -w /sys/module/firmware_class/parameters/path ]; then
    echo -n "$FW_TARGET" > /sys/module/firmware_class/parameters/path
fi

load_mod() {
    [ -e "$MOD_DIR/$1" ] && insmod "$MOD_DIR/$1" 2>/dev/null || true
}

# Core remoteproc / RPMSG / QMI transport
load_mod qcom_glink_smem.ko
load_mod qmi_helpers.ko
load_mod qcom_pdr_msg.ko
load_mod pdr_interface.ko
load_mod qcom_pil_info.ko
load_mod qcom_common.ko
load_mod qcom_sysmon.ko
load_mod qcom_q6v5.ko

# Wi-Fi + Bluetooth (WCN3620)
load_mod qcom_wcnss_pil.ko
load_mod wcnss_ctrl.ko
load_mod rfkill.ko
load_mod cfg80211.ko
load_mod libarc4.ko
load_mod mac80211.ko
load_mod wcn36xx.ko
load_mod ecc.ko
load_mod kpp.ko
load_mod ecdh_generic.ko
load_mod bluetooth.ko
load_mod btqca.ko
load_mod btqcomsmd.ko

# Hexagon ADSP + QDSP6 ALSA audio + AW88194A Speaker SmartPA (card 0: cats22flip)
load_mod qcom_q6v5_pas.ko
load_mod apr.ko
load_mod soundcore.ko
load_mod snd.ko
load_mod snd-timer.ko
load_mod snd-pcm.ko
load_mod snd-pcm-dmaengine.ko
load_mod snd-compress.ko
load_mod snd-soc-core.ko
load_mod snd-q6dsp-common.ko
load_mod q6core.ko
load_mod q6afe.ko
load_mod q6afe-clocks.ko
load_mod q6afe-dai.ko
load_mod q6asm.ko
load_mod q6adm.ko
load_mod q6routing.ko
load_mod q6asm-dai.ko
load_mod q6voice-common.ko
load_mod q6mvm.ko
load_mod q6cvs.ko
load_mod q6cvp.ko
load_mod q6voice.ko
load_mod q6voice-dai.ko
load_mod snd-soc-msm8916-analog.ko
load_mod snd-soc-msm8916-digital.ko
load_mod snd-soc-aw88194.ko
load_mod snd-soc-qcom-common.ko
load_mod snd-soc-apq8016-sbc.ko

# Outer 128x128 SPI cover display
load_mod drm_dma_helper.ko
load_mod drm_mipi_dbi.ko
load_mod cat-s22flip-cover.ko

# Cameras (CCI + CAMSS + GC5035 5MP rear + GC02M2 2MP front)
load_mod videobuf2-common.ko
load_mod videobuf2-memops.ko
load_mod videobuf2-dma-sg.ko
load_mod videobuf2-dma-contig.ko
load_mod videobuf2-v4l2.ko
load_mod v4l2-mem2mem.ko
load_mod i2c-qcom-cci.ko
load_mod qcom-camss.ko
load_mod gc5035.ko
load_mod gc02m2.ko

# Venus hardware video codec (H.264/VP8/HEVC decode, H.264 encode)
load_mod venus-core.ko
load_mod venus-dec.ko
load_mod venus-enc.ko

# Modem transport + rmtfs_mem
load_mod qrtr.ko
load_mod qrtr-smd.ko
load_mod rmtfs_mem.ko
load_mod qcom_bam_dmux.ko
load_mod qcom_q6v5_mss.ko

# Retry wusb3801 Type-C bind if early boot probe raced before bus/irq settle.
if [ ! -e /sys/bus/i2c/devices/2-0060/driver ] && [ -w /sys/bus/i2c/drivers/wusb3801/bind ]; then
    echo 2-0060 > /sys/bus/i2c/drivers/wusb3801/bind 2>/dev/null || true
fi

# Hand rmtfs/tqftpserv/coverd lifecycle to Android init (oneshot process groups are killed on exit).
setprop vendor.s22flip.modem_ready 1
sleep 2
if [ -w /sys/class/remoteproc/remoteproc2/state ]; then
    echo start > /sys/class/remoteproc/remoteproc2/state 2>/dev/null || true
    sleep 3
fi

# Bring modem online and open BAM-DMUX data port so wwan0 is created automatically.
if [ -x /vendor/bin/s22flip-qmi ]; then
    /vendor/bin/s22flip-qmi dms-online >/dev/null 2>&1 || true
    if [ -w /sys/bus/platform/devices/4080000.remoteproc:bam-dmux/power/control ]; then
        echo on > /sys/bus/platform/devices/4080000.remoteproc:bam-dmux/power/control 2>/dev/null || true
        sleep 1
    fi
    /vendor/bin/s22flip-qmi dpm-open >/dev/null 2>&1 || true
    if [ -w /sys/bus/platform/devices/4080000.remoteproc:bam-dmux/power/control ]; then
        echo auto > /sys/bus/platform/devices/4080000.remoteproc:bam-dmux/power/control 2>/dev/null || true
    fi
fi

# Ask init to restart audio, camera, and Venus Codec2 HALs once hardware probes settle.
if [ -e /dev/snd/controlC0 ] || [ -e /dev/media0 ] || [ -e /dev/video6 ]; then
    setprop vendor.s22flip.hw_ready 1
    if [ -e /dev/media0 ]; then
        sleep 1
        setprop vendor.s22flip.cameraserver_ready 1
    fi
fi
