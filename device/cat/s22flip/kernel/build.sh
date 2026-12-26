#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail

workspace=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../../.." && pwd)
source_dir="$workspace/kernel/cat/s22flip"
output_dir="$workspace/out/s22flip-kernel"
fragment="$workspace/device/cat/s22flip/kernel/s22flip.config"
board_dtb=qcom/qm215-cat-s22flip.dtb
board_dtbo=qcom/qm215-cat-s22flip-v30.dtbo
jobs=${KERNEL_JOBS:-8}

if [[ -n ${KERNEL_LLVM:-} ]]; then
    llvm_bin=$(realpath -- "$KERNEL_LLVM")
else
    clang_version=$(awk '/^[[:space:]]*ClangDefaultVersion[[:space:]]*=/ { gsub(/"/, "", $3); print $3; exit }' \
        "$workspace/build/soong/cc/config/global.go")
    llvm_bin="$workspace/prebuilts/clang/host/linux-x86/$clang_version/bin"
fi

if [[ ! -x "$llvm_bin/clang" || ! -x "$llvm_bin/ld.lld" ]]; then
    printf 'Incomplete LLVM toolchain in %s\n' "$llvm_bin" >&2
    exit 1
fi

mkdir -p "$output_dir/boot-dtb"
export KBUILD_BUILD_USER=${KBUILD_BUILD_USER:-lineage}
export KBUILD_BUILD_HOST=${KBUILD_BUILD_HOST:-builder}
export KBUILD_BUILD_VERSION=${KBUILD_BUILD_VERSION:-1}
export KBUILD_BUILD_TIMESTAMP=${KBUILD_BUILD_TIMESTAMP:-$(git -C "$source_dir" show -s --format=%cI HEAD)}
kernel_make=(make -C "$source_dir" O="$output_dir" ARCH=arm64 LLVM="$llvm_bin/" LOCALVERSION=)
"${kernel_make[@]}" defconfig
awk '/^config ARCH_/ && $2 != "ARCH_QCOM" { print $2 }' "$source_dir/arch/arm64/Kconfig.platforms" |
    while read -r platform; do
        "$source_dir/scripts/config" --file "$output_dir/.config" --disable "$platform"
    done
"$source_dir/scripts/kconfig/merge_config.sh" -m -O "$output_dir" "$output_dir/.config" "$fragment"
"${kernel_make[@]}" olddefconfig
"${kernel_make[@]}" -j"$jobs" Image.gz "$board_dtb" "$board_dtbo"

dtb_dir="$output_dir/arch/arm64/boot/dts"
fdtoverlay -i "$dtb_dir/$board_dtb" -o "$output_dir/s22flip-v30-merged.dtb" "$dtb_dir/$board_dtbo"
python3 "$workspace/system/libufdt/utils/src/mkdtboimg.py" create \
    "$output_dir/dtbo.img" --page_size=2048 "$dtb_dir/$board_dtbo"

install -m 0644 "$dtb_dir/$board_dtb" "$output_dir/boot-dtb/"
cat "$output_dir/arch/arm64/boot/Image.gz" "$dtb_dir/$board_dtb" > "$output_dir/Image.gz-dtb.tmp"
mv -f -- "$output_dir/Image.gz-dtb.tmp" "$output_dir/Image.gz-dtb"
