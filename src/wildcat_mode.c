/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm native mode setting.
 *
 * This follows the vendor's mode-set worker step for step; see
 * docs/data/modeset-sequence.md for the literal transcription and
 * docs/findings/25-display-detect-modeset.md for the evidence.
 *
 * Two things are easy to get wrong and fatal:
 *   - VideoTiming bit 0 must be set or there is no sync, no pixel fetch, and
 *     every VideoUpdate poll hangs because the request bits never clear.
 *   - the VGA core owns the head until told otherwise.
 *
 * All timing is counted from the end of active video, and the transmitter is
 * programmed after the CRTC is already running, not before.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#include <unistd.h>

#include "wildcat.h"

/* Realizm 400/800 only: a vertical front porch of 0 or 1 line is illegal.  The
 * vendor shifts sync out and preserves its width rather than changing VTotal. */
#define WC_VFRONT_MIN		2

#define WC_PLL_LOCK_SPINS	100000
#define WC_UPDATE_SPINS		200000
#define WC_VBLANK_SPINS		2000000

typedef struct {
	uint32_t	control, maincontrol, mainstride, mainfl, mainformat0;
	uint32_t	timing, hsync, hsize, vsync, vsize;
	uint32_t	pll, pllselect, clkctrl0;
	uint32_t	dac, digital0, digital1, portcontrol;
	uint32_t	lutcontrol, mainregionend;
} WildcatHeadState;

static WildcatHeadState wildcat_saved[WC_MAX_HEADS];

/* ------------------------------------------------------------------------- */

/* Busy-wait on the free-running microsecond counter the vendor uses. */
static void
wildcat_stall(WildcatPtr pWc, unsigned usec)
{
	uint32_t reg, ticks, t0, target;

	switch (pWc->family) {
	case WC_FAMILY_U21:	reg = WC_TIMER_U21; ticks = 125; break;
	case WC_FAMILY_P25:	reg = WC_TIMER_P25; ticks = 125; break;
	default:		reg = WC_TIMER_P20; ticks = 67;  break;
	}

	t0 = wildcat_read32(pWc, reg);
	target = t0 + usec * ticks;

	if (target < t0)
		while (wildcat_read32(pWc, reg) > target)
			;
	while (wildcat_read32(pWc, reg) < target)
		;
}

/*
 * Commit latched plane state.  The poll must be gated on the timing generator
 * running: with it stopped the request bits never clear and this hangs.
 */
static void
wildcat_video_commit(WildcatPtr pWc, uint32_t base, uint32_t bits)
{
	int spins = WC_UPDATE_SPINS;

	wildcat_video_or(pWc, base, WC_VIDEO_UPDATE, bits);

	if (!(wildcat_video_read(pWc, base, WC_VIDEO_TIMING) & WC_VTIMING_ENABLE))
		return;

	while (wildcat_video_read(pWc, base, WC_VIDEO_UPDATE) & bits)
		if (--spins <= 0)
			return;
}

static void
wildcat_wait_vblank(ScrnInfoPtr pScrn, int head)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t both = WC_VBLANK_BOTH(pWc->family);
	uint32_t mine = WC_VBLANK_BIT(pWc->family, head);
	uint32_t ien;
	int spins = WC_VBLANK_SPINS;

	/* Always VPU 0's interrupt block, even for VPU 1 -- the dies are
	 * genlocked and two independent vendor emitters agree on this. */
	ien = wildcat_read32(pWc, WC_ITC_INT_ENABLE);
	if (ien & both)
		wildcat_write32(pWc, WC_ITC_INT_ENABLE, ien & ~both);
	else
		ien = 0;

	wildcat_write32(pWc, WC_ITC_INT_PENDING, both);

	while (!(wildcat_read32(pWc, WC_ITC_INT_PENDING) & mine))
		if (--spins <= 0) {
			xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
				   "head %d: vblank wait timed out\n", head);
			break;
		}

	if (ien)
		wildcat_write32(pWc, WC_ITC_INT_ENABLE, ien);
}

/* ------------------------------------------------------------------------- */

static void
wildcat_program_pll(ScrnInfoPtr pScrn, int head, uint32_t dot_khz, Bool digital)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[head];
	uint32_t gate = pWc->chipOff + base + WC_CLKGATE;
	WildcatPLLSetting s;
	uint32_t target = dot_khz;
	uint32_t clkid, sel, v;
	Bool x2 = FALSE;
	int spins;

	/* Head 0 drives PLL1; head 1 takes PLL0 divider set D.  PLL0 is
	 * chip-wide, so giving both heads set D makes them fight. */
	clkid = head ? WC_CLKID_PLL0 : WC_CLKID_PLL1;

	/* Digital outputs run the PLL at 2x and divide in the output mux. */
	if (digital || (pWc->family == WC_FAMILY_U21 && pWc->dualDie)) {
		x2 = TRUE;
		target = dot_khz * 2;
	}

	if (!WildcatPLLSolve(target, &s)) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
			   "head %d: no PLL solution for %u kHz\n", head, target);
		return;
	}

	xf86DrvMsg(pScrn->scrnIndex, X_INFO,
		   "head %d: PLL%d %u kHz requested, %u kHz actual "
		   "(M=%u N=%u P=%u%s)\n",
		   head, clkid - WC_CLKID_PLL0, target, s.out_khz,
		   s.m, s.n, s.p, x2 ? ", /2 in mux" : "");

	/* Gate the dot clock while the PLL is retuned. */
	wildcat_video_write(pWc, base, WC_CLKGATE, WC_CLKGATE_HEAD(head));
	(void)wildcat_video_read(pWc, base, WC_CLKGATE);

	if (clkid == WC_CLKID_PLL0) {
		wildcat_video_write(pWc, base, WC_PLL0SELECT,
				    WC_PLL0SEL_SET_D << WC_PLL0SEL_SET_SHIFT);
		v = wildcat_video_read(pWc, base, WC_PLL0CONTROL(0));
		wildcat_video_write(pWc, base, WC_PLL0CONTROL(0), v & ~7u);
		wildcat_video_write(pWc, base, WC_PLL0CONTROL(3),
				    WildcatPLLEncode(&s));
		wildcat_video_write(pWc, base, WC_PLL0CONTROL(0),
				    (v & 0xf80000f8) | s.refsel | WC_PLL_ENABLE);

		for (spins = WC_PLL_LOCK_SPINS; spins > 0; spins--)
			if (wildcat_video_read(pWc, base, WC_PLL0CONTROL(0)) &
			    WC_PLL_LOCKED)
				break;
		wildcat_video_and(pWc, base, WC_PLL0CONTROL(0), ~WC_PLL_RESET);
	} else {
		/* PLL1..3 sit at fixed addresses inside head 0's window
		 * regardless of which head they drive. */
		uint32_t reg = pWc->chipOff + WC_PLL_ABS(clkid);

		v = wildcat_read32(pWc, reg);
		wildcat_write32(pWc, reg, v & ~7u);
		wildcat_write32(pWc, reg,
				WildcatPLLEncode(&s) |
				(v & 0xf80000f8) | s.refsel | WC_PLL_ENABLE);

		for (spins = WC_PLL_LOCK_SPINS; spins > 0; spins--)
			if (wildcat_read32(pWc, reg) & WC_PLL_LOCKED)
				break;
		wildcat_write32(pWc, reg, wildcat_read32(pWc, reg) & ~WC_PLL_RESET);
	}

	if (spins <= 0)
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "head %d: PLL did not report lock\n", head);

	/* Point the head's dot-clock mux at the PLL we just programmed, then
	 * ungate.  Without this the head keeps whatever the BIOS selected. */
	sel = WC_PLL_SEL_NIBBLE(clkid) | (x2 ? WC_CLKSEL_DIV2 : 0);
	wildcat_video_and(pWc, base, WC_CLKCONTROL0, ~WC_CLKSEL_MASK(head));
	wildcat_video_or(pWc, base, WC_CLKCONTROL0, sel << WC_CLKSEL_SHIFT(head));
	wildcat_video_and(pWc, base, WC_CLKGATE, ~WC_CLKGATE_HEAD(head));
}

static void
wildcat_program_timing(ScrnInfoPtr pScrn, int head, DisplayModePtr mode)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[head];
	int hfront, hsyncend, hblankend, htotal;
	int vfront, vsyncend, vblankend, vtotal;

	/* Everything is counted from the end of active video. */
	hfront    = mode->CrtcHSyncStart - mode->CrtcHDisplay;
	hsyncend  = mode->CrtcHSyncEnd   - mode->CrtcHDisplay;
	hblankend = mode->CrtcHTotal     - mode->CrtcHDisplay;
	htotal    = mode->CrtcHTotal;

	vfront    = mode->CrtcVSyncStart - mode->CrtcVDisplay;
	vsyncend  = mode->CrtcVSyncEnd   - mode->CrtcVDisplay;
	vblankend = mode->CrtcVTotal     - mode->CrtcVDisplay;
	vtotal    = mode->CrtcVTotal;

	/* Only the U21/U22 parts have the short-front-porch erratum, and the
	 * fix preserves the sync width rather than stretching the frame. */
	if (pWc->family == WC_FAMILY_U21 && vfront <= 1) {
		vsyncend = vsyncend - vfront + WC_VFRONT_MIN;
		vfront = WC_VFRONT_MIN;
	}

	wildcat_video_write(pWc, base, WC_VIDEO_HSYNC,
			    WC_TIMING_PAIR(hfront, hsyncend));
	wildcat_video_write(pWc, base, WC_VIDEO_HSIZE,
			    WC_TIMING_PAIR(hblankend, htotal));
	wildcat_video_write(pWc, base, WC_VIDEO_VSYNC,
			    WC_TIMING_PAIR(vfront, vsyncend));
	wildcat_video_write(pWc, base, WC_VIDEO_VSIZE,
			    WC_TIMING_PAIR(vblankend, vtotal));
	wildcat_video_write(pWc, base, WC_VIDEO_INTERRUPTLINE, 0);

	/* Start the timing generator.  Plain write: this also clears the
	 * genlock field and every plane enable, which are restored at commit. */
	wildcat_video_write(pWc, base, WC_VIDEO_TIMING, WC_VTIMING_ENABLE);
}

static uint32_t
wildcat_pixel_size(int bpp)
{
	switch (bpp) {
	case 8:		return WC_VCTRL_PIXELSIZE_8;
	case 15:
	case 16:	return WC_VCTRL_PIXELSIZE_16;
	case 48:
	case 64:	return WC_VCTRL_PIXELSIZE_64;
	default:	return WC_VCTRL_PIXELSIZE_32;
	}
}

static uint32_t
wildcat_pixel_format(int depth, int bpp)
{
	switch (bpp) {
	case 8:		return 1;
	case 15:	return 0x12;
	case 16:	return 0x13;
	case 48:
	case 64:	return 0x16;
	default:	return 0x14;
	}
}

/* VideoMainStride is bytes per scanline / 16 -- not tiles across. */
static uint32_t
wildcat_main_stride(ScrnInfoPtr pScrn)
{
	int bpp_bytes = pScrn->bitsPerPixel / 8;

	return WC_TILES_ACROSS(pScrn->displayWidth) * bpp_bytes;
}

/*
 * Cut bypass region 0 to the current mode.  Region 0 is the window in which the
 * CPU aperture presents a plain linear framebuffer; outside it an access falls
 * through to the raw tiled surface and lands scrambled.  The firmware leaves the
 * window at its own console (end 0x300000 = 1024x768x4), so without this only
 * the first 3 MiB of the screen draws correctly.
 */
static void
wildcat_program_bypass(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t pitch = pScrn->displayWidth * (pScrn->bitsPerPixel / 8);
	uint32_t end = pitch * pScrn->virtualY;

	if (pScrn->bitsPerPixel != 32)
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "bypass de-tiling format is only known for 32 bpp\n");

	wildcat_write32(pWc, pWc->chipOff + WC_BYPASS_FORMAT(0), WC_BYPASS_FMT_8888);
	wildcat_write32(pWc, pWc->chipOff + WC_BYPASS_START(0), 0);
	wildcat_write32(pWc, pWc->chipOff + WC_BYPASS_END(0), end);
	wildcat_write32(pWc, pWc->chipOff + WC_BYPASS_WIDTH(0),
			WC_TILES_ACROSS(pScrn->displayWidth));

	xf86DrvMsg(pScrn->scrnIndex, X_INFO,
		   "bypass region 0: width %u tiles -> reads %u, end 0x%08x -> 0x%08x\n",
		   WC_TILES_ACROSS(pScrn->displayWidth),
		   wildcat_read32(pWc, pWc->chipOff + WC_BYPASS_WIDTH(0)), end,
		   wildcat_read32(pWc, pWc->chipOff + WC_BYPASS_END(0)));
}

static void
wildcat_program_planes(ScrnInfoPtr pScrn, int head, DisplayModePtr mode)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[head];
	uint32_t fmt, ctrl;
	int i;

	wildcat_video_write(pWc, base, WC_VIDEO_UNK038, 1);
	wildcat_video_write(pWc, base, WC_VIDEO_BACKGROUNDCOLOR,
			    WC_VIDEO_BACKGROUND_DEFAULT);

	/*
	 * Scanout is always tiled 16x4 and plane separated; there is no linear
	 * display layout.  The "Linear" bit is colour-bit extension, not memory
	 * layout, and every format code already carries it.  fb draws linearly
	 * and the bypass aperture converts -- see wildcat_program_bypass().
	 */
	fmt = wildcat_pixel_format(pScrn->depth, pScrn->bitsPerPixel) |
	      WC_VFMT_VENDOR_BIT10 | WC_VFMT_LINEAR;
	ctrl = wildcat_pixel_size(pScrn->bitsPerPixel);

	if (pWc->dualDie)
		ctrl |= WC_VCTRL_W20_NO_OVERLAY;

	/* All eight format slots get the same value: the slot is chosen per
	 * pixel through the WID buffer table, which we never initialise. */
	for (i = 0; i < 8; i++)
		wildcat_video_write(pWc, base, WC_VIDEO_MAINFORMAT(i), fmt);

	wildcat_video_write(pWc, base, WC_VIDEO_MAINCONTROL, ctrl);
	wildcat_video_write(pWc, base, WC_VIDEO_MAINREGIONSTART, 0);
	/* RegionEnd is exclusive -- no -1. */
	wildcat_video_write(pWc, base, WC_VIDEO_MAINREGIONEND,
			    WC_TIMING_PAIR(mode->CrtcHDisplay, mode->CrtcVDisplay));
	wildcat_video_write(pWc, base, WC_VIDEO_MAINSTRIDE,
			    wildcat_main_stride(pScrn));
	xf86DrvMsg(pScrn->scrnIndex, X_INFO,
		   "head %d: wrote stride %u -> reads %u; regionEnd 0x%08x -> 0x%08x\n",
		   head, wildcat_main_stride(pScrn),
		   wildcat_video_read(pWc, base, WC_VIDEO_MAINSTRIDE),
		   WC_TIMING_PAIR(mode->CrtcHDisplay, mode->CrtcVDisplay),
		   wildcat_video_read(pWc, base, WC_VIDEO_MAINREGIONEND));

	wildcat_video_and(pWc, base, WC_VIDEO_CONTROL, 0xffffcfdf);
	wildcat_video_or(pWc, base, WC_VIDEO_CONTROL, 0x20);

	wildcat_video_write(pWc, base, WC_VIDEO_MAINLUTCTRL, 0);
	wildcat_video_write(pWc, base, WC_VIDEO_CURSORLUTCTRL, 0);
	/* No overlay: the recipe writes 0 here.  A non-zero value routes the
	 * pixel through a LUT we never load, which corrupts the image. */
	wildcat_video_write(pWc, base, WC_VIDEO_LUTCONTROL, 0);
	wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYLUTCTRL, 0);
	wildcat_video_write(pWc, base, WC_VIDEO_UNK010, 0xff);
	wildcat_video_write(pWc, base, WC_VIDEO_TIMING, 0);
}

/*
 * The output path runs after the CRTC is already live.  The transmitter is
 * configured over I2C first, then the GPU is told to emit on the digital port.
 */
static void
wildcat_program_output(ScrnInfoPtr pScrn, int head, DisplayModePtr mode,
		       Bool digital)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[head];
	uint32_t dc0, field, pc, keep;
	int shift = head ? 16 : 0;
	Bool dual_link = FALSE;

	(void)wildcat_video_read(pWc, base, WC_VIDEO_DIGITALCONTROL0);
	keep = wildcat_video_read(pWc, base, WC_VIDEO_DIGITALCONTROL1);
	pc = wildcat_video_read(pWc, base, WC_VIDEO_PORTCONTROL);

	if (digital) {
		uint32_t drive = 0;

		WildcatTMDSSet(pScrn, head, mode, &dual_link, &drive);

		if (drive)
			keep = (keep & 0x84000000) |
			       ((drive & 0xf) << 22) | ((drive & 0xf) << 27);
		wildcat_video_write(pWc, base, WC_VIDEO_DIGITALCONTROL1, keep);

		dc0 = WC_DP_STROBE |
		      (dual_link ? WC_DP_MODE_DOUBLE : WC_DP_MODE_SINGLE) |
		      ((mode->Flags & V_PHSYNC) ? WC_DP_HSYNC_ACTIVE_HIGH : 0) |
		      ((mode->Flags & V_PVSYNC) ? WC_DP_VSYNC_ACTIVE_HIGH : 0);

		field = dual_link ? WC_PORT_DIGITAL_DUAL(head)
				  : WC_PORT_DIGITAL_SINGLE(head);
	} else {
		dc0 = WC_DP_OFF;
		field = WC_PORT_ANALOG(head);
	}

	pc = (pc & ~(WC_PORT_FIELD_MASK << shift)) | (field << shift);

	wildcat_video_write(pWc, base, WC_VIDEO_DIGITALCONTROL0, dc0);
	/* Analog: leave VideoDigitalControl1 alone -- its low bits carry the
	 * firmware/ROM analog output configuration we do not yet parse. */
	wildcat_video_write(pWc, base, WC_VIDEO_PORTCONTROL, pc);

	/* DAC: digital heads park both syncs low, analog heads run them with
	 * the mode's polarity. */
	if (digital) {
		wildcat_video_write(pWc, base, WC_VIDEO_DACCONTROL,
				    (WC_SYNC_LOW << WC_DAC_HSYNC_SHIFT) |
				    (WC_SYNC_LOW << WC_DAC_VSYNC_SHIFT));
	} else {
		uint32_t pol = ((mode->Flags & V_PHSYNC) ? WC_DAC_HPOL : 0) |
			       ((mode->Flags & V_PVSYNC) ? WC_DAC_VPOL : 0);

		wildcat_video_and(pWc, base, WC_VIDEO_DACCONTROL, ~WC_DAC_SYNC_MASK);
		wildcat_video_or(pWc, base, WC_VIDEO_DACCONTROL, pol);
	}
}

void
WildcatSetStartAddress(ScrnInfoPtr pScrn, int head, uint32_t byte_offset)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[head];
	uint32_t units;

	/* Addresses are offsets into BAR2 in 64-byte units, and BAR2 opens with
	 * a 128 KiB pad that the framebuffer sits behind. */
	units = byte_offset >> WC_CBUF_ADDR_SHIFT;

	wildcat_video_write(pWc, base, WC_VIDEO_MAINFLADDRESS, units);
	wildcat_video_write(pWc, base, WC_VIDEO_MAINBLADDRESS, units);
	wildcat_video_commit(pWc, base, WC_VUPD_MAIN_REG | WC_VUPD_MAIN_BUF);
}

static Bool
wildcat_set_mode_unit(ScrnInfoPtr pScrn, int head, DisplayModePtr mode)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[head];
	Bool digital = pWc->headDigital[head];
	uint32_t saved_ien;

	/* 1. quiesce */
	saved_ien = wildcat_read32(pWc, pWc->chipOff + WC_ITC_INT_ENABLE);
	wildcat_write32(pWc, pWc->chipOff + WC_ITC_INT_ENABLE, 0);

	/* 2. take the head from the VGA core */
	WildcatVGACoreEnable(pScrn, head, FALSE);

	/* 3. release the video block from reset, blank the DAC, stop the VTG */
	wildcat_video_write(pWc, base, WC_VIDEO_RESET, 0);
	wildcat_video_and(pWc, base, WC_VIDEO_DACCONTROL,
			  ~(WC_DAC_POWER | WC_DAC_BLANK_RED |
			    WC_DAC_BLANK_GREEN | WC_DAC_BLANK_BLUE));
	wildcat_video_and(pWc, base, WC_VIDEO_TIMING,
			  ~(WC_VTIMING_ENABLE | WC_VTIMING_MAIN |
			    WC_VTIMING_OVERLAY | WC_VTIMING_CURSOR |
			    WC_VTIMING_WID));
	wildcat_video_or(pWc, base, WC_VIDEO_UPDATE,
			 WC_VUPD_MAIN_REG | WC_VUPD_OVERLAY_REG |
			 WC_VUPD_CURSOR_REG | WC_VUPD_WID_REG);

	/*
	 * 4. dot clock.  This must precede the plane registers: taking the head
	 * from the VGA core leaves its video block without a clock, and while
	 * that is true its registers read back 0xDEADBAD0 and writes are
	 * dropped.  Programming the PLL ungates the clock and makes the block
	 * responsive again.
	 */
	wildcat_program_pll(pScrn, head, mode->Clock, digital);

	/* 5. planes, and the CPU aperture that feeds them */
	wildcat_program_planes(pScrn, head, mode);
	wildcat_program_bypass(pScrn);

	/* 6. timing, and start the generator */
	wildcat_program_timing(pScrn, head, mode);

	/* 7. settle, then one vblank before the planes are committed */
	wildcat_stall(pWc, 100);
	wildcat_wait_vblank(pScrn, head);

	/* 8. enable the main plane and latch */
	wildcat_video_or(pWc, base, WC_VIDEO_TIMING, WC_VTIMING_MAIN);
	wildcat_video_commit(pWc, base, WC_VUPD_MAIN_REG);

	/* 9. output path */
	wildcat_program_output(pScrn, head, mode, digital);

	/* 10. scanout address */
	WildcatSetStartAddress(pScrn, head, 0);

	wildcat_write32(pWc, pWc->chipOff + WC_ITC_INT_ENABLE, saved_ien);
	return TRUE;
}

/* Read back the display path after a mode set, for bring-up diagnosis. */
void
WildcatDumpHead(ScrnInfoPtr pScrn, int head)
{
	static const struct { uint32_t off; const char *name; } regs[] = {
		{ WC_VIDEO_CONTROL,		"VideoControl" },
		{ WC_VIDEO_TIMING,		"VideoTiming" },
		{ WC_VIDEO_HSYNC,		"VideoHSync" },
		{ WC_VIDEO_HSIZE,		"VideoHSize" },
		{ WC_VIDEO_VSYNC,		"VideoVSync" },
		{ WC_VIDEO_VSIZE,		"VideoVSize" },
		{ WC_VIDEO_MAINCONTROL,		"VideoMainControl" },
		{ WC_VIDEO_MAINSTRIDE,		"VideoMainStride" },
		{ WC_VIDEO_MAINFLADDRESS,	"VideoMainFLAddress" },
		{ WC_VIDEO_MAINFORMAT(0),	"VideoMainFormat0" },
		{ WC_VIDEO_MAINREGIONEND,	"VideoMainRegionEnd" },
		{ WC_VIDEO_DACCONTROL,		"VideoDACControl" },
		{ WC_VIDEO_DIGITALCONTROL0,	"VideoDigitalControl0" },
		{ WC_VIDEO_DIGITALCONTROL1,	"VideoDigitalControl1" },
		{ WC_VIDEO_PORTCONTROL,		"VideoPortControl" },
		{ WC_VIDEO_LUTCONTROL,		"VideoLUTControl" },
		{ WC_VIDEO_UPDATE,		"VideoUpdate" },
		{ WC_CLKCONTROL0,		"ClkControl0" },
		{ WC_PLL0SELECT,		"PLL0Select" },
		{ WC_PLL0CONTROL(0),		"PLL0ControlA" },
		{ WC_PLL0CONTROL(3),		"PLL0ControlD" },
	};
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[head];
	unsigned i;

	for (i = 0; i < sizeof(regs) / sizeof(regs[0]); i++)
		xf86DrvMsg(pScrn->scrnIndex, X_INFO, "  head%d %-22s 0x%08x\n",
			   head, regs[i].name,
			   wildcat_video_read(pWc, base, regs[i].off));

	xf86DrvMsg(pScrn->scrnIndex, X_INFO, "  head%d %-22s 0x%08x\n", head,
		   "PLL1Control(abs)", wildcat_read32(pWc, WC_PLL_ABS(WC_CLKID_PLL1)));
}

/*
 * On a dual-die board the same mode is programmed into both dies; the slave's
 * pixels reach the connector over the merge bus.  chipOff selects the die.
 */
Bool
WildcatSetModeNative(ScrnInfoPtr pScrn, int head, DisplayModePtr mode)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	Bool ok;

	if (head < 0 || head >= pWc->nHeads)
		return FALSE;

	pWc->chipOff = 0;
	ok = wildcat_set_mode_unit(pScrn, head, mode);

	if (ok && pWc->dualDie) {
		pWc->chipOff = WC_UNIT_STRIDE;
		ok = wildcat_set_mode_unit(pScrn, head, mode);
		pWc->chipOff = 0;
	}

	return ok;
}

/*
 * DPMS drives the documented 2-bit sync override fields: 0 = Run, 2 = force
 * low.  Analog heads use VideoDACControl, digital heads VideoDigitalControl0.
 */
void
WildcatDPMSHead(ScrnInfoPtr pScrn, int head, int mode)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[head];
	uint32_t hs = WC_SYNC_RUN, vs = WC_SYNC_RUN, v;

	switch (mode) {
	case DPMSModeStandby:	hs = WC_SYNC_LOW; break;
	case DPMSModeSuspend:	vs = WC_SYNC_LOW; break;
	case DPMSModeOff:	hs = vs = WC_SYNC_LOW; break;
	default:		break;
	}

	if (pWc->headDigital[head]) {
		v = wildcat_video_read(pWc, base, WC_VIDEO_DIGITALCONTROL0);
		v &= ~((3u << WC_DP_HSYNC_SHIFT) | (3u << WC_DP_VSYNC_SHIFT));
		v |= (hs << WC_DP_HSYNC_SHIFT) | (vs << WC_DP_VSYNC_SHIFT);
		wildcat_video_write(pWc, base, WC_VIDEO_DIGITALCONTROL0, v);
	} else {
		v = wildcat_video_read(pWc, base, WC_VIDEO_DACCONTROL);
		v &= ~WC_DAC_SYNC_MASK;
		v |= (hs << WC_DAC_HSYNC_SHIFT) | (vs << WC_DAC_VSYNC_SHIFT);
		wildcat_video_write(pWc, base, WC_VIDEO_DACCONTROL, v);
	}
}

/*
 * Two 256-entry LUTs per head.  The CPU bank select is bit 16 of
 * VideoLUTWriteAddress -- writing it to VideoLUTControl instead clobbers both
 * LUTs' mode/width configuration and leaves bank 1 unloaded.
 */
void
WildcatLoadPalette(ScrnInfoPtr pScrn, int head, int numColors, int *indices,
		   LOCO *colors, VisualPtr pVisual)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[head];
	int bank, i;

	/* No overlay: the recipe writes 0 here.  A non-zero value routes the
	 * pixel through a LUT we never load, which corrupts the image. */
	wildcat_video_write(pWc, base, WC_VIDEO_LUTCONTROL, 0);

	for (bank = 0; bank < 2; bank++)
		for (i = 0; i < numColors; i++) {
			int idx = indices[i];

			wildcat_video_write(pWc, base, WC_VIDEO_LUTWRITEADDRESS,
					    idx | (bank ? WC_VLUT_ADDR_BANK1 : 0));
			wildcat_video_write(pWc, base, WC_VIDEO_LUTDATA,
					    ((colors[idx].red   & 0xff) << 2) |
					    ((colors[idx].green & 0xff) << 12) |
					    ((colors[idx].blue  & 0xff) << 22));
		}
}

void
WildcatSaveHead(ScrnInfoPtr pScrn, int head)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[head];
	WildcatHeadState *s = &wildcat_saved[head];

	s->control       = wildcat_video_read(pWc, base, WC_VIDEO_CONTROL);
	s->maincontrol   = wildcat_video_read(pWc, base, WC_VIDEO_MAINCONTROL);
	s->mainstride    = wildcat_video_read(pWc, base, WC_VIDEO_MAINSTRIDE);
	s->mainfl        = wildcat_video_read(pWc, base, WC_VIDEO_MAINFLADDRESS);
	s->mainformat0   = wildcat_video_read(pWc, base, WC_VIDEO_MAINFORMAT(0));
	s->mainregionend = wildcat_video_read(pWc, base, WC_VIDEO_MAINREGIONEND);
	s->timing        = wildcat_video_read(pWc, base, WC_VIDEO_TIMING);
	s->hsync         = wildcat_video_read(pWc, base, WC_VIDEO_HSYNC);
	s->hsize         = wildcat_video_read(pWc, base, WC_VIDEO_HSIZE);
	s->vsync         = wildcat_video_read(pWc, base, WC_VIDEO_VSYNC);
	s->vsize         = wildcat_video_read(pWc, base, WC_VIDEO_VSIZE);
	s->pll           = wildcat_video_read(pWc, base, WC_PLL0CONTROL(3));
	s->pllselect     = wildcat_video_read(pWc, base, WC_PLL0SELECT);
	s->clkctrl0      = wildcat_video_read(pWc, base, WC_CLKCONTROL0);
	s->dac           = wildcat_video_read(pWc, base, WC_VIDEO_DACCONTROL);
	s->digital0      = wildcat_video_read(pWc, base, WC_VIDEO_DIGITALCONTROL0);
	s->digital1      = wildcat_video_read(pWc, base, WC_VIDEO_DIGITALCONTROL1);
	s->portcontrol   = wildcat_video_read(pWc, base, WC_VIDEO_PORTCONTROL);
	s->lutcontrol    = wildcat_video_read(pWc, base, WC_VIDEO_LUTCONTROL);
}

/*
 * Restore, then hand the head back to the VGA core so the text console works.
 * Registers first, VGA last -- the other order gives the core a head that is
 * still running our timing.
 */
void
WildcatRestoreHead(ScrnInfoPtr pScrn, int head)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[head];
	WildcatHeadState *s = &wildcat_saved[head];

	wildcat_video_write(pWc, base, WC_VIDEO_TIMING, 0);

	wildcat_video_write(pWc, base, WC_PLL0SELECT, s->pllselect);
	wildcat_video_write(pWc, base, WC_PLL0CONTROL(3), s->pll);
	wildcat_video_write(pWc, base, WC_CLKCONTROL0, s->clkctrl0);
	wildcat_video_write(pWc, base, WC_VIDEO_HSYNC, s->hsync);
	wildcat_video_write(pWc, base, WC_VIDEO_HSIZE, s->hsize);
	wildcat_video_write(pWc, base, WC_VIDEO_VSYNC, s->vsync);
	wildcat_video_write(pWc, base, WC_VIDEO_VSIZE, s->vsize);
	wildcat_video_write(pWc, base, WC_VIDEO_MAINFORMAT(0), s->mainformat0);
	wildcat_video_write(pWc, base, WC_VIDEO_MAINREGIONEND, s->mainregionend);
	wildcat_video_write(pWc, base, WC_VIDEO_MAINSTRIDE, s->mainstride);
	wildcat_video_write(pWc, base, WC_VIDEO_MAINFLADDRESS, s->mainfl);
	wildcat_video_write(pWc, base, WC_VIDEO_MAINCONTROL, s->maincontrol);
	wildcat_video_write(pWc, base, WC_VIDEO_LUTCONTROL, s->lutcontrol);
	wildcat_video_write(pWc, base, WC_VIDEO_PORTCONTROL, s->portcontrol);
	wildcat_video_write(pWc, base, WC_VIDEO_DIGITALCONTROL1, s->digital1);
	wildcat_video_write(pWc, base, WC_VIDEO_DIGITALCONTROL0, s->digital0);
	wildcat_video_write(pWc, base, WC_VIDEO_DACCONTROL, s->dac);
	wildcat_video_write(pWc, base, WC_VIDEO_CONTROL, s->control);
	wildcat_video_write(pWc, base, WC_VIDEO_TIMING, s->timing);

	wildcat_video_commit(pWc, base, WC_VUPD_MAIN_REG | WC_VUPD_MAIN_BUF);

	WildcatVGACoreEnable(pScrn, head, TRUE);
}
