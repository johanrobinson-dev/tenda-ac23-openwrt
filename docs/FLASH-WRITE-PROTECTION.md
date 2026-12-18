# The K7 bootloader write-protects the flash at every boot

## Symptom

OpenWrt boots, but nothing is ever saved. `mtd erase rootfs_data` prints "Unlocking… Erasing…"
and exits 0, yet the data is unchanged; writes through `/dev/mtdblockN` change nothing; no kernel
errors. `rootfs_data` keeps its stock-firmware leftovers, the JFFS2 mount fails ("Cowardly
refusing to erase blocks on filesystem with no valid JFFS2 nodes"), and settings stay on the RAM
overlay.

## Cause

The flash chip (BoHong BH25Q64, JEDEC `68 40 17`) reads status register 1 = `0x1c` at every boot:
BP2..BP0 set, which protects the whole chip (SR2 = `0x00`, SR3 = `0x00`; write-enable does reach
the chip). The K7's bootloader sets this. The stock Tenda/Realtek kernel has lock and unlock
code for this chip maker and unlocks before it writes. The OpenWrt flash entry for the chip had
no lock support, so the chip silently ignored every erase and program.

Clearing the bits by hand (one-byte WRSR of `0x00`) makes the chip writable until the next
boot; after a reboot the bootloader has set `0x1c` again. [`tools/`](../tools) holds `k7sr`,
small kernel module used to read the status registers (and, given the exact expected values, to
rewrite SR1); it talks to the controller with the spi-sheipa driver's own register sequences.

## Fix (in `487-bohong-bh25q64-skip-sfdp.patch` since rev3)

```c
static int bh25q64_late_init(struct spi_nor *nor)
{
	nor->flags &= ~SNOR_F_HAS_16BIT_SR;	/* spi-sheipa sends one status byte, cannot read SR2 */
	return 0;
}

	.flags = SPI_NOR_HAS_LOCK | SPI_NOR_HAS_TB | SPI_NOR_SWP_IS_VOLATILE,
	.fixups = &bh25q64_fixups,	/* late_init above */
```

With `CONFIG_MTD_SPI_NOR_SWP_DISABLE_ON_VOLATILE=y` (already set in this target) the spi-nor core
unlocks the whole chip at probe. The protection is not truly volatile, but it comes back at
every boot, which is what matters here. The one-byte status write is safe on this board because
SR2 is `0x00` (QE and SRP1 clear), so there is nothing in SR2 for it to clear.

Checked on the tested unit after the fix: spi-nor flags `HAS_SR_TB | HAS_LOCK | SWP_IS_VOLATILE`,
SR1 `0x00` after boot, settings kept across reboots.

Other RTL8197F boards with this chip may or may not have a bootloader that does the same; if
saving fails silently, check the status register before anything else.
