#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build the single-segment cs6c tftp-factory.bin for the Speedefy K7 (RTL8197F).

Design: Claude (lead), 2026-12-17, revision 2 (12:58 EST). Same layout as the Tenda AC10's
scripts/ac10-tftp-image.py (same bootloader family), with extra checks.

Revision 1 padded the payload to flash 0x600000 and ended it with the 0xDEADC0DE marker. The
build agent found the flaw: the header's length then covers the first bytes of rootfs_data,
which JFFS2 rewrites on the first boot, so the payload checksum the bootloader verifies at
power-on would stop being 0 and the router would boot only once. Revision 2 ends the segment
at the end of the rootfs, inside the rootfs partition, which OpenWrt never writes - so the
checksum stays valid until the next deliberate upgrade.

Flash picture after the bootloader burns this file at 0x30000:
    0x030000  cs6c header (sig 'cs6c', start 0x80A00000, burn 0x30000, len = payload length)
    0x030010  kernel payload (lzma-loader + LZMA kernel + DTB), 0xFF padding
    0x26FFFE  2-byte checksum fix word (sum16 of the payload == 0)
    0x270000  SquashFS rootfs (+ its own 2-byte bootloader checksum trailer) - the segment ends here

Never touched: 0x000000-0x030000 (bootloader, factory data) and 0x600000-0x800000
(rootfs_data, stock settings). rootfs_data still holds stock-firmware leftovers after the
install; `firstboot -y && reboot` on the first login formats it (docs/LAN_INSTALL_RUNBOOK.md).

usage: k7-tftp-image.py <full.bin> <out>
"""
import struct
import sys

FLASH_BASE = 0x030000           # burn address = start of the "kernel" partition
KERNEL_PART = 0x240000          # flash 0x030000..0x270000
ROOTFS_PART = 0x390000          # flash 0x270000..0x600000
DATA_START = FLASH_BASE + KERNEL_PART + ROOTFS_PART   # 0x600000, rootfs_data: never in the segment
SIGNATURE = b"cs6c"
LOAD_ADDR = 0x80A00000
BURN_ADDR = FLASH_BASE
LZMA_TEXT_START = 0x81000000     # lzma-loader relocates itself here; the payload must end below


def sum16(data: bytes) -> int:
    return sum(struct.unpack(f">{len(data) // 2}H", data)) & 0xFFFF


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit("usage: k7-tftp-image.py <full.bin> <out>")
    full = open(sys.argv[1], "rb").read()
    sig, load, burn, klen = struct.unpack(">4sIII", full[:16])
    if sig != SIGNATURE or load != LOAD_ADDR or burn != BURN_ADDR:
        sys.exit(f"bad full.bin header: sig={sig!r} load={load:#x} burn={burn:#x}")
    if 16 + klen > KERNEL_PART - 2:
        sys.exit(f"kernel payload too large for the checksum slot: {16 + klen:#x}")

    root = full[KERNEL_PART:]
    if root[:4] not in (b"hsqs", b"sqsh"):
        sys.exit(f"bad rootfs magic at 0x240000: {root[:4]!r}")
    if len(root) % 2:
        root += b"\x00"
    if len(root) > ROOTFS_PART:
        sys.exit(f"rootfs {len(root)} exceeds {ROOTFS_PART}")

    k_payload = full[16:16 + klen]
    pad_k = (KERNEL_PART - 16 - 2) - len(k_payload)
    payload = bytearray(k_payload + b"\xff" * pad_k + b"\x00\x00" + root)
    assert len(payload) % 2 == 0
    assert 16 + len(payload) - len(root) == KERNEL_PART

    fix = (-sum16(bytes(payload))) & 0xFFFF
    struct.pack_into(">H", payload, KERNEL_PART - 16 - 2, fix)
    assert sum16(bytes(payload)) == 0, "final cs6c sum16 != 0"

    out = struct.pack(">4sIII", SIGNATURE, LOAD_ADDR, BURN_ADDR, len(payload)) + bytes(payload)

    # invariants, checked on the finished file
    flash_end = BURN_ADDR + len(out)
    ram_end = LOAD_ADDR + len(payload)
    assert out[KERNEL_PART:KERNEL_PART + 4] in (b"hsqs", b"sqsh"), "rootfs not at flash 0x270000"
    assert flash_end <= DATA_START, f"segment reaches rootfs_data: ends at {flash_end:#x}"
    assert ram_end < LZMA_TEXT_START, f"RAM overlap: {ram_end:#x}"
    assert 16 + struct.unpack(">I", out[12:16])[0] == len(out), "header length != file length"
    assert out[-len(root):] == root, "file does not end with the rootfs"

    open(sys.argv[2], "wb").write(out)
    print(
        f"k7-tftp: cs6c single segment, {len(out)} bytes, flash 0x{BURN_ADDR:06x}..0x{flash_end:06x} "
        f"(rootfs_data from 0x{DATA_START:06x} untouched), kernel {klen}, rootfs {len(root)} @0x270000, "
        f"ram_end {ram_end:#x}, fix {fix:#06x}"
    )


if __name__ == "__main__":
    main()
