/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm command-stream tags and packet encoding.
 *
 * The chip is programmed by a tagged command stream rather than by MMIO writes
 * to a 2D engine.  A packet is one header dword followed by its payload:
 *
 *	bits  9:0	tag number (10 bits; 11:10 reserved for tag expansion)
 *	bits 13:12	datawords per group, minus one
 *	bits 15:14	addressing mode
 *	bits 31:16	count-1, or a bitmask in MASK mode
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#ifndef WILDCAT_TAGS_H
#define WILDCAT_TAGS_H

#define WC_TAG_MASK			0x3ff

#define WC_MODE_HOLD			0	/* count+1 groups to one tag */
#define WC_MODE_INC			1	/* tag advances per group */
#define WC_MODE_MASK			2	/* bitmask over base+0..15 */
#define WC_MODE_BULK			3	/* N dwords to one tag */

#define WC_HDR(tag, dwords, mode, count) \
	(((tag) & WC_TAG_MASK) | \
	 ((((dwords) - 1) & 3) << 12) | \
	 (((mode) & 3) << 14) | \
	 ((((count) - 1) & 0xffff) << 16))

/* The common case: one group of N datawords to a single tag. */
#define WC_HDR1(tag, dwords)		WC_HDR(tag, dwords, WC_MODE_HOLD, 1)

/* --- state ------------------------------------------------------------------ */

#define WC_TAG_BINDTEXTUREOBJECT	0x007
#define WC_TAG_WIDMODE			0x015
#define WC_TAG_TEXTUREOBJECTBASEADDR	0x022
#define WC_TAG_MEMORYADDR		0x024
#define WC_TAG_FRAGSHADERMODE		0x026
#define WC_TAG_FBBUFFERENABLES		0x072
#define WC_TAG_PIXELMODE0		0x0a0
#define WC_TAG_PIXELMODE1		0x0a1
#define WC_TAG_FBMODE			0x0a3
#define WC_TAG_PIXELGLOBAL0		0x0b8
#define WC_TAG_PIXELGLOBAL1		0x0b9
#define WC_TAG_PLANEORIGIN2D0		0x0f2
#define WC_TAG_CLEARCOLOURVALUE		0x0f9
#define WC_TAG_FBBUFFER(n)		(0x100 + (n))	/* n = 0..3, 4 datawords */
#define WC_TAG_CLEARSDVISVALUE		0x107
#define WC_TAG_SYNC			0x180
#define WC_TAG_CACHECONTROL		0x182
#define WC_TAG_RENDERRECT2DWIDE		0x18c
#define WC_TAG_BITMASK			0x18f
#define WC_TAG_PRIMSETUPMODE		0x200
#define WC_TAG_LINESTART		0x204
#define WC_TAG_WINDOWORIGIN		0x205
#define WC_TAG_RASTERMODE		0x208
#define WC_TAG_DESKTOPCLIPCONTROL	0x20c
#define WC_TAG_VISRECT			0x250
#define WC_TAG_DESKTOPCLIP(n)		(0x258 + (n))	/* n = 0..7, 2 datawords */
#define WC_TAG_CLEAR			0x2c5
#define WC_TAG_MEMORYDATA128		0x2cc
#define WC_TAG_MEMORYFLUSH		0x2d6
#define WC_TAG_COMMANDID		0x1c7

/*
 * RenderRectangle2DWide, 2 datawords.  This is the only 2D primitive: fill,
 * copy, pattern and glyph all reduce to it with a different pixel program bound
 * underneath.
 */
#define WC_RECT_D0(w, h, dir)		(((w) & 0x1fff) | (dir) | (((h) & 0x1fff) << 16))
#define WC_RECT_D1(x, y)		(((x) & 0x3fff) | (((y) & 0x3fff) << 16))

#define WC_RECT_XINC			(1u << 14)
#define WC_RECT_YINC			(1u << 15)
#define WC_RECT_DIR_DEFAULT		(WC_RECT_XINC | WC_RECT_YINC)

/* Clipping: eight hardware rectangles, inclusive and exclusive enable bytes. */
#define WC_CLIP_INCLUDE(n)		(1u << (n))
#define WC_CLIP_EXCLUDE(n)		(1u << (16 + (n)))

/* VisRect with everything visible -- what the vendor writes to disable clipping. */
#define WC_VISRECT_ALL			0x1fff1fff

/* CacheControl values observed bracketing destination and overlap changes. */
#define WC_CACHE_DST_INVALIDATE		0x000c000c
#define WC_CACHE_OVERLAP_BEGIN		0x00003000
#define WC_CACHE_OVERLAP_END		0x00001000

/* Overlapping-blit thresholds: one tile width, two tile rows. */
#define WC_OVERLAP_NARROW_X		15
#define WC_OVERLAP_NARROW_Y		7

#endif /* WILDCAT_TAGS_H */
