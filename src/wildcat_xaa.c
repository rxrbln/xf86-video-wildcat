/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm XAA acceleration.
 *
 * XAA was removed from Xorg 1.13, so this whole backend is conditional on the
 * server still shipping <xaa.h>.
 *
 * As with EXA, every operation is RenderRectangle2DWide under a pixel program.
 * Note that the vendor DDX advertises XAAInfoRec.Flags = 0 and disables the
 * pixmap cache entirely -- we do not copy that; there is no hardware reason for
 * it.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "xorg-server.h"
#include "xf86.h"

#include "wildcat.h"

#ifdef HAVE_XAA_H

#include "xaa.h"
#include "xaarop.h"

static void
wildcat_set_screen_dst(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);

	WildcatSetDestination(pScrn, 0, pScrn->displayWidth,
			      pScrn->bitsPerPixel / 8);
	pWc->bpp_bytes = pScrn->bitsPerPixel / 8;
}

static void
wildcat_set_rop(ScrnInfoPtr pScrn, int rop, unsigned int planemask, uint32_t fg)
{
	uint32_t *p = WildcatRingSpace(pScrn, 8);

	*p++ = WC_HDR1(WC_TAG_PIXELGLOBAL0, 1);
	*p++ = fg;
	*p++ = WC_HDR1(WC_TAG_PIXELGLOBAL1, 1);
	*p++ = planemask;
	*p++ = WC_HDR1(WC_TAG_PIXELMODE0, 1);
	*p++ = rop & 0xf;

	WildcatRingCommit(pScrn, p);
}

static void
WildcatXAASync(ScrnInfoPtr pScrn)
{
	WildcatRingSync(pScrn);
}

static void
WildcatSetupForSolidFill(ScrnInfoPtr pScrn, int color, int rop,
			 unsigned int planemask)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);

	pWc->rop = rop;
	pWc->fgColor = color;
	pWc->planemask = planemask;

	wildcat_set_screen_dst(pScrn);
	wildcat_set_rop(pScrn, rop, planemask, color);
}

static void
WildcatSubsequentSolidFillRect(ScrnInfoPtr pScrn, int x, int y, int w, int h)
{
	uint32_t *p = WildcatRingSpace(pScrn, 3);

	*p++ = WC_HDR1(WC_TAG_RENDERRECT2DWIDE, 2);
	*p++ = WC_RECT_D0(w, h, WC_RECT_DIR_DEFAULT);
	*p++ = WC_RECT_D1(x, y);

	WildcatRingCommit(pScrn, p);
}

static void
WildcatSetupForScreenToScreenCopy(ScrnInfoPtr pScrn, int xdir, int ydir,
				  int rop, unsigned int planemask,
				  int transparency_color)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t *p;

	pWc->rop = rop;
	pWc->planemask = planemask;

	wildcat_set_screen_dst(pScrn);
	wildcat_set_rop(pScrn, rop, planemask, 0);

	p = WildcatRingSpace(pScrn, 4);
	*p++ = WC_HDR1(WC_TAG_TEXTUREOBJECTBASEADDR, 1);
	*p++ = 0;
	*p++ = WC_HDR1(WC_TAG_BINDTEXTUREOBJECT, 1);
	*p++ = 0;
	WildcatRingCommit(pScrn, p);
}

/*
 * XAA passes xdir/ydir per operation, but overlap direction is a per-rectangle
 * property -- the vendor recomputes it here and ignores the arguments, which is
 * the correct behaviour.
 */
static void
WildcatSubsequentScreenToScreenCopy(ScrnInfoPtr pScrn, int x1, int y1,
				    int x2, int y2, int w, int h)
{
	uint32_t dir = WC_RECT_DIR_DEFAULT;
	union { float f; uint32_t u; } fx, fy;
	Bool narrow;
	uint32_t *p;

	if (x1 < x2)
		dir &= ~WC_RECT_XINC;
	if (y1 < y2)
		dir &= ~WC_RECT_YINC;

	narrow = (abs(x1 - x2) <= WC_OVERLAP_NARROW_X) &&
		 (abs(y1 - y2) <= WC_OVERLAP_NARROW_Y);

	fx.f = (float)(x1 - x2);
	fy.f = (float)(y1 - y2);

	p = WildcatRingSpace(pScrn, 12);

	if (narrow) {
		*p++ = WC_HDR1(WC_TAG_CACHECONTROL, 1);
		*p++ = WC_CACHE_OVERLAP_BEGIN;
	}

	*p++ = WC_HDR1(WC_TAG_PLANEORIGIN2D0, 2);
	*p++ = fx.u;
	*p++ = fy.u;
	*p++ = WC_HDR1(WC_TAG_RENDERRECT2DWIDE, 2);
	*p++ = WC_RECT_D0(w, h, dir);
	*p++ = WC_RECT_D1(x2, y2);

	if (narrow) {
		*p++ = WC_HDR1(WC_TAG_CACHECONTROL, 1);
		*p++ = WC_CACHE_OVERLAP_END;
	}

	WildcatRingCommit(pScrn, p);
}

static void
WildcatXAASetClippingRectangle(ScrnInfoPtr pScrn, int x1, int y1, int x2, int y2)
{
	WildcatSetClip(pScrn, x1, y1, x2, y2);
}

static void
WildcatXAADisableClipping(ScrnInfoPtr pScrn)
{
	WildcatDisableClip(pScrn);
}

Bool
WildcatXAAInit(ScreenPtr pScreen)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	WildcatPtr pWc = WILDCATPTR(pScrn);
	XAAInfoRecPtr xaa;

	xaa = XAACreateInfoRec();
	if (!xaa)
		return FALSE;

	/* No LINEAR_FRAMEBUFFER: no engine surface on this chip is linear. */
	xaa->Flags = 0;
	xaa->Sync = WildcatXAASync;

	xaa->SetupForSolidFill = WildcatSetupForSolidFill;
	xaa->SubsequentSolidFillRect = WildcatSubsequentSolidFillRect;
	xaa->SolidFillFlags = NO_PLANEMASK;

	xaa->SetupForScreenToScreenCopy = WildcatSetupForScreenToScreenCopy;
	xaa->SubsequentScreenToScreenCopy = WildcatSubsequentScreenToScreenCopy;
	xaa->ScreenToScreenCopyFlags = NO_PLANEMASK;

	xaa->SetClippingRectangle = WildcatXAASetClippingRectangle;
	xaa->DisableClipping = WildcatXAADisableClipping;
	xaa->ClippingFlags = HARDWARE_CLIP_SOLID_FILL |
			     HARDWARE_CLIP_SCREEN_TO_SCREEN_COPY;

	if (!XAAInit(pScreen, xaa)) {
		XAADestroyInfoRec(xaa);
		return FALSE;
	}

	pWc->xaa = xaa;
	return TRUE;
}

#else /* !HAVE_XAA_H */

Bool
WildcatXAAInit(ScreenPtr pScreen)
{
	xf86DrvMsg(xf86ScreenToScrn(pScreen)->scrnIndex, X_WARNING,
		   "XAA support not built: this server has no xaa.h\n");
	return FALSE;
}

#endif /* HAVE_XAA_H */
