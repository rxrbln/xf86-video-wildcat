/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm RandR 1.2 CRTC and output objects.
 *
 * One CRTC and one output per video head.  A single-VPU board has two heads; a
 * dual-VPU board (Realizm 800) repeats the whole sub-region map per unit and so
 * has four.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#include "wildcat.h"
#include "xf86Crtc.h"
#include "xf86DDC.h"

typedef struct {
	int	head;
} WildcatCrtcPrivate;

typedef struct {
	int		head;
	xf86MonPtr	mon;	/* cached between detect() and get_modes() */
} WildcatOutputPrivate;

/* --- CRTC ------------------------------------------------------------------- */

static void
wildcat_crtc_dpms(xf86CrtcPtr crtc, int mode)
{
	WildcatCrtcPrivate *priv = crtc->driver_private;

	WildcatDPMSHead(crtc->scrn, priv->head, mode);
}

static Bool
wildcat_crtc_lock(xf86CrtcPtr crtc)
{
	return FALSE;
}

static Bool
wildcat_crtc_mode_fixup(xf86CrtcPtr crtc, DisplayModePtr mode,
			DisplayModePtr adjusted_mode)
{
	return TRUE;
}

static void
wildcat_crtc_prepare(xf86CrtcPtr crtc)
{
	WildcatCrtcPrivate *priv = crtc->driver_private;

	WildcatDPMSHead(crtc->scrn, priv->head, DPMSModeOff);
}

/*
 * The scanout surface is linear, so panning is plain arithmetic.  The address
 * register takes 64-byte units, so the origin has to land on that boundary --
 * 16 pixels at 32 bpp.
 */
static uint32_t
wildcat_pan_offset(ScrnInfoPtr pScrn, int x, int y)
{
	int bpp_bytes = pScrn->bitsPerPixel / 8;

	return (uint32_t)y * pScrn->displayWidth * bpp_bytes + (uint32_t)x * bpp_bytes;
}

static void
wildcat_crtc_mode_set(xf86CrtcPtr crtc, DisplayModePtr mode,
		      DisplayModePtr adjusted_mode, int x, int y)
{
	WildcatCrtcPrivate *priv = crtc->driver_private;
	ScrnInfoPtr pScrn = crtc->scrn;

	WildcatSetModeNative(pScrn, priv->head, adjusted_mode);
	WildcatSetStartAddress(pScrn, priv->head,
			       wildcat_pan_offset(pScrn, x, y));
	WildcatDumpHead(pScrn, priv->head);
}

static void
wildcat_crtc_commit(xf86CrtcPtr crtc)
{
	WildcatCrtcPrivate *priv = crtc->driver_private;

	WildcatDPMSHead(crtc->scrn, priv->head, DPMSModeOn);
}

static void
wildcat_crtc_gamma_set(xf86CrtcPtr crtc, CARD16 *red, CARD16 *green,
		       CARD16 *blue, int size)
{
	WildcatCrtcPrivate *priv = crtc->driver_private;
	ScrnInfoPtr pScrn = crtc->scrn;
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[priv->head];
	int bank, i;

	if (size > 256)
		size = 256;

	for (bank = 0; bank < 2; bank++) {
		wildcat_video_write(pWc, base, WC_VIDEO_LUTCONTROL,
				    bank ? WC_VLUT_CPU_BANK1 : 0);
		for (i = 0; i < size; i++) {
			wildcat_video_write(pWc, base, WC_VIDEO_LUTWRITEADDRESS, i);
			wildcat_video_write(pWc, base, WC_VIDEO_LUTDATA,
					    ((red[i]   >> 6) & 0x3ff) |
					    (((green[i] >> 6) & 0x3ff) << 10) |
					    (((blue[i]  >> 6) & 0x3ff) << 20));
		}
	}
}

static void
wildcat_crtc_destroy(xf86CrtcPtr crtc)
{
	free(crtc->driver_private);
}

static const xf86CrtcFuncsRec wildcat_crtc_funcs = {
	.dpms		= wildcat_crtc_dpms,
	.lock		= wildcat_crtc_lock,
	.mode_fixup	= wildcat_crtc_mode_fixup,
	.prepare	= wildcat_crtc_prepare,
	.mode_set	= wildcat_crtc_mode_set,
	.commit		= wildcat_crtc_commit,
	.gamma_set	= wildcat_crtc_gamma_set,
	.destroy	= wildcat_crtc_destroy,
};

/* --- output ----------------------------------------------------------------- */

static void
wildcat_output_dpms(xf86OutputPtr output, int mode)
{
	WildcatOutputPrivate *priv = output->driver_private;

	WildcatDPMSHead(output->scrn, priv->head, mode);
}

static int
wildcat_output_mode_valid(xf86OutputPtr output, DisplayModePtr mode)
{
	if (mode->HDisplay > WC_COORD_MAX || mode->VDisplay > WC_COORD_MAX)
		return MODE_BAD;
	if (mode->Flags & V_INTERLACE)
		return MODE_NO_INTERLACE;
	return MODE_OK;
}

static Bool
wildcat_output_mode_fixup(xf86OutputPtr output, DisplayModePtr mode,
			  DisplayModePtr adjusted_mode)
{
	return TRUE;
}

static void
wildcat_output_prepare_off(xf86OutputPtr output)
{
	WildcatOutputPrivate *priv = output->driver_private;

	/* Power the transmitter down before the CRTC timing changes under it. */
	WildcatTMDSSet(output->scrn, priv->head, NULL, NULL, NULL);
}

/*
 * The transmitter is programmed from inside the mode set, after the CRTC is
 * already running -- so there is nothing to do here.
 */
static void
wildcat_output_mode_set(xf86OutputPtr output, DisplayModePtr mode,
			DisplayModePtr adjusted_mode)
{
}

static void
wildcat_output_commit(xf86OutputPtr output)
{
}

/*
 * A head is connected if EDID comes back on its DDC bus.  Fall back to asking
 * whether a DVI transmitter answered on the board bus, which at least
 * distinguishes a populated connector from an absent one.
 */
/*
 * There is no analog load sensing on this hardware -- VideoDACControl is
 * write-only in every vendor path -- so detection is DDC, with a transmitter
 * probe as a weak fallback for a digital monitor that will not talk DDC.
 *
 * The EDID is cached here so get_modes() does not re-read it, and so the
 * transmitter probe (which claims the shared board bus) runs at most once.
 */
static xf86OutputStatus
wildcat_output_detect(xf86OutputPtr output)
{
	WildcatOutputPrivate *priv = output->driver_private;
	ScrnInfoPtr pScrn = output->scrn;
	WildcatPtr pWc = WILDCATPTR(pScrn);

	free(priv->mon);
	priv->mon = WildcatDDCRead(pScrn, priv->head);

	if (priv->mon) {
		/*
		 * EDID digital-input bit decides the output path: a DVI-I
		 * connector carries both, and an analog monitor behind a
		 * DVI-to-VGA adapter still answers DDC.
		 */
		pWc->headDigital[priv->head] =
			priv->mon->features.input_type != 0;   /* already 0/1, not the raw byte */

		xf86DrvMsg(pScrn->scrnIndex, X_INFO,
			   "head %d: %s monitor, EDID serial %u\n",
			   priv->head,
			   pWc->headDigital[priv->head] ? "digital" : "analog",
			   (unsigned)priv->mon->vendor.serial);

		return XF86OutputStatusConnected;
	}

	/*
	 * No EDID.  The transmitter probe is NOT a presence test -- the parts
	 * are soldered on whether or not anything is plugged in, so treating it
	 * as one makes X build a spanning desktop across an empty connector.
	 *
	 * Head 0 falls back to "unknown" so the server can still come up on a
	 * display whose DDC we cannot read (powered down, or a cable with no
	 * DDC pins); head 1 needs real EDID before it is used.
	 */
	if (priv->head == 0) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "head 0: no EDID, assuming a monitor with default modes\n");
		pWc->headDigital[0] = WildcatTMDSPresent(pScrn, 0);
		return XF86OutputStatusUnknown;
	}

	return XF86OutputStatusDisconnected;
}

static DisplayModePtr
wildcat_output_get_modes(xf86OutputPtr output)
{
	WildcatOutputPrivate *priv = output->driver_private;

	if (!priv->mon)
		priv->mon = WildcatDDCRead(output->scrn, priv->head);

	xf86OutputSetEDID(output, priv->mon);
	priv->mon = NULL;	/* the server owns it now */

	if (!output->MonInfo)
		return xf86GetDefaultModes();

	return xf86OutputGetEDIDModes(output);
}

static void
wildcat_output_destroy(xf86OutputPtr output)
{
	free(output->driver_private);
}

static const xf86OutputFuncsRec wildcat_output_funcs = {
	.dpms		= wildcat_output_dpms,
	.mode_valid	= wildcat_output_mode_valid,
	.mode_fixup	= wildcat_output_mode_fixup,
	.prepare	= wildcat_output_prepare_off,
	.mode_set	= wildcat_output_mode_set,
	.commit		= wildcat_output_commit,
	.detect		= wildcat_output_detect,
	.get_modes	= wildcat_output_get_modes,
	.destroy	= wildcat_output_destroy,
};

/* --- screen resize ---------------------------------------------------------- */

/*
 * RandR resize.  Updating pScrn alone is not enough -- the screen pixmap has to
 * be re-headed at the new geometry, or the next drawing operation dereferences
 * stale geometry and crashes.
 */
static Bool
wildcat_resize(ScrnInfoPtr pScrn, int width, int height)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	ScreenPtr pScreen = xf86ScrnToScreen(pScrn);
	int bpp_bytes = pScrn->bitsPerPixel / 8;
	PixmapPtr pPixmap;
	uint32_t need, limit;

	if (width == pScrn->virtualX && height == pScrn->virtualY)
		return TRUE;

	/* Everything from the cursor surface upward is reserved. */
	limit = pWc->cursorOffset ? pWc->cursorOffset : pWc->ringOffset;
	need = WC_TILES_ACROSS(width) * bpp_bytes * WC_TILE_BYTES *
	       ((height + WC_TILE_HEIGHT - 1) / WC_TILE_HEIGHT);
	if (need > limit) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "resize to %dx%d needs %u KiB, only %u KiB free\n",
			   width, height, need >> 10, limit >> 10);
		return FALSE;
	}

	pScrn->virtualX = width;
	pScrn->virtualY = height;
	pScrn->displayWidth = width;
	pWc->fbOffscreenStart = need;

	pPixmap = pScreen->GetScreenPixmap(pScreen);
	if (!pPixmap)
		return FALSE;

	if (!pScreen->ModifyPixmapHeader(pPixmap, width, height, -1, -1,
					 width * bpp_bytes,
					 pWc->fbBase))
		return FALSE;

	return TRUE;
}

static const xf86CrtcConfigFuncsRec wildcat_crtc_config_funcs = {
	.resize = wildcat_resize,
};

Bool
WildcatCrtcInit(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	int i;

	xf86DrvMsg(pScrn->scrnIndex, X_INFO, "CrtcInit: nHeads=%d base0=0x%x base1=0x%x\n",
		   pWc->nHeads, pWc->headBase[0], pWc->headBase[1]);
	xf86CrtcConfigInit(pScrn, &wildcat_crtc_config_funcs);
	xf86CrtcSetSizeRange(pScrn, 320, 200, WC_COORD_MAX, WC_COORD_MAX);

	for (i = 0; i < pWc->nHeads; i++) {
		WildcatCrtcPrivate *cpriv;
		WildcatOutputPrivate *opriv;
		xf86CrtcPtr crtc;
		xf86OutputPtr output;
		char name[32];

		crtc = xf86CrtcCreate(pScrn, &wildcat_crtc_funcs);
		if (!crtc)
			return FALSE;
		cpriv = calloc(1, sizeof(*cpriv));
		if (!cpriv)
			return FALSE;
		cpriv->head = i;
		crtc->driver_private = cpriv;

		snprintf(name, sizeof(name), "DVI-%d", i);
		output = xf86OutputCreate(pScrn, &wildcat_output_funcs, name);
		if (!output)
			return FALSE;
		opriv = calloc(1, sizeof(*opriv));
		if (!opriv)
			return FALSE;
		opriv->head = i;
		output->driver_private = opriv;
		output->possible_crtcs = 1 << i;
		/* Both heads can show the same CRTC. */
		output->possible_clones = (1 << pWc->nHeads) - 1;
		output->interlaceAllowed = FALSE;
		output->doubleScanAllowed = FALSE;
	}

	xf86DrvMsg(pScrn->scrnIndex, X_INFO, "CrtcInit: created %d crtc/output pairs\n", i);
	xf86InitialConfiguration(pScrn, TRUE);
	return TRUE;
}
