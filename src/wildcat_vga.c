/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm VGA core handoff.
 *
 * The VGA core and the Video Unit contend for the same display heads.  The P10
 * Programmer's Guide is explicit: "If the VGA is running, it must be disabled by
 * setting VGAControlReg.EnableVGADisplay to 0, to allow video output to be
 * driven by the Video Unit."  Without this the head never belongs to us.
 *
 * The sequencer is reached through the legacy-port MMIO alias with 8-bit
 * accesses, and the extended registers are lock-protected.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#include "wildcat.h"

static void
wildcat_sr_write(WildcatPtr pWc, uint32_t unit, uint8_t index, uint8_t val)
{
	MMIO_OUT8((volatile void *)pWc->mmioBase, unit + WC_VGA_SEQ_INDEX, index);
	MMIO_OUT8((volatile void *)pWc->mmioBase, unit + WC_VGA_SEQ_DATA, val);
}

static uint8_t
wildcat_sr_read(WildcatPtr pWc, uint32_t unit, uint8_t index)
{
	MMIO_OUT8((volatile void *)pWc->mmioBase, unit + WC_VGA_SEQ_INDEX, index);
	return MMIO_IN8((volatile void *)pWc->mmioBase, unit + WC_VGA_SEQ_DATA);
}

static void
wildcat_vga_unlock(WildcatPtr pWc, uint32_t unit)
{
	wildcat_sr_write(pWc, unit, WC_SR_LOCK1, WC_SR_UNLOCK1);
	wildcat_sr_write(pWc, unit, WC_SR_LOCK2, WC_SR_UNLOCK2);
}

static void
wildcat_vga_lock(WildcatPtr pWc, uint32_t unit)
{
	wildcat_sr_write(pWc, unit, WC_SR_LOCK1, 0);
	wildcat_sr_write(pWc, unit, WC_SR_LOCK2, 0);
}

/*
 * Take a head away from the VGA core, or give it back.  Idempotent -- the
 * vendor reaches its equivalent twice on some paths.
 *
 * The vendor leaves the extended registers unlocked on exit; we re-lock, which
 * is what its own detect routine does.
 */
void
WildcatVGACoreEnable(ScrnInfoPtr pScrn, int head, Bool enable)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t unit = pWc->chipOff;
	uint8_t mask = WC_SR37_HEAD(head);
	uint8_t v;

	wildcat_vga_unlock(pWc, unit);

	v = wildcat_sr_read(pWc, unit, WC_SR_HEADSELECT);
	wildcat_sr_write(pWc, unit, WC_SR_HEADSELECT,
			 enable ? (v | mask) : (v & ~mask));

	if (!enable) {
		v = wildcat_sr_read(pWc, unit, WC_SR_VGACONTROL);
		if (v & WC_SR05_ENABLE_VGA_DISPLAY)
			wildcat_sr_write(pWc, unit, WC_SR_VGACONTROL,
					 v & ~WC_SR05_ENABLE_VGA_DISPLAY);
	} else {
		v = wildcat_sr_read(pWc, unit, WC_SR_VGACONTROL);
		wildcat_sr_write(pWc, unit, WC_SR_VGACONTROL,
				 v | WC_SR05_ENABLE_VGA_DISPLAY);
	}

	/*
	 * Re-seed the ROM-supplied board output configuration in the top ten
	 * bits of VideoDigitalControl1.  Both heads are re-seeded whichever one
	 * is being taken, matching the vendor.
	 */
	if (pWc->romOutputConfigValid) {
		uint32_t off[2] = { WC_RGN_VIDEO0 + WC_VIDEO_DIGITALCONTROL1,
				    WC_RGN_VIDEO1 + WC_VIDEO_DIGITALCONTROL1 };
		int i;

		for (i = 0; i < 2; i++) {
			uint32_t r = wildcat_read32(pWc, unit + off[i]);

			wildcat_write32(pWc, unit + off[i],
					(r & 0x003fffff) |
					(pWc->romOutputConfig[i] & 0xffc00000));
		}
	}

	wildcat_vga_lock(pWc, unit);
}

/* Is a VGA core present at all?  Unlocks, probes the head-select register and
 * re-locks. */
Bool
WildcatVGACorePresent(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint8_t v;

	wildcat_vga_unlock(pWc, pWc->chipOff);
	v = wildcat_sr_read(pWc, pWc->chipOff, WC_SR_HEADSELECT);
	wildcat_sr_read(pWc, pWc->chipOff, WC_SR_VGACONTROL);
	wildcat_vga_lock(pWc, pWc->chipOff);

	return v != 0xff;
}
