#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail

usage() {
    cat >&2 <<EOF
Usage: $0 ANDROID_ROOT OUT_DIR [user|userdebug] [LK2ND_IMG]

Builds Linux 7.3.11 + loadable modules, stages them into prebuilt-modules/,
builds LineageOS 24.0 images (boot, recovery, super, vbmeta), and optionally
assembles boot-combined.img by prepending a 512 KiB-padded lk2nd image.
EOF
    exit 2
}

if [[ $# -lt 2 || $# -gt 4 ]]; then
    usage
fi

android=$(realpath -e -- "$1")
out_dir=$(mkdir -p -- "$2" && realpath -- "$2")
variant=${3:-user}
lk2nd_img=${4:-}
jobs=${LINEAGE_BUILD_JOBS:-$(nproc)}

if [[ "$variant" != "user" && "$variant" != "userdebug" ]]; then
    usage
fi

# 1. Build kernel, DTB/DTBO, and loadable modules together so vermagic matches.
"$android/device/cat/s22flip/kernel/build.sh"
kout="$android/out/s22flip-kernel"
mod_stage="$kout/modules-stage"
rm -rf "$mod_stage"
clang_version=$(awk '/^[[:space:]]*ClangDefaultVersion[[:space:]]*=/ { gsub(/"/, "", $3); print $3; exit }' \
    "$android/build/soong/cc/config/global.go")
llvm_bin="$android/prebuilts/clang/host/linux-x86/$clang_version/bin"
make -C "$android/kernel/cat/s22flip" O="$kout" ARCH=arm64 LLVM="$llvm_bin/" LOCALVERSION= \
    -j"$jobs" modules modules_install INSTALL_MOD_PATH="$mod_stage"

rm -f "$android/device/cat/s22flip/prebuilt-modules/"*.ko
find "$mod_stage/lib/modules" -name '*.ko' -exec cp -f {} "$android/device/cat/s22flip/prebuilt-modules/" \;

# 2. Build Android images.
pushd "$android" >/dev/null
# shellcheck disable=SC1091
source build/envsetup.sh
lunch "lineage_s22flip-trunk_staging-${variant}"
m -j"$jobs" bootimage recoveryimage vbmetaimage vbmeta_systemimage superimage
popd >/dev/null

prod_out="$android/out/target/product/s22flip"
for img in recovery.img vbmeta.img vbmeta_system.img super.img; do
    cp -f "$prod_out/$img" "$out_dir/$img"
done

# 3. Repack boot.img as Android Boot Header v0 (~13 MiB, Image.gz-dtb,
# ramdisk_offset 0x03600000). lk2nd-v2-20.0 rejects the 64 MiB Header v2 image
# emitted by `m bootimage` and drops back to lk2nd fastboot.
host_bin="$android/out/host/linux-x86/bin"
boot_unpack="$out_dir/.boot-v2-unpack"
rm -rf "$boot_unpack"
mkdir -p "$boot_unpack"
"$host_bin/unpack_bootimg" --boot_img "$prod_out/boot.img" --out "$boot_unpack" >/dev/null
IFS=$'\t' read -r boot_cmdline os_version os_patch_level < <(python3 - "$prod_out/boot.img" <<'PY'
import struct, sys
with open(sys.argv[1], "rb") as f:
    hdr = f.read(1660)
osver = struct.unpack("<I", hdr[44:48])[0]
a = (osver >> 25) & 0x7f
b = (osver >> 18) & 0x7f
c = (osver >> 11) & 0x7f
y = 2000 + ((osver >> 4) & 0x7f)
m = osver & 0xf
cmd = hdr[64:576].split(b"\x00", 1)[0].decode()
extra = hdr[608:1632].split(b"\x00", 1)[0].decode()
full_cmd = (cmd + " " + extra).strip()
print(f"{full_cmd}\t{a}.{b}.{c}\t{y:04d}-{m:02d}")
PY
)
"$host_bin/mkbootimg" \
    --header_version 0 \
    --kernel "$kout/Image.gz-dtb" \
    --ramdisk "$boot_unpack/ramdisk" \
    --cmdline "$boot_cmdline" \
    --base 0x80000000 \
    --kernel_offset 0x00200000 \
    --ramdisk_offset 0x03600000 \
    --tags_offset 0x00000100 \
    --pagesize 2048 \
    --os_version "$os_version" \
    --os_patch_level "$os_patch_level" \
    --output "$out_dir/boot.img"
rm -rf "$boot_unpack"

# 4. Optionally build combined boot image (512 KiB padded lk2nd + sub-boot).
if [[ -n "$lk2nd_img" ]]; then
    lk2nd_abs=$(realpath -e -- "$lk2nd_img")
    lk_size=$(stat -c%s "$lk2nd_abs")
    if (( lk_size > 524288 )); then
        printf 'Error: lk2nd image (%d B) exceeds 512 KiB slot\n' "$lk_size" >&2
        exit 1
    fi
    {
        cat "$lk2nd_abs"
        head -c $((524288 - lk_size)) /dev/zero
        cat "$out_dir/boot.img"
    } > "$out_dir/boot-combined.img"
fi

(cd "$out_dir" && sha256sum ./*.img > SHA256SUMS)
printf 'Artifacts written to %s\n' "$out_dir"
