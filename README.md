# OpenWrt on the Tenda AC23 v1 / Speedefy K7 (RTL8197F)

Unofficial OpenWrt (snapshot `r35727-82e2e4f492`, Linux `6.18.41`) for the **Speedefy K7 (AC2100)**,
a rebrand of the **Tenda AC23 v1** (board `10041361 V1.1`, FCC ID `2ATNNSFK7`). It installs over
the LAN through the bootloader's recovery mode, without opening the case, and boots from flash.

It is built on two community trees that did the hard part — the RTL8197F target on Linux 6.18
and the Tenda AC10 port. This repository adds the K7: device tree, switch pin setup, image
recipe, a fix for the flash chip's write protection, and install notes.

> **Status, 2026-12-17: wired router image (rev4.1), tested on one unit.** Use at your own risk.
> Keep the unit's stock data: these images never write the bootloader or factory area, but a
> failed install can still leave a unit that needs a serial console or a flash programmer.

## What works

- Boots from flash; recovery-mode install over the LAN (see [docs/INSTALL.md](docs/INSTALL.md)).
- `sysupgrade` over SSH, keeping settings (tested on the unit, from a rev3-based image to rev4.1).
- RTL8367RB switch, gigabit, factory MAC address. Default: all four ports on one LAN.
  A separate WAN port is a few `uci` lines ([docs/INSTALL.md](docs/INSTALL.md) §6); tested with
  traffic both ways on the WAN port (internet through it not tried yet).
- SSH (dropbear, RSA host key), static `192.168.3.1/24`, mDNS name `k7.local`.
- rev4.1 adds firewall4 (nftables), dnsmasq (DHCP off on the LAN until you turn it on) and
  tcpdump.
- Settings kept on flash (JFFS2 in `rootfs_data`) across reboots and upgrades — needs the
  [write-protection fix](docs/FLASH-WRITE-PROTECTION.md), included since rev3.
- `k7-info`: read-only hardware report (SoC package code, switch pins, partition hashes).

## Not yet

- **Wi-Fi.** 2.4 GHz (the RTL8197F's own radio) should be possible with the vendor driver the
  base tree carries. 5 GHz (RTL8814BR) has no working driver in any open tree.
- **More than two routed networks.** The SoC's internal switch hands only VLAN 9 (LAN) and VLAN 8
  (WAN) to the CPU, so other VLANs can be switched between ports but not routed by the K7
  without a driver change.
- LEDs and the WPS/RST button.
- Going back to stock: untested. Tenda publishes AC23 v1 firmware, but whether the recovery mode
  takes it has not been tried.

## Hardware

| | |
|---|---|
| SoC | Realtek RTL8197FH, MIPS 24Kc, 1 GHz (package code 4 or 5 on the tested unit) |
| RAM / flash | 64 MB / 8 MB SPI NOR, BoHong BH25Q64 (JEDEC `68 40 17`) |
| Switch | RTL8367RB, bit-banged SMI; pins chosen by package code as the stock kernel does |
| Ports | Socket `3/IPTV` = switch port 0, `2` = port 1, `1` = port 3, `WAN` = port 4; CPU = port 6 (port 2 has no socket) |
| Wi-Fi | RTL8197F 2.4 GHz (internal), RTL8814BR 5 GHz (PCIe) — both unused for now |
| Serial | 115200 8N1, `ttyS0`; header pads `VCC TX RX GND` on the board edge |
| Bootloader | Realtek; `cs6c` image at flash `0x30000`, RAM `0x80A00000`; recovery TFTP at `192.168.1.6` |

Flash map used by this image: `boot` 0x000000–0x02FFFF (bootloader + factory data, read-only),
`kernel` 0x030000–0x26FFFF, `rootfs` 0x270000–0x5FFFFF, `rootfs_data` 0x600000–0x7DFFFF,
`cfm` and `cfm_backup` 0x7E0000–0x7FFFFF (stock settings, read-only).

## Install

[docs/INSTALL.md](docs/INSTALL.md): recovery mode (hold WPS/RST through power-on for 30 s; the
bootloader answers ARP, not ping, at `192.168.1.6`), TFTP upload, first login.

Images in [`release/`](release/):

| | file | SHA-256 |
|---|---|---|
| install (recovery mode, TFTP-tested) | `rev3/…-tftp-factory.bin` | `3ca87416ab8382f4a1f4ec1233b65474bb22afa9883756e8a639b3edeac3eb24` |
| upgrade over SSH | `rev4.1/…-sysupgrade.bin` | `e64a0794ea758faab5d01c009b5cccbaa5651dbda40f60403fee1dff5d5c6977` |
| install, one step (not yet tried by TFTP) | `rev4.1/…-tftp-factory.bin` | `76af74d670b1915bce3119505171545421e25e2c06bdbe4fb964eeef0351d519` |

Recommended path: install rev3 through recovery mode, then `sysupgrade` to rev4.1 (both steps
tested on the unit). rev4.1's own
install file has the same layout and its 4.19 MB boot segment boots on the K7, but it has not been
sent through the bootloader's TFTP yet.
**Never flash the Tenda AC10 image on a K7** — different RAM, port map and pins.

## Build

1. Assemble the Tenda AC10 tree at the revisions in [`versions.sh`](versions.sh), following the
   [tenda-ac10-openwrt](https://github.com/Mr-T-443/tenda-ac10-openwrt) instructions
   (OpenWrt + the openwrt-ts7022 RTL8197F target + the AC10 overlay).
2. `sh apply-k7.sh /path/to/openwrt` — copies the files in `k7/` into the tree at the paths in
   `k7/MANIFEST`, removes the ones listed in `k7/remove.txt` (Wi-Fi scripts, other boards' LEDs,
   hardware NAT), and sets `.config` from `k7/k7.diffconfig`.
3. `cd /path/to/openwrt && make defconfig && make -j$(nproc)`
4. `bin/targets/rtl819x/rtl8197f/openwrt-rtl819x-rtl8197f-speedefy_k7-squashfs-{tftp-factory,sysupgrade}.bin`
   (rev4.1 with this `k7.diffconfig`; rev3 was built from the same files at commit `d94893b`).

What the K7 files change: `dts/rtl8197f_speedefy_k7.dts` (new); `790-k7-skip-unverified-board-init.patch`
(switch pins by package code, as the stock kernel picks them); `487-bohong-bh25q64-skip-sfdp.patch`
(the AC10's flash chip entry plus the write-protection fix); the `speedefy_k7` device in
`image/rtl8197f.mk` and `scripts/k7-tftp-image.py` (single `cs6c` segment ending at flash
`0x399002` for rev3 and `0x45C002` for rev4.1 — always at the end of the rootfs, so the checksum
the bootloader checks never covers `rootfs_data`; the sysupgrade image uses the same layout);
kernel options in `rtl8197f/config-6.18`; and wired-only network defaults in `base-files`.
The network defaults run once per configuration (`uci-defaults/07_k7_network` marks it with
`network.globals.k7_defaults=1`); `08_k7_lan_repair` restores the LAN's switch VLAN if a
configuration lacks it, and `09_k7_dhcp_default` keeps DHCP off on the LAN once per DHCP config.
An unpublished rev4 lacked those checks and lost its LAN VLAN after a settings-keeping
`sysupgrade`; rev4.1 fixes it.

## Credits

- [rastral-null/openwrt-ts7022](https://github.com/rastral-null/openwrt-ts7022) — the RTL8197F
  target, drivers and vendor Wi-Fi driver on Linux 6.18.
- [Mr-T-443/tenda-ac10-openwrt](https://github.com/Mr-T-443/tenda-ac10-openwrt) — the Tenda AC10
  port: BH25Q64 support, the `cs6c` image format, switch setup and recovery notes.
- The OpenWrt project.

## License

GPL-2.0, as OpenWrt and the Linux kernel. See [LICENSE](LICENSE).
