// SPDX-License-Identifier: GPL-2.0-only
/*
 * k7sr - look at (and, only when told exactly what to expect, rewrite) the
 * status registers of the SPI NOR flash on the Speedefy K7 / Tenda AC23 v1.
 *
 * The flash is a BoHong BH25Q64 (JEDEC 68 40 17) on the RTL8197F SPIC,
 * driven by spi-sheipa.  That driver lets the spi-nor core send RDSR and a
 * one-byte WRSR only, and the core has no lock support for this chip, so a
 * block-protected chip looks to Linux like a chip that silently ignores
 * every erase and program.  This module reads all three status registers
 * and checks that WREN reaches the chip, using the same register sequences
 * as the driver itself, while holding the same locks the kernel holds for
 * every flash operation (the spi-nor lock, then the controller's bus and
 * I/O locks), so nothing else talks to the flash at the same time.
 *
 *   insmod k7sr.ko
 *       report only; nothing is sent to the chip except reads, WREN, WRDI
 *
 *   insmod k7sr.ko write=1 expect_sr1=0xNN expect_sr2=0xNN \
 *                  new_sr1=0xNN new_sr2=0xNN [sr_bytes=1|2]
 *       rewrite the status register with one WRSR (sr_bytes=1: SR1 only,
 *       exactly as the driver does it; sr_bytes=2: SR1 and SR2), but only
 *       if the chip still holds the expected values, and only if no
 *       lock/OTP/quad bit would change.
 *
 * The result is in /sys/module/k7sr/parameters/report and in the kernel log.
 * rmmod afterwards; the module keeps no state and touches nothing on unload.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/delay.h>
#include <linux/mutex.h>
#include <linux/mtd/mtd.h>
#include <linux/mtd/spi-nor.h>
#include <linux/spi/spi.h>
#include <linux/spi/spi-mem.h>

#include "spi-sheipa.h"

#define K7_RDSR2	0x35
#define K7_RDSR3	0x15

/* SR1 */
#define K7_SR1_WIP	BIT(0)
#define K7_SR1_WEL	BIT(1)
#define K7_SR1_SRP0	BIT(7)
/* SR2: bits a WRSR must never change from here */
#define K7_SR2_SRP1	BIT(0)
#define K7_SR2_QE	BIT(1)
#define K7_SR2_LB	(BIT(3) | BIT(4) | BIT(5))

static bool write;
module_param(write, bool, 0444);
MODULE_PARM_DESC(write, "Rewrite SR1+SR2 (needs all four values below)");
static int expect_sr1 = -1, expect_sr2 = -1, new_sr1 = -1, new_sr2 = -1;
static int sr_bytes = 1;
module_param(sr_bytes, int, 0444);
module_param(expect_sr1, int, 0444);
module_param(expect_sr2, int, 0444);
module_param(new_sr1, int, 0444);
module_param(new_sr2, int, 0444);

static char report[2048];
module_param_string(report, report, sizeof(report), 0444);
MODULE_PARM_DESC(report, "What this load found and did");

static size_t rlen;
static bool hw_timeout;

static void say(const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vscnprintf(report + rlen, sizeof(report) - rlen, fmt, ap);
	va_end(ap);
	pr_info("k7sr: %s", report + rlen);
	rlen += n;
}

/* spi_flash_wait_busy() from the driver, with a timeout that works. */
static void k7_ssi_wait(struct spi_flash_portmap *m)
{
	unsigned int n;

	for (n = 0; n < 100000; n++) {
		if (DW_BIT_GET_UNSHIFTED(m->sr, bfoSPI_FLASH_SR_TXE))
			return;
		if (!DW_BIT_GET_UNSHIFTED(m->sr, bfoSPI_FLASH_SR_BUSY))
			return;
		cpu_relax();
	}
	hw_timeout = true;
}

/*
 * flash_get_status() from the driver, for any one-byte register read:
 * command out, one byte back, single channel.
 */
static u8 k7_read_reg(struct spi_flash_portmap *m, u8 cmd)
{
	m->ssienr = 0;
	m->ctrlr1 = 1;
	DW_BITS_SET_VAL(m->auto_length, bfoSPI_FLASH_AUTO_LEN_DUM,
			DEF_RD_TUNING_DUMMY_CYCLE, bfwSPI_FLASH_AUTO_LEN_DUM);
	/* flash_rx_cmd() */
	m->ssienr = 0;
	m->ctrlr0 = m->ctrlr0 | 0x0300;
	m->ctrlr0 = m->ctrlr0 & 0xfff0ffff;
	m->dr[0].byte = cmd;
	m->ssienr = 1;
	k7_ssi_wait(m);
	return m->dr[0].byte & 0xff;
}

/* flash_wait_busy() from the driver, bounded to about a second. */
static int k7_wait_wip(struct spi_flash_portmap *m)
{
	unsigned int n;

	for (n = 0; n < 10000; n++) {
		if (!(k7_read_reg(m, RDSR) & K7_SR1_WIP))
			return 0;
		udelay(100);
	}
	return -ETIMEDOUT;
}

/* flash_tx_cmd() from the driver: one command byte, nothing else. */
static int k7_tx_cmd(struct spi_flash_portmap *m, u8 cmd)
{
	m->ssienr = 0;
	m->ctrlr0 = m->ctrlr0 & 0xfffffcff;
	m->ctrlr0 = m->ctrlr0 & 0xfff0ffff;
	m->dr[0].byte = cmd;
	m->ssienr = 1;
	k7_ssi_wait(m);
	return k7_wait_wip(m);
}

/* flash_read_id() + do_spi_recv() from the driver: RDID, three bytes. */
static void k7_read_id(struct spi_flash_portmap *m, u8 id[3])
{
	u32 cycle, word;

	m->ssienr = 0;
	m->ctrlr1 = 3;
	cycle = (m->ctrlr0 & 0x00100000) ? m->fbaudr : m->baudr;
	cycle = cycle * 0 * 2 + DEF_RD_TUNING_DUMMY_CYCLE;
	DW_BITS_SET_VAL(m->auto_length, bfoSPI_FLASH_AUTO_LEN_DUM,
			cycle, bfwSPI_FLASH_AUTO_LEN_DUM);
	m->ssienr = 0;
	m->ctrlr0 = m->ctrlr0 | 0x0300;
	m->ctrlr0 = m->ctrlr0 & 0xfff0ffff;
	m->dr[0].byte = RDID;
	m->ctrlr1 = 3;
	m->ssienr = 1;
	k7_ssi_wait(m);
	word = le32_to_cpu(m->dr[0].word);
	memcpy(id, &word, 3);
}

/*
 * flash_set_status() from the driver.  sr_bytes=1 is the driver's own
 * sequence (WRSR + SR1, the status byte sent as a one-byte address phase);
 * sr_bytes=2 widens it to WRSR + SR1 + SR2 so SR2 can be written back with
 * the value it already has (some parts clear QE and SRP1 on the one-byte
 * form).  WREN first, and WEL must be seen before anything is sent.
 */
static int k7_write_sr(struct spi_flash_portmap *m, u8 sr1, u8 sr2, int nbytes)
{
	u32 saved_addr_len;
	int ret;

	ret = k7_tx_cmd(m, WREN);
	if (ret)
		return ret;
	if (!(k7_read_reg(m, RDSR) & K7_SR1_WEL))
		return -EIO;

	saved_addr_len = m->addr_length;
	m->ssienr = 0;
	m->ctrlr0 = m->ctrlr0 & 0xfffffcff;
	m->ctrlr0 = m->ctrlr0 & 0xfff0ffff;
	m->addr_length = nbytes;
	m->dr[0].byte = WRSR;
	m->dr[0].byte = sr1;
	if (nbytes == 2)
		m->dr[0].byte = sr2;
	m->ssienr = 1;
	k7_ssi_wait(m);
	m->ssienr = 0;
	m->addr_length = saved_addr_len;

	return k7_wait_wip(m);
}

static void k7_dump_spic(struct spi_flash_portmap *m)
{
	say("spic ctrlr0=%08x ctrlr1=%08x ssienr=%08x ser=%08x baudr=%08x fbaudr=%08x\n",
	    m->ctrlr0, m->ctrlr1, m->ssienr, m->ser, m->baudr, m->fbaudr);
	say("spic sr=%08x isr=%08x risr=%08x imr=%08x txflr=%08x rxflr=%08x\n",
	    m->sr, m->isr, m->risr, m->imr, m->txflr, m->rxflr);
	say("spic ctrlr2=%08x addr_length=%08x auto_length=%08x valid_cmd=%08x flash_size=%08x\n",
	    m->ctrlr2, m->addr_length, m->auto_length, m->valid_cmd,
	    m->flash_size);
	say("spic rd_fast=%08x rd_dual_o=%08x rd_dual_io=%08x rd_quad_o=%08x rd_quad_io=%08x\n",
	    m->rd_fast_single, m->rd_dual_o, m->rd_dual_io, m->rd_quad_o,
	    m->rd_quad_io);
	say("spic wr_single=%08x wr_dual_i=%08x wr_dual_ii=%08x wr_quad_i=%08x wr_quad_ii=%08x wr_enable=%08x rd_status=%08x\n",
	    m->wr_single, m->wr_dual_i, m->wr_dual_ii, m->wr_quad_i,
	    m->wr_quad_ii, m->wr_enable, m->rd_status);
	say("spic idr=%08x version=%08x\n", m->idr, m->spi_flash_version);
}

static int k7_run(struct spi_flash_portmap *m)
{
	u8 id[3], sr1, sr2, sr3, again1, again2, a, b;
	u32 s_ctrlr0, s_ctrlr1, s_auto, s_addr;
	int ret = 0;

	s_ctrlr0 = m->ctrlr0;
	s_ctrlr1 = m->ctrlr1;
	s_auto = m->auto_length;
	s_addr = m->addr_length;

	k7_dump_spic(m);

	k7_read_id(m, id);
	say("rdid=%02x %02x %02x\n", id[0], id[1], id[2]);
	if (id[0] != 0x68 || id[1] != 0x40 || id[2] != 0x17) {
		say("result=STOP not the BH25Q64 this module is for; nothing sent\n");
		ret = -ENODEV;
		goto restore;
	}

	sr1 = k7_read_reg(m, RDSR);
	sr2 = k7_read_reg(m, K7_RDSR2);
	sr3 = k7_read_reg(m, K7_RDSR3);
	again1 = k7_read_reg(m, RDSR);
	again2 = k7_read_reg(m, K7_RDSR2);
	say("sr1=0x%02x sr2=0x%02x sr3=0x%02x (again: sr1=0x%02x sr2=0x%02x)\n",
	    sr1, sr2, sr3, again1, again2);
	say("sr1 bits: srp0=%d b6=%d b5=%d bp2=%d bp1=%d bp0=%d wel=%d wip=%d\n",
	    !!(sr1 & 0x80), !!(sr1 & 0x40), !!(sr1 & 0x20), !!(sr1 & 0x10),
	    !!(sr1 & 0x08), !!(sr1 & 0x04), !!(sr1 & 0x02), !!(sr1 & 0x01));
	say("sr2 bits: b7=%d cmp=%d lb3=%d lb2=%d lb1=%d b2=%d qe=%d srp1=%d\n",
	    !!(sr2 & 0x80), !!(sr2 & 0x40), !!(sr2 & 0x20), !!(sr2 & 0x10),
	    !!(sr2 & 0x08), !!(sr2 & 0x04), !!(sr2 & 0x02), !!(sr2 & 0x01));

	/* Does a WREN reach the chip?  WEL must go up, then down after WRDI. */
	ret = k7_tx_cmd(m, WREN);
	a = k7_read_reg(m, RDSR);
	k7_tx_cmd(m, WRDI);
	b = k7_read_reg(m, RDSR);
	say("wren_test: after WREN sr1=0x%02x (wel=%d), after WRDI sr1=0x%02x (wel=%d)%s\n",
	    a, !!(a & K7_SR1_WEL), b, !!(b & K7_SR1_WEL),
	    ret ? " [busy timeout]" : "");
	ret = 0;

	if (!write) {
		say("result=READ-ONLY nothing written\n");
		goto restore;
	}

	if (expect_sr1 < 0 || expect_sr2 < 0 || new_sr1 < 0 || new_sr2 < 0 ||
	    expect_sr1 > 0xff || expect_sr2 > 0xff || new_sr1 > 0xff ||
	    new_sr2 > 0xff) {
		say("result=STOP write=1 needs expect_sr1, expect_sr2, new_sr1, new_sr2\n");
		ret = -EINVAL;
		goto restore;
	}
	if ((sr1 & ~(K7_SR1_WEL | K7_SR1_WIP)) != expect_sr1 ||
	    sr2 != expect_sr2) {
		say("result=STOP chip holds sr1=0x%02x sr2=0x%02x, not the expected 0x%02x 0x%02x; nothing written\n",
		    sr1, sr2, expect_sr1, expect_sr2);
		ret = -ESTALE;
		goto restore;
	}
	if (new_sr1 & (K7_SR1_WEL | K7_SR1_WIP) ||
	    (new_sr1 & K7_SR1_SRP0) != (sr1 & K7_SR1_SRP0) ||
	    (new_sr2 & (K7_SR2_SRP1 | K7_SR2_QE | K7_SR2_LB)) !=
	    (sr2 & (K7_SR2_SRP1 | K7_SR2_QE | K7_SR2_LB))) {
		say("result=STOP new values would change a lock, OTP or quad bit; nothing written\n");
		ret = -EPERM;
		goto restore;
	}
	if (sr_bytes != 1 && sr_bytes != 2) {
		say("result=STOP sr_bytes must be 1 or 2\n");
		ret = -EINVAL;
		goto restore;
	}
	if (sr_bytes == 1 && new_sr2 != sr2) {
		say("result=STOP a one-byte WRSR cannot change SR2; nothing written\n");
		ret = -EINVAL;
		goto restore;
	}
	if (sr1 & K7_SR1_SRP0) {
		say("result=STOP srp0 is set, the status register may be pin-locked; nothing written\n");
		ret = -EPERM;
		goto restore;
	}

	ret = k7_write_sr(m, new_sr1, new_sr2, sr_bytes);
	a = k7_read_reg(m, RDSR);
	b = k7_read_reg(m, K7_RDSR2);
	say("write: %d-byte WRSR sr1=0x%02x%s -> ret=%d, chip now sr1=0x%02x sr2=0x%02x\n",
	    sr_bytes, new_sr1, sr_bytes == 2 ? " +sr2" : "", ret, a, b);
	if (!ret && (a & ~(K7_SR1_WEL | K7_SR1_WIP)) == new_sr1 && b == new_sr2)
		say("result=WRITTEN status registers now hold the new values\n");
	else
		say("result=MISMATCH the chip does not hold the new values\n");

restore:
	m->ssienr = 0;
	m->ctrlr0 = s_ctrlr0;
	m->ctrlr1 = s_ctrlr1;
	m->auto_length = s_auto;
	m->addr_length = s_addr;
	if (hw_timeout)
		say("note: the controller busy-wait timed out at least once\n");
	return ret;
}

static int __init k7sr_init(void)
{
	struct mtd_info *part, *master;
	struct spi_controller *ctlr;
	struct sheipa_spi *dws;
	struct spi_nor *nor;
	const char *drv;
	int ret;

	part = get_mtd_device_nm("boot");
	if (IS_ERR(part)) {
		say("result=STOP no mtd partition named boot\n");
		return 0;
	}
	master = mtd_get_master(part);
	nor = container_of(master, struct spi_nor, mtd);
	if (!nor->spimem || !nor->spimem->spi ||
	    !nor->spimem->spi->controller) {
		say("result=STOP flash is not on spi-mem\n");
		goto out_put;
	}
	ctlr = nor->spimem->spi->controller;
	drv = ctlr->dev.parent ? dev_driver_string(ctlr->dev.parent) : "?";
	say("mtd=%s size=0x%llx erasesize=0x%x controller=%s driver=%s\n",
	    master->name, (unsigned long long)master->size, master->erasesize,
	    dev_name(&ctlr->dev), drv);
	if (strcmp(drv, "spi-sheipa")) {
		say("result=STOP controller driver is not spi-sheipa\n");
		goto out_put;
	}
	dws = spi_controller_get_devdata(ctlr);
	if (!dws || !dws->regs) {
		say("result=STOP no controller registers\n");
		goto out_put;
	}

	mutex_lock(&nor->lock);
	mutex_lock(&ctlr->bus_lock_mutex);
	mutex_lock(&ctlr->io_mutex);
	ret = k7_run(dws->regs);
	mutex_unlock(&ctlr->io_mutex);
	mutex_unlock(&ctlr->bus_lock_mutex);
	mutex_unlock(&nor->lock);
	say("done ret=%d\n", ret);

out_put:
	put_mtd_device(part);
	return 0;
}

static void __exit k7sr_exit(void)
{
}

module_init(k7sr_init);
module_exit(k7sr_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("K7 SPI NOR status register check");
