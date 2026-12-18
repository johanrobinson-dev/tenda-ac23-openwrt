#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Put the Speedefy K7 / Tenda AC23 v1 files into an OpenWrt tree that was assembled for the
# Tenda AC10 port at the revisions in versions.sh, and set the K7 build configuration.
# Usage: sh apply-k7.sh /path/to/openwrt
set -eu
here=$(cd "$(dirname "$0")" && pwd)
tree=${1:?usage: sh apply-k7.sh /path/to/openwrt}
t="$tree/target/linux/rtl819x"
[ -d "$t" ] || { echo "no target/linux/rtl819x in $tree: assemble the AC10 tree first" >&2; exit 1; }
[ -f "$t/dts/rtl8197f_tenda_ac10_vg.dts" ] || { echo "$tree does not look like the AC10 tree" >&2; exit 1; }

# 1. K7 files, as listed in k7/MANIFEST: name, mode, destination
grep -v '^#' "$here/k7/MANIFEST" | while read -r name mode dest; do
	[ -n "$name" ] || continue
	mkdir -p "$tree/$(dirname "$dest")"
	cp "$here/k7/$name" "$tree/$dest"
	chmod "$mode" "$tree/$dest"
done

# 2. files the wired K7 image leaves out (Wi-Fi scripts, other boards' LEDs, hardware NAT)
while read -r f; do
	[ -n "$f" ] && rm -f "$tree/$f"
done < "$here/k7/remove.txt"
find "$t/base-files" -type d -empty -delete

# 3. build configuration: speedefy_k7 only
cp "$here/k7/k7.diffconfig" "$tree/.config"

echo "K7 files applied. Next: cd $tree && make defconfig && make -j\$(nproc)"
