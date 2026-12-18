# Installing on a Speedefy K7 / Tenda AC23 v1 over the LAN

Tested on one unit (Speedefy firmware `V16.03.09.07_multi`, board `10041361 V1.1`). The stock
firmware is overwritten and going back is untested. The install image writes flash
`0x030000–0x399002` only: the bootloader, the factory data, OpenWrt's settings area and the stock
settings stay as they are, so recovery mode keeps working if an attempt fails.

Steps 1–4 install rev3 (`release/rev3/openwrt-rtl819x-rtl8197f-speedefy_k7-squashfs-tftp-factory.bin`,
SHA-256 `3ca87416ab8382f4a1f4ec1233b65474bb22afa9883756e8a639b3edeac3eb24`; check it before you
send it). Step 5 upgrades to rev4.1 over SSH.

## 1. Cable and PC address

Cable the PC to the router's yellow LAN port **1**. Nothing else on the router — not the WAN port.
Give that PC interface an address in `192.168.1.0/24`, for example `192.168.1.250/24`, no gateway.

```sh
# Linux
sudo ip addr add 192.168.1.250/24 dev eth0
```
```powershell
# Windows, elevated PowerShell (use your adapter's name)
New-NetIPAddress -InterfaceAlias 'Ethernet' -IPAddress 192.168.1.250 -PrefixLength 24
New-NetFirewallRule -DisplayName 'K7 TFTP' -Direction Inbound -Protocol UDP -RemoteAddress 192.168.1.6 -Action Allow
```

If your home network is also `192.168.1.0/24`, use a `/32` address and a host route for
`192.168.1.6` only, on the router's cable (`New-NetRoute -DestinationPrefix 192.168.1.6/32
-InterfaceAlias 'Ethernet' -NextHop 0.0.0.0`, or `ip route add 192.168.1.6/32 dev eth0`).

## 2. Recovery mode

Unplug the power. Press and hold **WPS/RST**, plug the power back in, keep holding for
**30 seconds**, release. (15 seconds was not enough on the tested unit.)

The bootloader then answers **ARP, never ping**, at `192.168.1.6`:

```sh
ping -c 1 192.168.1.6; ip neigh show 192.168.1.6      # Linux: an lladdr entry = recovery mode
```
```powershell
ping -n 1 192.168.1.6; arp -a | findstr 192.168.1.6   # Windows: a MAC address = recovery mode
```

The ping itself times out; the ARP entry is what counts. On a normal boot the bootloader also
answers ARP at `.6` for about 7 seconds before it starts the firmware.

## 3. Upload

```sh
curl -T openwrt-rtl819x-rtl8197f-speedefy_k7-squashfs-tftp-factory.bin tftp://192.168.1.6/   # Linux
```
```powershell
tftp -i 192.168.1.6 PUT openwrt-rtl819x-rtl8197f-speedefy_k7-squashfs-tftp-factory.bin      # Windows (TFTP Client feature)
```

The bootloader burns the file as soon as it has arrived. **Leave the power alone for 3
minutes.** On the tested unit it did not restart by itself afterwards; after the wait, unplug
and replug the power (no button).

## 4. First boot and login

About 45 seconds after power-on OpenWrt answers at `192.168.3.1` (static, no DHCP). Give the PC
an address in that network, for example `192.168.3.181/24`, then:

```sh
ssh root@192.168.3.1          # no password yet
```

The settings partition still holds stock-firmware leftovers, which are not JFFS2, so settings
would only live in RAM. Clear it once, then set the password:

```sh
mtd erase rootfs_data
mount_root done               # formats rootfs_data as JFFS2 and moves the current settings onto it
mount | grep overlay          # expect: /dev/mtdblock3 on /overlay type jffs2
passwd
k7-info                       # read-only hardware report and a SHA-256 for every partition
```

Back up `boot` (bootloader and factory data), `cfm` and `cfm_backup` and keep them: for example
`cat /dev/mtd0ro > /tmp/boot.bin`, copy it off with `scp`, and compare its SHA-256 with `k7-info`.

## 5. Upgrade to rev4.1 (sysupgrade, keeps settings)

From the PC (SHA-256 of `release/rev4.1/openwrt-rtl819x-rtl8197f-speedefy_k7-squashfs-sysupgrade.bin`:
`e64a0794ea758faab5d01c009b5cccbaa5651dbda40f60403fee1dff5d5c6977`):

```sh
scp -O openwrt-rtl819x-rtl8197f-speedefy_k7-squashfs-sysupgrade.bin root@192.168.3.1:/tmp/
ssh root@192.168.3.1
sysupgrade -T /tmp/openwrt-rtl819x-rtl8197f-speedefy_k7-squashfs-sysupgrade.bin   # checks only
sysupgrade -v /tmp/openwrt-rtl819x-rtl8197f-speedefy_k7-squashfs-sysupgrade.bin
```

The session ends with `Command failed: ... (Connection failed)` — normal, the upgrade has taken over.
It writes the rootfs, then the kernel, then your saved settings, and restarts by itself; the router
answers again after about 3–4 minutes. A power cut in the middle leaves no valid kernel: recover
through recovery mode (steps 2–3), which is untouched.

## 6. Separate WAN port (optional)

The blue WAN socket is switch port 4. Only VLANs 8 and 9 reach the CPU, so WAN uses 8:

```sh
uci show network | grep "vlan='9'"                 # find the LAN VLAN section, e.g. @switch_vlan[0]
uci set network.@switch_vlan[0].ports='0 1 3 6t'   # LAN: sockets 3/IPTV, 2, 1
uci add network switch_vlan
uci set network.@switch_vlan[-1].device='switch0'
uci set network.@switch_vlan[-1].vlan='8'
uci set network.@switch_vlan[-1].ports='4 6t'      # WAN socket
uci set network.wan=interface
uci set network.wan.device='eth0.8'
uci set network.wan.proto='dhcp'                   # or 'static' / 'none'
uci commit network && /etc/init.d/network reload
```

The default firewall puts `wan` in the `wan` zone (input rejected, NAT on). Tested: traffic in both
directions on the WAN port. Not tried yet: internet through it.

## If it goes wrong

- Nothing below `0x030000` is written, so recovery mode keeps working: repeat from step 2.
- Serial console: 115200 8N1, 3.3 V, pads `VCC TX RX GND` on the board edge (do not connect VCC).
