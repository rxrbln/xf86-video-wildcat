/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm hardware cursor.
 *
 * The cursor is a memory-resident 64x64 surface, up to 32 bpp, addressed like
 * any other surface -- so it is tiled and plane-separated, and ARGB is the
 * native form rather than a special case.  The vendor DDX only ever advertises
 * the two-colour path; we drive the hardware as it actually is.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#include "wildcat.h"
#include "cursorstr.h"
#include "servermd.h"

#define WC_CURSOR_BPP		4
#define WC_CURSOR_TILEROW	(WC_TILES_ACROSS(WC_CURSOR_SIZE) * WC_CURSOR_BPP * WC_TILE_BYTES)
#define WC_CURSOR_BYTES		((WC_CURSOR_SIZE / WC_TILE_HEIGHT) * WC_CURSOR_TILEROW)

/*
 * Tiles are 16x4 and hold ONE 8-bit component plane each, so a 32 bpp pixel is
 * scattered across four consecutive tiles.  Everything that touches a surface
 * from the CPU has to go through this.
 *
 * Endian-neutral by construction: the component is selected by shifting the
 * host-order value and stored as a single byte, so no dword ever reaches memory
 * whose layout could depend on host byte order.  Do not "optimise" this into a
 * 32-bit store.
 */
static void
wildcat_tile_put32(uint8_t *surf, int pitch_tilerow, int x, int y, uint32_t argb)
{
	int base = (y >> 2) * pitch_tilerow + (x >> 4) * WC_CURSOR_BPP * WC_TILE_BYTES +
		   (y & 3) * WC_TILE_WIDTH + (x & 15);
	int c;

	for (c = 0; c < WC_CURSOR_BPP; c++)
		surf[base + c * WC_TILE_BYTES] = (argb >> (c * 8)) & 0xff;
}

static uint8_t *
wildcat_cursor_surface(WildcatPtr pWc)
{
	return pWc->fbBase + pWc->cursorOffset;
}

static void
wildcat_cursor_clear(WildcatPtr pWc)
{
	memset(wildcat_cursor_surface(pWc), 0, WC_CURSOR_BYTES);
}

static void wildcat_cursor_render(ScrnInfoPtr pScrn);

/* Latch freshly uploaded cursor pixels; the register write alone does not. */
static void
wildcat_cursor_commit(WildcatPtr pWc)
{
	wildcat_video_or(pWc, pWc->headBase[0], WC_VIDEO_UPDATE,
			 WC_VUPD_CURSOR_BUF);
}

static void
WildcatShowCursor(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[0];

	/* The plane enable is VideoTiming bit 4; CursorControl carries only the
	 * pixel size. */
	wildcat_video_write(pWc, base, WC_VIDEO_CURSORCONTROL,
			    WC_VCTRL_PIXELSIZE_32);
	wildcat_video_or(pWc, base, WC_VIDEO_TIMING, WC_VTIMING_CURSOR);
	wildcat_video_or(pWc, base, WC_VIDEO_UPDATE,
			 WC_VUPD_CURSOR_REG | WC_VUPD_CURSOR_BUF);
}

static void
WildcatHideCursor(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[0];

	wildcat_video_and(pWc, base, WC_VIDEO_TIMING, ~WC_VTIMING_CURSOR);
	wildcat_video_or(pWc, base, WC_VIDEO_UPDATE, WC_VUPD_CURSOR_REG);
}

/*
 * The region registers are unsigned screen coordinates, so a cursor hanging off
 * the left or top edge cannot be expressed by position alone.  Clamp the region
 * and let the caller's re-upload handle the crop.
 */
static void
WildcatSetCursorPosition(ScrnInfoPtr pScrn, int x, int y)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[0];
	int w = WC_CURSOR_SIZE, h = WC_CURSOR_SIZE;

	if (x < 0) {
		w += x;
		x = 0;
	}
	if (y < 0) {
		h += y;
		y = 0;
	}
	if (w <= 0 || h <= 0) {
		WildcatHideCursor(pScrn);
		return;
	}

	wildcat_video_write(pWc, base, WC_VIDEO_CURSORREGIONSTART,
			    WC_TIMING_PAIR(x, y));
	wildcat_video_write(pWc, base, WC_VIDEO_CURSORREGIONEND,
			    WC_TIMING_PAIR(x + w - 1, y + h - 1));
	wildcat_video_write(pWc, base, WC_VIDEO_UPDATE, WC_VUPD_CURSOR_REG);
}

/*
 * The key-colour registers belong to a two-colour path this driver does not
 * use, so the colours are cached and the surface re-rendered instead.  Reading
 * them back at load time -- as this used to -- bakes whatever the hardware
 * happens to hold, which is black before anything sets them.
 */
static void
WildcatSetCursorColors(ScrnInfoPtr pScrn, int bg, int fg)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);

	if (pWc->cursorFg == (uint32_t)fg && pWc->cursorBg == (uint32_t)bg)
		return;

	pWc->cursorFg = fg;
	pWc->cursorBg = bg;
	if (!pWc->cursorARGB)
		wildcat_cursor_render(pScrn);
}

/*
 * Source and mask arrive in the server's bitmap order, which follows the host:
 * MSB-first on big-endian.  Getting this wrong mirrors the cursor within every
 * 8-pixel group rather than producing obvious garbage.
 */
#if BITMAP_BIT_ORDER == MSBFirst
#define WC_SRC_BIT(p, b)	(((p)[(b) >> 3] >> (7 - ((b) & 7))) & 1)
#else
#define WC_SRC_BIT(p, b)	(((p)[(b) >> 3] >> ((b) & 7)) & 1)
#endif

/* Expand the saved 1bpp source + mask into the native ARGB surface. */
static void
wildcat_cursor_render(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint8_t *surf = wildcat_cursor_surface(pWc);
	const uint8_t *src = pWc->cursorSrc;
	const uint8_t *mask = src + WC_CURSOR_SIZE * WC_CURSOR_SIZE / 8;
	int x, y;

	wildcat_cursor_clear(pWc);
	if (!pWc->cursorSrcValid)
		return;

	for (y = 0; y < WC_CURSOR_SIZE; y++) {
		for (x = 0; x < WC_CURSOR_SIZE; x++) {
			int bit = y * WC_CURSOR_SIZE + x;

			if (!WC_SRC_BIT(mask, bit))
				continue;
			wildcat_tile_put32(surf, WC_CURSOR_TILEROW, x, y,
					   0xff000000 |
					   (WC_SRC_BIT(src, bit) ? pWc->cursorFg
								 : pWc->cursorBg));
		}
	}

	wildcat_cursor_commit(pWc);
}

static void
WildcatLoadCursorImage(ScrnInfoPtr pScrn, unsigned char *src)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);

	memcpy(pWc->cursorSrc, src, sizeof(pWc->cursorSrc));
	pWc->cursorSrcValid = TRUE;
	pWc->cursorARGB = FALSE;
	wildcat_cursor_render(pScrn);
}

static Bool
WildcatUseHWCursorARGB(ScreenPtr pScreen, CursorPtr pCurs)
{
	return pCurs->bits->width <= WC_CURSOR_SIZE &&
	       pCurs->bits->height <= WC_CURSOR_SIZE;
}

static void
WildcatLoadCursorARGB(ScrnInfoPtr pScrn, CursorPtr pCurs)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint8_t *surf = wildcat_cursor_surface(pWc);
	CARD32 *img = pCurs->bits->argb;
	int w = pCurs->bits->width;
	int h = pCurs->bits->height;
	int x, y;

	wildcat_cursor_clear(pWc);
	pWc->cursorSrcValid = FALSE;	/* no source to re-render from */

	if (w > WC_CURSOR_SIZE)
		w = WC_CURSOR_SIZE;
	if (h > WC_CURSOR_SIZE)
		h = WC_CURSOR_SIZE;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			wildcat_tile_put32(surf, WC_CURSOR_TILEROW, x, y,
					   img[y * pCurs->bits->width + x]);

	pWc->cursorARGB = TRUE;
	wildcat_cursor_commit(pWc);
}

Bool
WildcatHWCursorInit(ScreenPtr pScreen)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[0];
	xf86CursorInfoPtr info;
	int i;

	info = xf86CreateCursorInfoRec();
	if (!info)
		return FALSE;

	info->MaxWidth = WC_CURSOR_SIZE;
	info->MaxHeight = WC_CURSOR_SIZE;
	info->Flags = HARDWARE_CURSOR_ARGB |
		      HARDWARE_CURSOR_TRUECOLOR_AT_8BPP |
		      HARDWARE_CURSOR_SOURCE_MASK_NOT_INTERLEAVED |
		      HARDWARE_CURSOR_UPDATE_UNHIDDEN;

	info->ShowCursor = WildcatShowCursor;
	info->HideCursor = WildcatHideCursor;
	info->SetCursorPosition = WildcatSetCursorPosition;
	info->SetCursorColors = WildcatSetCursorColors;
	info->LoadCursorImage = WildcatLoadCursorImage;
	info->UseHWCursorARGB = WildcatUseHWCursorARGB;
	info->LoadCursorARGB = WildcatLoadCursorARGB;

	pWc->cursorInfo = info;
	pWc->cursorFg = 0x00ffffff;
	pWc->cursorBg = 0x00000000;

	/* The cursor surface sits just below the command ring. */
	pWc->cursorOffset = (pWc->ringOffset - WC_CURSOR_BYTES) & ~(WC_TILE_BYTES - 1);
	wildcat_cursor_clear(pWc);

	wildcat_video_write(pWc, base, WC_VIDEO_CURSORFLADDRESS,
			    pWc->cursorOffset >> WC_CBUF_ADDR_SHIFT);
	wildcat_video_write(pWc, base, WC_VIDEO_CURSORSTRIDE,
			    WC_TILES_ACROSS(WC_CURSOR_SIZE));

	/* All eight slots, for the same reason as the main plane: the slot is
	 * chosen per pixel through the WID table, which we never initialise. */
	for (i = 0; i < 8; i++)
		wildcat_video_write(pWc, base, WC_VIDEO_CURSORFORMAT(i),
				    WC_VFMT_8888);

	return xf86InitCursor(pScreen, info);
}
