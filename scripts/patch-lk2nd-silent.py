#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Patch lk2nd-v2-20.0.img to skip drawing lk2nd boot text/logo on normal boot.

Replaces the entry instruction of display_default_image_on_screen()
(file offset 0x2a2bc in lk2nd-v2-20.0.img, VA 0x8f62a2bc) with ARM `bx lr`
(1e ff 2f e1) while keeping display_fastboot_menu() intact, then updates the
Android boot image v2 header SHA-1 id field.
"""

import hashlib
import struct
import sys

ORIG_OFFSET = 0x2A2BC
ORIG_BYTES = bytes.fromhex("cc309fe5")
PATCH_BYTES = bytes.fromhex("1eff2fe1")  # bx lr
BOOT_MAGIC = b"ANDROID!"


def main() -> int:
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} INPUT_LK2ND.img OUTPUT_SILENT.img", file=sys.stderr)
        return 2

    src, dst = sys.argv[1], sys.argv[2]
    data = bytearray(open(src, "rb").read())

    if data[:8] != BOOT_MAGIC:
        print("Error: input is not an Android boot image", file=sys.stderr)
        return 1

    header_ver = struct.unpack_from("<I", data, 40)[0]
    page_size = struct.unpack_from("<I", data, 36)[0]
    kernel_size = struct.unpack_from("<I", data, 8)[0]
    if header_ver != 2:
        print(f"Error: expected boot header v2, got v{header_ver}", file=sys.stderr)
        return 1

    cur = bytes(data[ORIG_OFFSET : ORIG_OFFSET + 4])
    if cur == PATCH_BYTES:
        print("Input is already patched; writing copy unchanged.")
    elif cur != ORIG_BYTES:
        print(
            f"Error: unexpected bytes at {ORIG_OFFSET:#x}: {cur.hex()} "
            f"(expected {ORIG_BYTES.hex()})",
            file=sys.stderr,
        )
        return 1
    else:
        data[ORIG_OFFSET : ORIG_OFFSET + 4] = PATCH_BYTES

    # Recompute Android boot image v2 SHA-1 id over kernel payload + size.
    ramdisk_size = struct.unpack_from("<I", data, 16)[0]
    second_size = struct.unpack_from("<I", data, 24)[0]
    recovery_dtbo_size = struct.unpack_from("<I", data, 1632)[0]
    dtb_size = struct.unpack_from("<I", data, 1648)[0]

    def align(n: int) -> int:
        return (n + page_size - 1) // page_size * page_size

    off = page_size
    sha = hashlib.sha1()
    for sz in (kernel_size, ramdisk_size, second_size, recovery_dtbo_size, dtb_size):
        sha.update(data[off : off + sz])
        sha.update(struct.pack("<I", sz))
        off += align(sz)

    digest = sha.digest() + b"\x00" * 12
    data[576:608] = digest

    with open(dst, "wb") as f:
        f.write(data)

    print(f"Wrote {dst} ({len(data)} bytes)")
    print(f"SHA-256: {hashlib.sha256(data).hexdigest()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
