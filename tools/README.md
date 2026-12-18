# k7sr — read the SPI NOR status registers on an RTL8197F board

Out-of-tree kernel module for the spi-sheipa controller (built against this tree's kernel).
`insmod k7sr.ko` reads the chip ID, SR1, SR2 and SR3 and checks that write-enable reaches the
chip; the report is in `/sys/module/k7sr/parameters/report`. With
`write=1 expect_sr1=… expect_sr2=… new_sr1=… new_sr2=… [sr_bytes=1|2]` it rewrites the status
register, but only if the chip still holds the expected values and no lock, OTP or quad-enable
bit would change. `rmmod k7sr` afterwards.

Build, from this folder: `make -C <linux build dir> M=$PWD ARCH=mips CROSS_COMPILE=mipsel-openwrt-linux-musl- modules`
(the `Kbuild` adds `drivers/spi` to the include path for `spi-sheipa.h`).
