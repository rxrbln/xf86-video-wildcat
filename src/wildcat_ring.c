/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm command ring.
 *
 * The chip consumes a tagged command stream from a 64 KiB circular buffer in
 * graphics memory.  The write pointer is published as a dword index carrying an
 * anti-corruption key in its top byte; the read pointer is polled.
 *
 * The DMA engine has no concept of where the buffer ends, so the wrap is NOT
 * modular: rather than straddling the end we flush and restart at the base.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#include <unistd.h>

#include "wildcat.h"

#define WC_RING_TIMEOUT_MS	5000
#define WC_RING_CTX		0		/* user context / ring 0 */

static uint32_t
wildcat_ring_read_ptr(WildcatPtr pWc)
{
	return wildcat_read32(pWc, WC_BUSINT_CBUFRDPTR(WC_RING_CTX)) & WC_CBUF_PTR_MASK;
}

static void
wildcat_ring_publish(WildcatPtr pWc, uint32_t dword_index)
{
	wildcat_write32(pWc, WC_BUSINT_CBUFWRPTR(WC_RING_CTX),
			(dword_index & WC_CBUF_PTR_MASK) | WC_CBUF_WRPTR_MAGIC);
	pWc->ringLastPublished = dword_index;
}

Bool
WildcatRingInit(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base;

	/* Park the ring at the very top of VRAM, 4 KiB aligned. */
	pWc->ringOffset = (pWc->videoRam - WC_RING_SIZE) & ~(WC_RING_ALIGN - 1);
	pWc->ring = (uint32_t *)(pWc->fbBase + pWc->ringOffset);
	pWc->ringWrite = 0;
	pWc->ringLastPublished = 0;

	base = pWc->ringOffset >> WC_CBUF_ADDR_SHIFT;
	wildcat_write32(pWc, WC_BUSINT_CBUFADDR(WC_RING_CTX), base);
	wildcat_write32(pWc, WC_BUSINT_CBUFENABLEBUSY(WC_RING_CTX), 1);
	wildcat_ring_publish(pWc, 0);

	xf86DrvMsg(pScrn->scrnIndex, X_INFO,
		   "command ring at VRAM offset 0x%08x, %d KiB\n",
		   pWc->ringOffset, WC_RING_SIZE / 1024);
	return TRUE;
}

void
WildcatRingFini(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);

	if (!pWc->ring)
		return;

	WildcatRingSync(pScrn);
	wildcat_write32(pWc, WC_BUSINT_CBUFENABLEBUSY(WC_RING_CTX), 0);
	pWc->ring = NULL;
}

/*
 * Wait until the engine has consumed everything we published.  Polled, not
 * interrupt driven -- the hardware offers a command-id comparator but the DDX
 * has no context in which to sleep on it.
 */
void
WildcatRingSync(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	int spins = WC_RING_TIMEOUT_MS * 100;

	while (wildcat_ring_read_ptr(pWc) != pWc->ringLastPublished) {
		if (--spins <= 0) {
			xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
				   "ring sync timeout (rd %u, wr %u)\n",
				   wildcat_ring_read_ptr(pWc),
				   pWc->ringLastPublished);
			return;
		}
		usleep(10);
	}
}

/*
 * Reserve space for a whole packet sequence.  Callers must reserve the entire
 * bracket up front and never straddle a flush -- the engine's state restore does
 * not cover VisRect, PlaneOrigin2D0 or the pixel globals.
 */
uint32_t *
WildcatRingSpace(ScrnInfoPtr pScrn, int dwords)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);

	if (pWc->ringWrite + dwords > WC_RING_DWORDS) {
		/* No modular wrap: drain, then restart at the base. */
		WildcatRingSync(pScrn);
		pWc->ringWrite = 0;
		wildcat_ring_publish(pWc, 0);
	}

	/* Never let the write pointer lap the read pointer. */
	while (pWc->ringWrite < wildcat_ring_read_ptr(pWc) &&
	       pWc->ringWrite + dwords >= wildcat_ring_read_ptr(pWc))
		WildcatRingSync(pScrn);

	return pWc->ring + pWc->ringWrite;
}

/*
 * Callers build packets as plain host-order dwords; byte-swapping happens here,
 * once, over everything written since the matching WildcatRingSpace().  Doing it
 * at the single commit point keeps the emit code readable and means no packet
 * builder can forget.  On little-endian this is a no-op loop.
 */
void
WildcatRingCommit(ScrnInfoPtr pScrn, uint32_t *end)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t stop = (uint32_t)(end - pWc->ring);

#if X_BYTE_ORDER == X_BIG_ENDIAN
	uint32_t i;

	for (i = pWc->ringWrite; i < stop; i++)
		pWc->ring[i] = wildcat_cpu_to_le32(pWc->ring[i]);
#endif

	/* The ring lives in write-combined VRAM; make sure every dword has
	 * landed before the write pointer advertises it. */
	wildcat_store_barrier();

	pWc->ringWrite = stop;
	wildcat_ring_publish(pWc, pWc->ringWrite);
}

/*
 * Bind a destination surface.  FBBuffer takes the base as a 64-byte tile
 * address and the width in tiles; a bind clobbers VisRect, so clipping must be
 * programmed after this, never before.
 */
void
WildcatSetDestination(ScrnInfoPtr pScrn, uint32_t tileAddr, int width,
		      int bpp_bytes)
{
	uint32_t *p = WildcatRingSpace(pScrn, 8);

	*p++ = WC_HDR1(WC_TAG_CACHECONTROL, 1);
	*p++ = WC_CACHE_DST_INVALIDATE;

	*p++ = WC_HDR1(WC_TAG_FBBUFFER(0), 4);
	*p++ = tileAddr & 0x0fffffff;
	*p++ = 0;
	*p++ = (WC_TILES_ACROSS(width) - 1) << 20;
	*p++ = ((bpp_bytes - 1) & 0xf) | (1u << 8);	/* tile16 */

	WildcatRingCommit(pScrn, p);
}

void
WildcatSetClip(ScrnInfoPtr pScrn, int x1, int y1, int x2, int y2)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t *p = WildcatRingSpace(pScrn, 6);

	*p++ = WC_HDR1(WC_TAG_DESKTOPCLIP(0), 2);
	*p++ = WC_RECT_D1(x1, y1);
	*p++ = WC_RECT_D1(x2, y2);

	*p++ = WC_HDR1(WC_TAG_DESKTOPCLIPCONTROL, 1);
	*p++ = WC_CLIP_INCLUDE(0);

	WildcatRingCommit(pScrn, p);
	pWc->clipEnabled = TRUE;
}

void
WildcatDisableClip(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t *p = WildcatRingSpace(pScrn, 6);

	*p++ = WC_HDR1(WC_TAG_DESKTOPCLIPCONTROL, 1);
	*p++ = 0;

	*p++ = WC_HDR1(WC_TAG_VISRECT, 2);
	*p++ = 0;
	*p++ = WC_VISRECT_ALL;

	WildcatRingCommit(pScrn, p);
	pWc->clipEnabled = FALSE;
}
