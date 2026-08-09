/* SPDX-License-Identifier: GPL-2.0 */
/*
 * 3Dlabs Wildcat Realizm Xorg driver -- private state.
 *
 * See docs/ for the reverse engineering this driver is built on, and
 * src/wildcat_reg.h / src/wildcat_tags.h for the hardware definitions.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#ifndef WILDCAT_H
#define WILDCAT_H

#include <stdint.h>

#include "xorg-server.h"
#include "xf86.h"
#include "xf86Pci.h"
#include "xf86Crtc.h"
#include "compiler.h"
#include "xf86Cursor.h"
#include "edid.h"

#ifdef XSERVER_LIBPCIACCESS
#include <pciaccess.h>
#endif

struct _ExaDriver;

#include "wildcat_reg.h"
#include "wildcat_tags.h"

#define WILDCAT_NAME		"wildcat"
#define WILDCAT_DRIVER_NAME	"wildcat"
#define WILDCAT_VERSION_MAJOR	0
#define WILDCAT_VERSION_MINOR	1
#define WILDCAT_VERSION_PATCH	0

#define WILDCAT_VERSION \
	((WILDCAT_VERSION_MAJOR << 20) | \
	 (WILDCAT_VERSION_MINOR << 10) | \
	 (WILDCAT_VERSION_PATCH))

#define PCI_VENDOR_3DLABS	0x3d3d
#define PCI_CHIP_P20		0x002c
#define PCI_CHIP_U21		0x0030
#define PCI_CHIP_P25		0x0032

typedef enum {
	WC_FAMILY_P20 = 0,
	WC_FAMILY_U21,		/* U21/U22, "W20" in the vendor sources */
	WC_FAMILY_P25,
} WildcatFamily;

#define WC_MAX_HEADS		4

typedef struct {
	const char	*name;
	uint16_t	device;
	uint16_t	subdevice;
	WildcatFamily	family;
	int		adapterId;	/* vendor adapter-info index, 1..8 */
} WildcatBoard;

typedef struct _WildcatRec {
	EntityInfoPtr		pEnt;
#ifdef XSERVER_LIBPCIACCESS
	struct pci_device	*PciInfo;
#else
	pciVideoPtr		PciInfo;
	PCITAG			PciTag;
#endif

	const WildcatBoard	*board;
	WildcatFamily		family;

	/* BAR0: control aperture, BAR2: framebuffer, BAR4: direct-burst.  Sizes
	 * come from CFGBusConfig at PCI config 0xf0. */
	uint64_t		mmioPhysBase;
	uint32_t		mmioMapSize;
	volatile uint8_t	*mmioBase;

	uint64_t		fbPhysBase;
	uint32_t		fbMapSize;
	uint8_t			*fbBase;

	uint64_t		burstPhysBase;
	uint32_t		burstMapSize;

	uint32_t		videoRam;

	/* Units present.  A scalable board has a bridge at 0x20000 driving one
	 * or two VPUs; a plain board is a single VPU at 0. */
	int			nVpu;
	Bool			hasBridge;

	/*
	 * Display heads.  There are always two -- a dual-VPU board does not
	 * have four connectors; the second die is a rendering slave whose
	 * pixels are merged into the master's scanout, so a mode set is simply
	 * repeated at chipOff.
	 */
	int			nHeads;
	uint32_t		headBase[WC_MAX_HEADS];
	Bool			headDigital[WC_MAX_HEADS];
	Bool			dualDie;
	uint32_t		chipOff;	/* unit currently being programmed */

	/* ROM record 3: board output configuration for VideoDigitalControl1
	 * [31:22], one word per die. */
	Bool			romOutputConfigValid;
	uint32_t		romOutputConfig[2];

	OptionInfoPtr		Options;

	/* Command ring, one per screen; ring 0 of the GPIO user pages. */
	uint32_t		*ring;
	uint32_t		ringOffset;	/* VRAM byte offset */
	uint32_t		ringWrite;	/* dword index */
	uint32_t		ringLastPublished;

	/* Acceleration. */
	Bool			useEXA;
	Bool			useXAA;
	struct _ExaDriver	*exa;
	void			*xaa;
	uint32_t		fbOffscreenStart;

	/* Hardware cursor: memory-resident, 64x64, up to 32bpp ARGB. */
	xf86CursorInfoPtr	cursorInfo;
	uint32_t		cursorOffset;
	Bool			cursorARGB;

	/* The ARGB surface bakes the colours in, so the core source and mask are
	 * kept to re-render when only the colour pair changes. */
	uint8_t			cursorSrc[WC_CURSOR_SRC_BYTES];
	Bool			cursorSrcValid;
	uint32_t		cursorFg;
	uint32_t		cursorBg;

	/* XVideo on the overlay channel. */
	void			*xvAdaptor;
	uint32_t		xvBufferBase;
	Bool			useXv;

	/* Per-head DVI transmitter presence, probed once at PreInit. */
	Bool			tmdsPresent[WC_MAX_HEADS];
	unsigned char		edidRaw0[128];
	Bool			tiledScanout;

	/* Latched 2D operation state between Prepare/Setup and the per-rect calls. */
	uint32_t		fgColor;
	uint32_t		planemask;
	int			rop;
	int			bpp_bytes;
	void			*copySrc;
	Bool			clipEnabled;

	Bool			(*CloseScreen)(ScreenPtr);
	void			*savedState;
	EntityInfoPtr		entityInfo;
} WildcatRec, *WildcatPtr;

#define WILDCATPTR(p)	((WildcatPtr)((p)->driverPrivate))

/* --- MMIO ------------------------------------------------------------------- */

/*
 * The chip is a little-endian PCI device.  MMIO_IN32/MMIO_OUT32 byte-swap on
 * big-endian hosts (on sparc via the ASI_PL little-endian ASI, so it costs
 * nothing) and compile to a plain access on x86.  Never dereference mmioBase
 * directly -- on sparc64 that reads the register byte-reversed.
 */
static inline uint32_t
wildcat_read32(WildcatPtr pWc, uint32_t off)
{
	return MMIO_IN32((volatile void *)pWc->mmioBase, off);
}

static inline void
wildcat_write32(WildcatPtr pWc, uint32_t off, uint32_t val)
{
	MMIO_OUT32((volatile void *)pWc->mmioBase, off, val);
}

/*
 * Dwords the CPU writes into graphics memory for the chip to read back -- ring
 * packets, descriptors -- are not covered by the MMIO accessors and must be
 * stored little-endian explicitly.
 */
static inline uint32_t
wildcat_cpu_to_le32(uint32_t v)
{
#if X_BYTE_ORDER == X_BIG_ENDIAN
	return ((v & 0x000000ffu) << 24) |
	       ((v & 0x0000ff00u) << 8) |
	       ((v & 0x00ff0000u) >> 8) |
	       ((v & 0xff000000u) >> 24);
#else
	return v;
#endif
}

/*
 * sparc defines write_mem_barrier() as a no-op in the server SDK, but barrier()
 * is a real membar there.  Use both so the ring stores are visible before the
 * write pointer that publishes them.
 */
static inline void
wildcat_store_barrier(void)
{
	write_mem_barrier();
	barrier();
}

/*
 * Head-relative access.  All of these add the unit base, so a dual-die board is
 * programmed by setting chipOff and repeating the sequence.
 *
 * The video block aliases: +0x400 ORs the written bits in, +0x800 ANDs them,
 * so a read-modify-write never needs a read.
 */
static inline void
wildcat_video_or(WildcatPtr pWc, uint32_t head, uint32_t off, uint32_t val)
{
	wildcat_write32(pWc, pWc->chipOff + head + WC_VIDEO_OR + off, val);
}

static inline void
wildcat_video_and(WildcatPtr pWc, uint32_t head, uint32_t off, uint32_t val)
{
	wildcat_write32(pWc, pWc->chipOff + head + WC_VIDEO_AND + off, val);
}

static inline uint32_t
wildcat_video_read(WildcatPtr pWc, uint32_t head, uint32_t off)
{
	return wildcat_read32(pWc, pWc->chipOff + head + off);
}

static inline void
wildcat_video_write(WildcatPtr pWc, uint32_t head, uint32_t off, uint32_t val)
{
	wildcat_write32(pWc, pWc->chipOff + head + off, val);
}

/* --- wildcat_pll.c ---------------------------------------------------------- */

typedef struct {
	uint32_t	m;
	uint32_t	n;
	uint32_t	p;
	uint32_t	refsel;
	uint32_t	out_khz;
} WildcatPLLSetting;

Bool WildcatPLLSolve(uint32_t target_khz, WildcatPLLSetting *out);
uint32_t WildcatPLLEncode(const WildcatPLLSetting *s);

/* --- wildcat_mode.c --------------------------------------------------------- */

Bool WildcatSetModeNative(ScrnInfoPtr pScrn, int head, DisplayModePtr mode);
void WildcatSetStartAddress(ScrnInfoPtr pScrn, int head, uint32_t byte_offset);
void WildcatDPMSHead(ScrnInfoPtr pScrn, int head, int mode);
void WildcatLoadPalette(ScrnInfoPtr pScrn, int head, int numColors,
			int *indices, LOCO *colors, VisualPtr pVisual);
void WildcatSaveHead(ScrnInfoPtr pScrn, int head);
void WildcatRestoreHead(ScrnInfoPtr pScrn, int head);
void WildcatDumpHead(ScrnInfoPtr pScrn, int head);

/* --- wildcat_crtc.c: RandR 1.2 --------------------------------------------- */

Bool WildcatCrtcInit(ScrnInfoPtr pScrn);

/* --- wildcat_ddc.c ---------------------------------------------------------- */

xf86MonPtr WildcatDDCRead(ScrnInfoPtr pScrn, int head);

/* --- wildcat_tmds.c: DVI transmitters on the board serial bus -------------- */

Bool WildcatTMDSSet(ScrnInfoPtr pScrn, int head, DisplayModePtr mode,
		    Bool *dualLink, uint32_t *drive);
Bool WildcatTMDSPresent(ScrnInfoPtr pScrn, int head);
Bool WildcatBoardSelectHead(ScrnInfoPtr pScrn, int head);

/* --- wildcat_vga.c: VGA core ownership ------------------------------------ */

void WildcatVGACoreEnable(ScrnInfoPtr pScrn, int head, Bool enable);
Bool WildcatVGACorePresent(ScrnInfoPtr pScrn);

/* --- wildcat_video.c: XVideo on the overlay channel ------------------------ */

void WildcatInitVideo(ScreenPtr pScreen);

/* --- wildcat_cursor.c ------------------------------------------------------- */

Bool WildcatHWCursorInit(ScreenPtr pScreen);

/* --- wildcat_ring.c: command stream ---------------------------------------- */

Bool WildcatRingInit(ScrnInfoPtr pScrn);
void WildcatRingFini(ScrnInfoPtr pScrn);
uint32_t *WildcatRingSpace(ScrnInfoPtr pScrn, int dwords);
void WildcatRingCommit(ScrnInfoPtr pScrn, uint32_t *end);
void WildcatRingSync(ScrnInfoPtr pScrn);
void WildcatSetDestination(ScrnInfoPtr pScrn, uint32_t tileAddr, int width,
			   int bpp_bytes);
void WildcatSetClip(ScrnInfoPtr pScrn, int x1, int y1, int x2, int y2);
void WildcatDisableClip(ScrnInfoPtr pScrn);

/* --- wildcat_exa.c / wildcat_xaa.c ----------------------------------------- */

Bool WildcatExaInit(ScreenPtr pScreen);
Bool WildcatXAAInit(ScreenPtr pScreen);

#endif /* WILDCAT_H */
