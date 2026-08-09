/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm EXA acceleration.
 *
 * Everything reduces to RenderRectangle2DWide with a different pixel program
 * bound underneath -- there is no blend unit and no ROP register on this chip,
 * so the raster op is microcode.  Solid and Copy use the vendor's prebuilt ROP
 * program tables; Composite needs the fragment unit and is not wired up yet.
 *
 * Pixmaps are always tiled and the pitch identity has no slack, so the driver
 * lays them out itself via EXA_HANDLES_PIXMAPS.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#include "wildcat.h"
#include "exa.h"

/* exaGetPixmapOffset() is relative to exa->memoryBase, which is fbBase. */
static uint32_t
wildcat_tile_addr(PixmapPtr pPix)
{
	return (uint32_t)exaGetPixmapOffset(pPix) >> WC_CBUF_ADDR_SHIFT;
}

static void
wildcat_bind_dst(ScrnInfoPtr pScrn, PixmapPtr pPix)
{
	WildcatSetDestination(pScrn, wildcat_tile_addr(pPix),
			      pPix->drawable.width,
			      pPix->drawable.bitsPerPixel / 8);
}

/*
 * The X11 GX code indexes the ROP program table directly.  Note the vendor also
 * ships a Windows-indexed table (R2 code minus one) for its shared codebase --
 * using that one silently produces wrong colours.
 */
static void
wildcat_set_rop(ScrnInfoPtr pScrn, int alu, Pixel planemask, Pixel fg)
{
	uint32_t *p = WildcatRingSpace(pScrn, 8);

	*p++ = WC_HDR1(WC_TAG_PIXELGLOBAL0, 1);
	*p++ = fg;

	/* Planemask is not baked into the program; it is read from a global. */
	*p++ = WC_HDR1(WC_TAG_PIXELGLOBAL1, 1);
	*p++ = planemask;

	*p++ = WC_HDR1(WC_TAG_PIXELMODE0, 1);
	*p++ = alu & 0xf;

	WildcatRingCommit(pScrn, p);
}

static Bool
WildcatPrepareSolid(PixmapPtr pPix, int alu, Pixel planemask, Pixel fg)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pPix->drawable.pScreen);
	WildcatPtr pWc = WILDCATPTR(pScrn);

	if (pPix->drawable.width > WC_DST_WIDTH_MAX)
		return FALSE;

	pWc->rop = alu;
	pWc->fgColor = fg;
	pWc->planemask = planemask;
	pWc->bpp_bytes = pPix->drawable.bitsPerPixel / 8;

	wildcat_bind_dst(pScrn, pPix);
	WildcatDisableClip(pScrn);
	wildcat_set_rop(pScrn, alu, planemask, fg);
	return TRUE;
}

static void
WildcatSolid(PixmapPtr pPix, int x1, int y1, int x2, int y2)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pPix->drawable.pScreen);
	WildcatPtr pWc = WILDCATPTR(pScrn);
	int w = x2 - x1, h = y2 - y1;
	uint32_t *p;

	if (w <= 0 || h <= 0)
		return;

	/*
	 * Block-clear fast path: only legal for a plain copy with a full
	 * planemask and no clipping, and it ignores VisRect, which is why the
	 * clip state has to be re-checked per rectangle rather than latched.
	 */
	if (pWc->rop == GXcopy && pWc->planemask == ~0U && !pWc->clipEnabled) {
		p = WildcatRingSpace(pScrn, 8);
		*p++ = WC_HDR1(WC_TAG_CLEARCOLOURVALUE, 2);
		*p++ = pWc->fgColor;
		*p++ = 0;
		*p++ = WC_HDR1(WC_TAG_CLEAR, 3);
		*p++ = WC_RECT_D1(x1, y1);
		*p++ = WC_RECT_D1(x2 - 1, y2 - 1);
		*p++ = 1;
		WildcatRingCommit(pScrn, p);
		return;
	}

	p = WildcatRingSpace(pScrn, 3);
	*p++ = WC_HDR1(WC_TAG_RENDERRECT2DWIDE, 2);
	*p++ = WC_RECT_D0(w, h, WC_RECT_DIR_DEFAULT);
	*p++ = WC_RECT_D1(x1, y1);
	WildcatRingCommit(pScrn, p);
}

static void
WildcatDoneSolid(PixmapPtr pPix)
{
}

static Bool
WildcatPrepareCopy(PixmapPtr pSrc, PixmapPtr pDst, int dx, int dy,
		   int alu, Pixel planemask)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pDst->drawable.pScreen);
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t *p;

	/* A blit source is a texture object, capped at 13 bits of width. */
	if (pSrc->drawable.width > WC_SRC_WIDTH_MAX)
		return FALSE;
	if (pDst->drawable.width > WC_DST_WIDTH_MAX)
		return FALSE;

	pWc->rop = alu;
	pWc->planemask = planemask;
	pWc->copySrc = pSrc;
	pWc->bpp_bytes = pDst->drawable.bitsPerPixel / 8;

	wildcat_bind_dst(pScrn, pDst);
	WildcatDisableClip(pScrn);
	wildcat_set_rop(pScrn, alu, planemask, 0);

	/* Bind the source as a texture; its descriptor carries no source rect, so
	 * position is a float delta programmed per box. */
	p = WildcatRingSpace(pScrn, 4);
	*p++ = WC_HDR1(WC_TAG_TEXTUREOBJECTBASEADDR, 1);
	*p++ = wildcat_tile_addr(pSrc);
	*p++ = WC_HDR1(WC_TAG_BINDTEXTUREOBJECT, 1);
	*p++ = 0;
	WildcatRingCommit(pScrn, p);

	return TRUE;
}

static void
WildcatCopy(PixmapPtr pDst, int srcX, int srcY, int dstX, int dstY,
	    int width, int height)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pDst->drawable.pScreen);
	uint32_t dir = WC_RECT_DIR_DEFAULT;
	union { float f; uint32_t u; } fx, fy;
	uint32_t *p;

	/* Direction is recomputed per rectangle, not per operation. */
	if (srcX < dstX)
		dir &= ~WC_RECT_XINC;
	if (srcY < dstY)
		dir &= ~WC_RECT_YINC;

	fx.f = (float)(srcX - dstX);
	fy.f = (float)(srcY - dstY);

	p = WildcatRingSpace(pScrn, 8);
	*p++ = WC_HDR1(WC_TAG_PLANEORIGIN2D0, 2);
	*p++ = fx.u;
	*p++ = fy.u;
	*p++ = WC_HDR1(WC_TAG_RENDERRECT2DWIDE, 2);
	*p++ = WC_RECT_D0(width, height, dir);
	*p++ = WC_RECT_D1(dstX, dstY);
	WildcatRingCommit(pScrn, p);
}

static void
WildcatDoneCopy(PixmapPtr pDst)
{
}

static void
WildcatWaitMarker(ScreenPtr pScreen, int marker)
{
	WildcatRingSync(xf86ScreenToScrn(pScreen));
}

static int
WildcatMarkSync(ScreenPtr pScreen)
{
	return 0;
}

/*
 * No engine surface is linear, so the CPU cannot touch a pixmap directly.  Fall
 * back to software by refusing access; a de-tiling path through the bypass
 * aperture is the intended optimisation and is not implemented yet.
 */
static Bool
WildcatPrepareAccess(PixmapPtr pPix, int index)
{
	return FALSE;
}

static void
WildcatFinishAccess(PixmapPtr pPix, int index)
{
}

Bool
WildcatExaInit(ScreenPtr pScreen)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	WildcatPtr pWc = WILDCATPTR(pScrn);
	ExaDriverPtr exa;

	exa = exaDriverAlloc();
	if (!exa)
		return FALSE;

	exa->exa_major = EXA_VERSION_MAJOR;
	exa->exa_minor = EXA_VERSION_MINOR;

	exa->memoryBase = pWc->fbBase;
	exa->memorySize = pWc->fbOffscreenStart;
	exa->offScreenBase = WC_PITCH_BYTES(pScrn->virtualX, pScrn->bitsPerPixel / 8) *
			     ((pScrn->virtualY + WC_TILE_HEIGHT - 1) / WC_TILE_HEIGHT);

	exa->pixmapOffsetAlign = WC_TILE_BYTES;
	exa->pixmapPitchAlign = WC_TILE_BYTES;
	exa->flags = EXA_OFFSCREEN_PIXMAPS;
	exa->maxX = WC_COORD_MAX;
	exa->maxY = WC_COORD_MAX;

	exa->PrepareSolid = WildcatPrepareSolid;
	exa->Solid = WildcatSolid;
	exa->DoneSolid = WildcatDoneSolid;
	exa->PrepareCopy = WildcatPrepareCopy;
	exa->Copy = WildcatCopy;
	exa->DoneCopy = WildcatDoneCopy;
	exa->WaitMarker = WildcatWaitMarker;
	exa->MarkSync = WildcatMarkSync;
	exa->PrepareAccess = WildcatPrepareAccess;
	exa->FinishAccess = WildcatFinishAccess;

	if (!exaDriverInit(pScreen, exa)) {
		free(exa);
		return FALSE;
	}

	pWc->exa = (struct _ExaDriver *)exa;
	return TRUE;
}
