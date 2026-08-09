/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm DVI output: board serial bus and TMDS transmitters.
 *
 * The DVI transmitters are external parts on a board-wide I2C bus, not part of
 * the GPU -- VideoTMDSControl is inert and never touched by the vendor driver.
 * That bus shares its pins with the hardware ROM controller, so bit 0 of the ROM
 * command register claims the pins for manual bit-banging and must be cleared to
 * hand them back.
 *
 * A PCA9557 expander muxes the bus between the two heads, which is why the
 * transmitter for head 1 is reached only after flipping its head-select bit.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#include <unistd.h>

#include "wildcat.h"

#define WC_I2C_DELAY_US		17
#define WC_I2C_PROBE_RETRIES	100

static uint32_t
wildcat_rom_reg(WildcatPtr pWc)
{
	return pWc->family == WC_FAMILY_U21 ? WC_ROM_COMMAND_W20 : WC_ROM_COMMAND;
}

static void
wildcat_rom_claim(WildcatPtr pWc)
{
	uint32_t reg = wildcat_rom_reg(pWc);

	wildcat_write32(pWc, reg, wildcat_read32(pWc, reg) | WC_ROMI2C_MANUAL);
}

static void
wildcat_rom_release(WildcatPtr pWc)
{
	uint32_t reg = wildcat_rom_reg(pWc);

	wildcat_write32(pWc, reg, wildcat_read32(pWc, reg) & ~WC_ROMI2C_MANUAL);
}

/* Open drain: writing the output bit high releases the line. */
static void
wildcat_rom_set(WildcatPtr pWc, int scl, int sda)
{
	uint32_t reg = wildcat_rom_reg(pWc);
	uint32_t v = wildcat_read32(pWc, reg);

	v &= ~(WC_ROMI2C_SCL_OUT | WC_ROMI2C_SDA_OUT);
	if (scl)
		v |= WC_ROMI2C_SCL_OUT;
	if (sda)
		v |= WC_ROMI2C_SDA_OUT;
	wildcat_write32(pWc, reg, v | WC_ROMI2C_MANUAL);
	usleep(WC_I2C_DELAY_US);
}

static int
wildcat_rom_get_sda(WildcatPtr pWc)
{
	return (wildcat_read32(pWc, wildcat_rom_reg(pWc)) & WC_ROMI2C_SDA_IN) ? 1 : 0;
}

static void
wildcat_i2c_start(WildcatPtr pWc)
{
	wildcat_rom_set(pWc, 1, 1);
	wildcat_rom_set(pWc, 1, 0);
	wildcat_rom_set(pWc, 0, 0);
}

static void
wildcat_i2c_stop(WildcatPtr pWc)
{
	wildcat_rom_set(pWc, 0, 0);
	wildcat_rom_set(pWc, 1, 0);
	wildcat_rom_set(pWc, 1, 1);
}

/* Returns TRUE if the slave acknowledged. */
static Bool
wildcat_i2c_write_byte(WildcatPtr pWc, uint8_t val)
{
	int i, ack;

	for (i = 7; i >= 0; i--) {
		int bit = (val >> i) & 1;

		wildcat_rom_set(pWc, 0, bit);
		wildcat_rom_set(pWc, 1, bit);
		wildcat_rom_set(pWc, 0, bit);
	}

	wildcat_rom_set(pWc, 0, 1);
	wildcat_rom_set(pWc, 1, 1);
	ack = !wildcat_rom_get_sda(pWc);
	wildcat_rom_set(pWc, 0, 1);

	return ack;
}

static uint8_t
wildcat_i2c_read_byte(WildcatPtr pWc, Bool ack)
{
	uint8_t val = 0;
	int i;

	for (i = 7; i >= 0; i--) {
		wildcat_rom_set(pWc, 0, 1);
		wildcat_rom_set(pWc, 1, 1);
		val |= wildcat_rom_get_sda(pWc) << i;
		wildcat_rom_set(pWc, 0, 1);
	}

	wildcat_rom_set(pWc, 0, ack ? 0 : 1);
	wildcat_rom_set(pWc, 1, ack ? 0 : 1);
	wildcat_rom_set(pWc, 0, ack ? 0 : 1);

	return val;
}

static Bool
wildcat_i2c_write_reg(WildcatPtr pWc, uint8_t slave, uint8_t index, uint8_t val)
{
	Bool ok;

	wildcat_i2c_start(pWc);
	ok = wildcat_i2c_write_byte(pWc, slave) &&
	     wildcat_i2c_write_byte(pWc, index) &&
	     wildcat_i2c_write_byte(pWc, val);
	wildcat_i2c_stop(pWc);

	return ok;
}

static Bool
wildcat_i2c_read_reg(WildcatPtr pWc, uint8_t slave, uint8_t index, uint8_t *out)
{
	Bool ok;

	wildcat_i2c_start(pWc);
	ok = wildcat_i2c_write_byte(pWc, slave) &&
	     wildcat_i2c_write_byte(pWc, index);
	if (ok) {
		wildcat_i2c_start(pWc);
		ok = wildcat_i2c_write_byte(pWc, slave + 1);
		if (ok)
			*out = wildcat_i2c_read_byte(pWc, FALSE);
	}
	wildcat_i2c_stop(pWc);

	return ok;
}

/*
 * Flip the PCA9557 mux so the board bus reaches the requested head's
 * transmitter.  Without this, head 1 is programmed through head 0's part.
 */
static Bool
wildcat_i2c_select_head(WildcatPtr pWc, int head)
{
	uint8_t v;

	if (!wildcat_i2c_read_reg(pWc, WC_I2C_PCA9557, WC_PCA9557_OUTPUT_REG, &v))
		return FALSE;

	if (head)
		v |= WC_PCA9557_HEAD_SELECT;
	else
		v &= ~WC_PCA9557_HEAD_SELECT;

	return wildcat_i2c_write_reg(pWc, WC_I2C_PCA9557, WC_PCA9557_OUTPUT_REG, v);
}

/*
 * Point the board expander at a head.  Exposed because the DDC path needs it
 * too: on this hardware selecting the DDC bus by video register base alone is
 * not sufficient, and both heads otherwise read the same monitor.
 */
Bool
WildcatBoardSelectHead(ScrnInfoPtr pScrn, int head)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	Bool ok;

	wildcat_rom_claim(pWc);
	wildcat_i2c_stop(pWc);
	ok = wildcat_i2c_select_head(pWc, head);
	wildcat_rom_release(pWc);

	return ok;
}

/*
 * Which transmitter address answers for a head.  This keys on the *adapter ID*,
 * not the chip family: boards in the same family differ.  Only the P20 and P25
 * development boards and the Realizm 500 use a second address for head 1; the
 * rest carry a dual-link pair per connector behind the PCA9557 mux and always
 * answer at the primary address.
 */
static uint8_t
wildcat_tmds_slave(WildcatPtr pWc, int head)
{
	if (!pWc->board)
		return WC_I2C_TMDS_PRIMARY;

	/* Realizm 100 boards with this subsystem id always use the primary. */
	if (pWc->PciInfo->subdevice_id == 0x1052)
		return WC_I2C_TMDS_PRIMARY;

	switch (pWc->board->adapterId) {
	case 1:		/* P20 Development */
	case 6:		/* P25 Development */
	case 7:		/* Realizm 500 */
		return head ? WC_I2C_TMDS_SECONDARY : WC_I2C_TMDS_PRIMARY;
	default:
		return WC_I2C_TMDS_PRIMARY;
	}
}

static Bool
wildcat_tmds_probe(WildcatPtr pWc, uint8_t slave, uint16_t *vendor,
		   uint16_t *device)
{
	uint8_t b[4];
	int i, tries;

	/* The transmitter can take a while to answer after a mode change. */
	for (tries = 0; tries < WC_I2C_PROBE_RETRIES; tries++) {
		uint8_t dummy;

		if (wildcat_i2c_read_reg(pWc, slave, WC_TMDS_VENDOR_LO, &dummy))
			break;
	}
	if (tries == WC_I2C_PROBE_RETRIES)
		return FALSE;

	for (i = 0; i < 4; i++)
		if (!wildcat_i2c_read_reg(pWc, slave, WC_TMDS_VENDOR_LO + i, &b[i]))
			return FALSE;

	*vendor = b[0] | (b[1] << 8);
	*device = b[2] | (b[3] << 8);
	return TRUE;
}

/* Single-link parts take four registers and nothing else -- 0x0D and 0x0F are
 * dual-link-only and are outside the published SiI164 map. */
static void
wildcat_tmds_program_single(WildcatPtr pWc, uint8_t slave, Bool enable)
{
	if (!enable) {
		wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CTL1, WC_TMDS_CTL1_DISABLE);
		return;
	}

	wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CTL1, WC_TMDS_CTL1_ENABLE);
	wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CTL2, WC_TMDS_CTL2_VALUE);
	wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CTL3, WC_TMDS_CTL3_VALUE);
	wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CFG_0C, WC_TMDS_0C_VALUE);
}

static void
wildcat_tmds_program_dual_half(WildcatPtr pWc, uint8_t slave, Bool enable,
			       Bool secondary, Bool dual_link)
{
	if (!enable) {
		wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CTL1, WC_TMDS_CTL1_DISABLE);
		return;
	}

	wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CTL1,
			      (secondary && !dual_link) ? WC_TMDS_CTL1_LINK_DOWN
							: WC_TMDS_CTL1_ENABLE);
	if (secondary)
		wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CTL2, WC_TMDS_CTL2_VALUE);
	wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CTL3, WC_TMDS_CTL3_VALUE);
	wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CFG_0C, WC_TMDS_0C_VALUE);
	wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CFG_0D, WC_TMDS_0D_VALUE);
	wildcat_i2c_write_reg(pWc, slave, WC_TMDS_CFG_0F, WC_TMDS_0F_VALUE);
}

/*
 * Program the DVI transmitter for a head.  mode == NULL powers it down.
 * Returns TRUE if a transmitter was found and configured.
 */
Bool
WildcatTMDSSet(ScrnInfoPtr pScrn, int head, DisplayModePtr mode,
	       Bool *dualLinkOut, uint32_t *driveOut)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	Bool enable = mode != NULL;
	uint16_t vendor, device;
	uint8_t slave;
	Bool dual_link = FALSE;
	Bool ok = FALSE;

	if (dualLinkOut)
		*dualLinkOut = FALSE;
	if (driveOut)
		*driveOut = 0;

	wildcat_rom_claim(pWc);

	/* Reset the bus before touching it -- the ROM controller may have left
	 * it mid-transfer. */
	wildcat_i2c_stop(pWc);
	wildcat_i2c_start(pWc);
	wildcat_i2c_stop(pWc);

	if (!wildcat_i2c_select_head(pWc, head)) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "head %d: no PCA9557 board expander\n", head);
		goto out;
	}

	slave = wildcat_tmds_slave(pWc, head);
	if (!wildcat_tmds_probe(pWc, slave, &vendor, &device)) {
		xf86DrvMsg(pScrn->scrnIndex, X_INFO,
			   "head %d: no TMDS transmitter at 0x%02x\n", head, slave);
		goto out;
	}

	xf86DrvMsg(pScrn->scrnIndex, X_INFO,
		   "head %d: TMDS %04x:%04x at 0x%02x\n",
		   head, vendor, device, slave);

	if (vendor == WC_TMDS_ID_SII_VENDOR && device == WC_TMDS_ID_SII1178_DEVICE) {
		uint8_t v;

		/* Dual-link pair: the two halves are always at the fixed
		 * primary/secondary addresses regardless of head. */
		if (wildcat_i2c_read_reg(pWc, WC_I2C_TMDS_PRIMARY, 0x33, &v))
			wildcat_i2c_write_reg(pWc, WC_I2C_TMDS_PRIMARY, 0x33,
					      v & ~0x40);

		wildcat_i2c_write_reg(pWc, WC_I2C_TMDS_PRIMARY, WC_TMDS_CTL2,
				      WC_TMDS_CTL2_MASTER);
		wildcat_tmds_program_dual_half(pWc, WC_I2C_TMDS_PRIMARY, enable,
					       FALSE, FALSE);

		/*
		 * 0x0C bit 6 is hardware-supplied and only meaningful after
		 * 0x0C has been written, so this read must come after the
		 * primary is programmed, not before.
		 */
		if (enable && mode->Clock > WC_TMDS_DUALLINK_KHZ &&
		    wildcat_i2c_read_reg(pWc, WC_I2C_TMDS_PRIMARY,
					 WC_TMDS_CFG_0C, &v) &&
		    (v & WC_TMDS_DUALLINK_PRESENT))
			dual_link = TRUE;

		if (dual_link)
			wildcat_tmds_program_dual_half(pWc, WC_I2C_TMDS_PRIMARY,
						       enable, FALSE, TRUE);

		wildcat_tmds_program_dual_half(pWc, WC_I2C_TMDS_SECONDARY, enable,
					       TRUE, dual_link);

		if (driveOut)
			*driveOut = 9;
		if (enable)
			xf86DrvMsg(pScrn->scrnIndex, X_INFO,
				   "head %d: %s link at %d kHz\n", head,
				   dual_link ? "dual" : "single", mode->Clock);
		ok = TRUE;
	} else if ((vendor == WC_TMDS_ID_TFP410_VENDOR &&
		    device == WC_TMDS_ID_TFP410_DEVICE) ||
		   device == WC_TMDS_ID_SII164_DEVICE) {
		/* Key on the device word: the vendor word 0x5448 the vendor
		 * driver matches on disagrees with published SiI164 data. */
		wildcat_tmds_program_single(pWc, slave, enable);
		ok = TRUE;
	} else {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "head %d: unrecognised TMDS %04x:%04x\n",
			   head, vendor, device);
	}

	if (dualLinkOut)
		*dualLinkOut = dual_link;

out:
	wildcat_rom_release(pWc);
	return ok;
}

/* Probe only: is a DVI transmitter present on this head? */
Bool
WildcatTMDSPresent(ScrnInfoPtr pScrn, int head)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint16_t vendor, device;
	Bool ok = FALSE;

	wildcat_rom_claim(pWc);
	wildcat_i2c_stop(pWc);

	if (wildcat_i2c_select_head(pWc, head))
		ok = wildcat_tmds_probe(pWc, wildcat_tmds_slave(pWc, head),
					&vendor, &device);

	wildcat_rom_release(pWc);
	return ok;
}
