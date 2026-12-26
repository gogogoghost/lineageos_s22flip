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
for img in boot.img recovery.img vbmeta.img vbmeta_system.img super.img; do
    cp -f "$prod_out/$img" "$out_dir/$img"
done

# 3. Optionally build combined boot image (512 KiB padded lk2nd + sub-boot).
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
