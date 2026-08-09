/* SPDX-License-Identifier: GPL-2.0 */
/*
 * 3Dlabs Wildcat Realizm Xorg driver.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "wildcat.h"
#include "xf86Crtc.h"
#include "micmap.h"
#include "fb.h"
#include "xf86cmap.h"
#include "exa.h"

/* PCI config 0xf0: aperture sizes are 1 << (code + 16). */
#define WC_CFG_BUSCONFIG	0xf0
#define WC_CFGBUS_ADDR64	(1u << 23)
#define WC_CFGBUS_SIZE0_SHIFT	24
#define WC_CFGBUS_SIZE1_SHIFT	28

#define WC_CONTROL_APERTURE	(512 * 1024)

/* adapterId is the vendor's adapter-info index; the TMDS slave-address rule
 * keys on it, and boards in the same chip family differ. */
static const WildcatBoard wildcat_boards[] = {
	{ "3Dlabs P20 Development",	PCI_CHIP_P20, 0x002c, WC_FAMILY_P20, 1 },
	{ "3Dlabs P20 Development",	PCI_CHIP_P20, 0x0169, WC_FAMILY_P20, 1 },
	{ "Wildcat Realizm 100",	PCI_CHIP_P20, 0x0170, WC_FAMILY_P20, 2 },
	{ "Wildcat Realizm 100",	PCI_CHIP_P20, 0x0176, WC_FAMILY_P20, 2 },
	{ "Wildcat Realizm 100",	PCI_CHIP_P20, 0x1052, WC_FAMILY_P20, 2 },
	{ "Wildcat Realizm 200",	PCI_CHIP_P20, 0x0171, WC_FAMILY_P20, 3 },
	{ "Wildcat Realizm 200",	PCI_CHIP_P20, 0x1055, WC_FAMILY_P20, 3 },
	{ "Wildcat Realizm 400",	PCI_CHIP_U21, 0x0030, WC_FAMILY_U21, 4 },
	{ "Wildcat Realizm 400",	PCI_CHIP_U21, 0x1051, WC_FAMILY_U21, 4 },
	{ "Wildcat Realizm 800",	PCI_CHIP_U21, 0x1050, WC_FAMILY_U21, 5 },
	{ "Wildcat P25 Development",	PCI_CHIP_P25, 0x0032, WC_FAMILY_P25, 6 },
	{ "Wildcat Realizm 500",	PCI_CHIP_P25, 0x0178, WC_FAMILY_P25, 7 },
	{ "Wildcat Realizm 600",	PCI_CHIP_P25, 0x0177, WC_FAMILY_P25, 8 },
	{ NULL, 0, 0, 0, 0 }
};

static SymTabRec wildcat_chips[] = {
	{ PCI_CHIP_P20, "Wildcat Realizm P20" },
	{ PCI_CHIP_U21, "Wildcat Realizm U21/U22" },
	{ PCI_CHIP_P25, "Wildcat Realizm P25" },
	{ -1, NULL }
};

static PciChipsets wildcat_pci_chips[] = {
	{ PCI_CHIP_P20, PCI_CHIP_P20, RES_SHARED_VGA },
	{ PCI_CHIP_U21, PCI_CHIP_U21, RES_SHARED_VGA },
	{ PCI_CHIP_P25, PCI_CHIP_P25, RES_SHARED_VGA },
	{ -1, -1, RES_UNDEFINED }
};

typedef enum {
	OPTION_ACCEL_METHOD,
	OPTION_NOACCEL,
	OPTION_HW_CURSOR,
	OPTION_SW_CURSOR,
	OPTION_VIDEO_KEY,
	OPTION_NO_XV,
	OPTION_TILED_SCANOUT,
} WildcatOpts;

static const OptionInfoRec wildcat_options[] = {
	{ OPTION_ACCEL_METHOD,	"AccelMethod",	OPTV_STRING,	{0}, FALSE },
	{ OPTION_NOACCEL,	"NoAccel",	OPTV_BOOLEAN,	{0}, FALSE },
	{ OPTION_HW_CURSOR,	"HWCursor",	OPTV_BOOLEAN,	{0}, FALSE },
	{ OPTION_SW_CURSOR,	"SWCursor",	OPTV_BOOLEAN,	{0}, FALSE },
	{ OPTION_VIDEO_KEY,	"VideoKey",	OPTV_INTEGER,	{0}, FALSE },
	{ OPTION_NO_XV,		"NoXv",		OPTV_BOOLEAN,	{0}, FALSE },
	{ OPTION_TILED_SCANOUT,	"TiledScanout",	OPTV_BOOLEAN,	{0}, FALSE },
	{ -1,			NULL,		OPTV_NONE,	{0}, FALSE }
};

static const OptionInfoRec *
WildcatAvailableOptions(int chipid, int busid)
{
	return wildcat_options;
}

static void
WildcatIdentify(int flags)
{
	xf86PrintChipsets(WILDCAT_NAME,
			  "Driver for 3Dlabs Wildcat Realizm chipsets",
			  wildcat_chips);
}

static Bool
WildcatGetRec(ScrnInfoPtr pScrn)
{
	if (pScrn->driverPrivate)
		return TRUE;
	pScrn->driverPrivate = xnfcalloc(sizeof(WildcatRec), 1);
	return pScrn->driverPrivate != NULL;
}

static void
WildcatFreeRec(ScrnInfoPtr pScrn)
{
	free(pScrn->driverPrivate);
	pScrn->driverPrivate = NULL;
}

static const WildcatBoard *
wildcat_lookup_board(uint16_t device, uint16_t subdevice)
{
	const WildcatBoard *b;

	for (b = wildcat_boards; b->name; b++)
		if (b->device == device && b->subdevice == subdevice)
			return b;
	return NULL;
}

/*
 * Unit layout.  A scalable board carries a U21/U22 bridge at 0x20000 driving
 * one or two VPUs, so the video sub-regions repeat per unit and a dual-VPU part
 * exposes four heads rather than two.
 */
/*
 * A dual-VPU board does NOT have four connectors.  The second die is a
 * rendering slave whose pixels are merged into the master's scanout over the
 * flat-panel bus, so there are always two display heads; the extra die is
 * driven by repeating each mode set at chipOff 0x10000.
 */
static void
wildcat_probe_units(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	int h;

	if (pWc->family == WC_FAMILY_U21) {
		pWc->hasBridge = TRUE;
		/* Realizm 800 (subdevice 0x1050) is the dual-die part. */
		pWc->dualDie = pWc->board && pWc->board->subdevice == 0x1050;
	} else {
		pWc->hasBridge = FALSE;
		pWc->dualDie = FALSE;
	}
	pWc->nVpu = pWc->dualDie ? 2 : 1;

	pWc->nHeads = 2;
	for (h = 0; h < pWc->nHeads; h++)
		pWc->headBase[h] = WC_VIDEO_HEAD(h);
	pWc->chipOff = 0;

	xf86DrvMsg(pScrn->scrnIndex, X_INFO,
		   "%d VPU%s, 2 display heads%s\n",
		   pWc->nVpu, pWc->nVpu == 1 ? "" : "s",
		   pWc->hasBridge ? ", U21/U22 bridge present" : "");
}

static Bool
WildcatMapMem(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	int err;

	err = pci_device_map_range(pWc->PciInfo, pWc->mmioPhysBase,
				   pWc->mmioMapSize,
				   PCI_DEV_MAP_FLAG_WRITABLE,
				   (void **)&pWc->mmioBase);
	if (err) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
			   "cannot map control aperture: %d\n", err);
		return FALSE;
	}

	err = pci_device_map_range(pWc->PciInfo, pWc->fbPhysBase,
				   pWc->fbMapSize,
				   PCI_DEV_MAP_FLAG_WRITABLE |
				   PCI_DEV_MAP_FLAG_WRITE_COMBINE,
				   (void **)&pWc->fbBase);
	if (err) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
			   "cannot map framebuffer: %d\n", err);
		return FALSE;
	}

	return TRUE;
}

static void
WildcatUnmapMem(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);

	if (pWc->mmioBase) {
		pci_device_unmap_range(pWc->PciInfo, (void *)pWc->mmioBase,
				       pWc->mmioMapSize);
		pWc->mmioBase = NULL;
	}
	if (pWc->fbBase) {
		pci_device_unmap_range(pWc->PciInfo, pWc->fbBase, pWc->fbMapSize);
		pWc->fbBase = NULL;
	}
}

static Bool
WildcatPreInit(ScrnInfoPtr pScrn, int flags)
{
	WildcatPtr pWc;
	uint32_t buscfg;
	rgb defaultWeight = { 0, 0, 0 };
#if X_BYTE_ORDER == X_BIG_ENDIAN
	/* Memory order is B,G,R,x -- red at bit 8, green 16, blue 24 in a
	 * host-order word.  This is what the in-kernel sunxvr2500 driver
	 * declares for this same silicon, and X's default (red 16, green 8,
	 * blue 0) puts every component in the wrong byte lane. */
	rgb defaultMask = { 0x0000ff00, 0x00ff0000, 0xff000000 };
#else
	rgb defaultMask = { 0, 0, 0 };
#endif
	Gamma defaultGamma = { 0.0, 0.0, 0.0 };
	int fb_bar, burst_bar;
	int i;

	if (flags & PROBE_DETECT)
		return FALSE;
	if (pScrn->numEntities != 1)
		return FALSE;
	if (!WildcatGetRec(pScrn))
		return FALSE;

	pWc = WILDCATPTR(pScrn);
	pWc->pEnt = xf86GetEntityInfo(pScrn->entityList[0]);
	pWc->PciInfo = xf86GetPciInfoForEntity(pWc->pEnt->index);

	pWc->board = wildcat_lookup_board(pWc->PciInfo->device_id,
					  pWc->PciInfo->subdevice_id);
	if (pWc->board) {
		pWc->family = pWc->board->family;
		xf86DrvMsg(pScrn->scrnIndex, X_INFO, "%s\n", pWc->board->name);
	} else {
		switch (pWc->PciInfo->device_id) {
		case PCI_CHIP_U21:	pWc->family = WC_FAMILY_U21; break;
		case PCI_CHIP_P25:	pWc->family = WC_FAMILY_P25; break;
		default:		pWc->family = WC_FAMILY_P20; break;
		}
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "unknown subsystem id 0x%04x, assuming %s\n",
			   pWc->PciInfo->subdevice_id,
			   pWc->family == WC_FAMILY_P20 ? "P20" :
			   pWc->family == WC_FAMILY_P25 ? "P25" : "U21/U22");
	}

	pScrn->monitor = pScrn->confScreen->monitor;
	pScrn->progClock = TRUE;
	pScrn->rgbBits = 8;
	pScrn->chipset = (char *)WILDCAT_NAME;

	/* The card is 32bpp only; a shallower depth does not work correctly. */
	if (!xf86SetDepthBpp(pScrn, 24, 24, 32, Support32bppFb))
		return FALSE;
	if (pScrn->depth != 24) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
			   "depth %d not supported, only 24 (32bpp)\n",
			   pScrn->depth);
		return FALSE;
	}
	xf86PrintDepthBpp(pScrn);

	if (!xf86SetWeight(pScrn, defaultWeight, defaultMask))
		return FALSE;
	if (!xf86SetDefaultVisual(pScrn, -1))
		return FALSE;

	xf86CollectOptions(pScrn, NULL);
	pWc->Options = malloc(sizeof(wildcat_options));
	if (!pWc->Options)
		return FALSE;
	memcpy(pWc->Options, wildcat_options, sizeof(wildcat_options));
	xf86ProcessOptions(pScrn->scrnIndex, pScrn->options, pWc->Options);

	/*
	 * BAR0 is the control aperture, BAR2 the framebuffer, BAR4 the
	 * direct-burst window; the sizes are encoded in CFGBusConfig.  The
	 * vendor hard-codes a 512 KiB control aperture -- P20 needs it because
	 * the GPIO user pages moved to 0x21000 when VPU 1 took 0x10000.
	 */
	pci_device_cfg_read_u32(pWc->PciInfo, &buscfg, WC_CFG_BUSCONFIG);

	/*
	 * There are always three apertures -- control, framebuffer,
	 * direct-burst -- but CFGBusConfig bit 23 decides whether they are
	 * decoded as three 64-bit BARs or three 32-bit ones, which changes
	 * their resource indices.  Sun's XVR-2500 (the same silicon) comes up
	 * in 32-bit mode under OpenFirmware and its in-tree fbdev driver takes
	 * the framebuffer from resource 1; a 64-bit configuration puts it at 2.
	 */
	if (buscfg & WC_CFGBUS_ADDR64) {
		fb_bar = 2;
		burst_bar = 4;
	} else {
		fb_bar = 1;
		burst_bar = 2;
	}

	pWc->mmioPhysBase = pWc->PciInfo->regions[0].base_addr;
	pWc->mmioMapSize = WC_CONTROL_APERTURE;
	pWc->fbPhysBase = pWc->PciInfo->regions[fb_bar].base_addr;
	pWc->fbMapSize = pWc->PciInfo->regions[fb_bar].size;
	pWc->burstPhysBase = pWc->PciInfo->regions[burst_bar].base_addr;
	pWc->burstMapSize = pWc->PciInfo->regions[burst_bar].size;

	if (!pWc->fbPhysBase || !pWc->fbMapSize) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR,
			   "no framebuffer aperture at BAR %d "
			   "(CFGBusConfig 0x%08x, %s addressing)\n",
			   fb_bar, buscfg,
			   (buscfg & WC_CFGBUS_ADDR64) ? "64-bit" : "32-bit");
		return FALSE;
	}

	xf86DrvMsg(pScrn->scrnIndex, X_INFO,
		   "control 0x%llx/%uK, framebuffer 0x%llx/%uM, burst 0x%llx/%uM "
		   "(CFGBusConfig 0x%08x)\n",	/* BAR indices chosen above */
		   (unsigned long long)pWc->mmioPhysBase, pWc->mmioMapSize >> 10,
		   (unsigned long long)pWc->fbPhysBase, pWc->fbMapSize >> 20,
		   (unsigned long long)pWc->burstPhysBase, pWc->burstMapSize >> 20,
		   buscfg);

	if (!WildcatMapMem(pScrn))
		return FALSE;

	/* The front buffer sits behind a 128 KiB pad at the base of BAR2. */
	pWc->videoRam = pWc->fbMapSize - WC_FB_PAD_BEFORE_FRONT;
	pScrn->videoRam = pWc->videoRam / 1024;

	wildcat_probe_units(pScrn);

	if (!WildcatCrtcInit(pScrn)) {
		WildcatUnmapMem(pScrn);
		return FALSE;
	}

	if (!pScrn->modes) {
		xf86DrvMsg(pScrn->scrnIndex, X_ERROR, "no usable modes\n");
		WildcatUnmapMem(pScrn);
		return FALSE;
	}
	pScrn->currentMode = pScrn->modes;

	if (!xf86SetGamma(pScrn, defaultGamma)) {
		WildcatUnmapMem(pScrn);
		return FALSE;
	}

	/* fbScreenInit divides by the DPI to derive the physical size. */
	xf86SetDpi(pScrn, 0, 0);

	pWc->useEXA = TRUE;
	if (xf86ReturnOptValBool(pWc->Options, OPTION_NOACCEL, FALSE)) {
		pWc->useEXA = pWc->useXAA = FALSE;
	} else {
		const char *m = xf86GetOptValString(pWc->Options,
						    OPTION_ACCEL_METHOD);
		if (m && !xf86NameCmp(m, "xaa")) {
			pWc->useEXA = FALSE;
			pWc->useXAA = TRUE;
		}
	}

	pWc->useXv = !xf86ReturnOptValBool(pWc->Options, OPTION_NO_XV, FALSE);
	pWc->tiledScanout = xf86ReturnOptValBool(pWc->Options,
						 OPTION_TILED_SCANOUT, FALSE);

	/* Probe the DVI transmitters once so output detection has a fallback. */
	for (i = 0; i < pWc->nHeads; i++) {
		pWc->tmdsPresent[i] = WildcatTMDSPresent(pScrn, i);
		if (pWc->tmdsPresent[i])
			xf86DrvMsg(pScrn->scrnIndex, X_INFO,
				   "head %d: DVI transmitter present\n", i);
	}

	xf86LoaderCheckSymbol("fbScreenInit");
	if (!xf86LoadSubModule(pScrn, "fb")) {
		WildcatUnmapMem(pScrn);
		return FALSE;
	}
	if (pWc->useEXA && !xf86LoadSubModule(pScrn, "exa"))
		pWc->useEXA = FALSE;
#ifdef HAVE_XAA_H
	if (pWc->useXAA && !xf86LoadSubModule(pScrn, "xaa"))
		pWc->useXAA = FALSE;
#endif

	return TRUE;
}

/*
 * xf86HandleColormaps calls this on every colormap install, so it must not be
 * NULL -- passing NULL there is a null call, not a "no palette" hint.
 */
static void
wildcat_load_palette(ScrnInfoPtr pScrn, int numColors, int *indices,
		     LOCO *colors, VisualPtr pVisual)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	int h;

	for (h = 0; h < pWc->nHeads; h++)
		WildcatLoadPalette(pScrn, h, numColors, indices, colors, pVisual);
}

static Bool
WildcatCloseScreen(ScreenPtr pScreen)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	WildcatPtr pWc = WILDCATPTR(pScrn);
	int i;

	if (pScrn->vtSema) {
		for (i = 0; i < pWc->nHeads; i++)
			WildcatRestoreHead(pScrn, i);
		WildcatRingFini(pScrn);
	}

	if (pWc->cursorInfo) {
		xf86DestroyCursorInfoRec(pWc->cursorInfo);
		pWc->cursorInfo = NULL;
	}
	if (pWc->exa) {
		exaDriverFini(pScreen);
		free(pWc->exa);
		pWc->exa = NULL;
	}

	WildcatUnmapMem(pScrn);
	pScrn->vtSema = FALSE;

	pScreen->CloseScreen = pWc->CloseScreen;
	return (*pScreen->CloseScreen)(pScreen);
}

static Bool
WildcatEnterVT(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);

	WildcatRingInit(pScrn);
	if (!xf86SetDesiredModes(pScrn))
		return FALSE;
	(void)pWc;
	return TRUE;
}

static void
WildcatLeaveVT(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	int i;

	WildcatRingFini(pScrn);
	for (i = 0; i < pWc->nHeads; i++)
		WildcatRestoreHead(pScrn, i);
}

static Bool
WildcatScreenInit(ScreenPtr pScreen, int argc, char **argv)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	WildcatPtr pWc = WILDCATPTR(pScrn);
	int i;

	for (i = 0; i < pWc->nHeads; i++)
		WildcatSaveHead(pScrn, i);

	/* The bypass aperture de-tiles in whole 16-px tiles, so the pitch fb
	 * draws at has to sit on the tile grid. */
	pScrn->displayWidth =
		WC_TILES_ACROSS(pScrn->virtualX) * WC_TILE_WIDTH;
	pWc->fbOffscreenStart =
		WC_PITCH_BYTES(pScrn->virtualX, pScrn->bitsPerPixel / 8) *
		((pScrn->virtualY + WC_TILE_HEIGHT - 1) / WC_TILE_HEIGHT);

	miClearVisualTypes();
	if (!miSetVisualTypes(pScrn->depth, TrueColorMask, pScrn->rgbBits,
			      pScrn->defaultVisual))
		return FALSE;
	if (!miSetPixmapDepths())
		return FALSE;

	if (!fbScreenInit(pScreen, pWc->fbBase,
			  pScrn->virtualX, pScrn->virtualY,
			  pScrn->xDpi, pScrn->yDpi, pScrn->displayWidth,
			  pScrn->bitsPerPixel))
		return FALSE;

	if (pScrn->bitsPerPixel > 8) {
		VisualPtr visual = pScreen->visuals + pScreen->numVisuals;

		while (--visual >= pScreen->visuals) {
			if ((visual->class | DynamicClass) != DirectColor)
				continue;
			visual->offsetRed   = pScrn->offset.red;
			visual->offsetGreen = pScrn->offset.green;
			visual->offsetBlue  = pScrn->offset.blue;
			visual->redMask     = pScrn->mask.red;
			visual->greenMask   = pScrn->mask.green;
			visual->blueMask    = pScrn->mask.blue;
		}
	}

	xf86SetBlackWhitePixels(pScreen);
	fbPictureInit(pScreen, NULL, 0);

	WildcatRingInit(pScrn);

	if (pWc->useEXA && !WildcatExaInit(pScreen)) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING, "EXA init failed\n");
		pWc->useEXA = FALSE;
	}
	if (pWc->useXAA && !WildcatXAAInit(pScreen)) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING, "XAA init failed\n");
		pWc->useXAA = FALSE;
	}

	xf86SetBackingStore(pScreen);
	xf86SetSilkenMouse(pScreen);
	miDCInitialize(pScreen, xf86GetPointerScreenFuncs());

	if (!xf86ReturnOptValBool(pWc->Options, OPTION_SW_CURSOR, FALSE)) {
		if (!WildcatHWCursorInit(pScreen))
			xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
				   "hardware cursor init failed\n");
	}

	if (pWc->useXv)
		WildcatInitVideo(pScreen);

	if (!miCreateDefColormap(pScreen))
		return FALSE;
	if (!xf86HandleColormaps(pScreen, 256, pScrn->rgbBits,
				 wildcat_load_palette, NULL,
				 CMAP_PALETTED_TRUECOLOR |
				 CMAP_RELOAD_ON_MODE_SWITCH))
		return FALSE;

	/* dixSaveScreens() calls this unconditionally; leaving it NULL is a
	 * null call the moment the screen saver is considered. */
	pScreen->SaveScreen = xf86SaveScreen;

	xf86DPMSInit(pScreen, xf86DPMSSet, 0);

	if (!xf86CrtcScreenInit(pScreen))
		return FALSE;
	if (!xf86SetDesiredModes(pScrn))
		return FALSE;


	pScrn->vtSema = TRUE;
	pWc->CloseScreen = pScreen->CloseScreen;
	pScreen->CloseScreen = WildcatCloseScreen;

	return TRUE;
}

static Bool
WildcatSwitchMode(ScrnInfoPtr pScrn, DisplayModePtr mode)
{
	return xf86SetSingleMode(pScrn, mode, RR_Rotate_0);
}

static void
WildcatAdjustFrame(ScrnInfoPtr pScrn, int x, int y)
{
	xf86CrtcConfigPtr config = XF86_CRTC_CONFIG_PTR(pScrn);

	if (config->num_crtc)
		xf86CrtcSetOrigin(config->crtc[0], x, y);
}

static void
WildcatFreeScreen(ScrnInfoPtr pScrn)
{
	WildcatFreeRec(pScrn);
}

static Bool
WildcatPciProbe(DriverPtr drv, int entity_num, struct pci_device *dev,
		intptr_t match_data)
{
	ScrnInfoPtr pScrn;

	pScrn = xf86ConfigPciEntity(NULL, 0, entity_num, wildcat_pci_chips,
				    NULL, NULL, NULL, NULL, NULL);
	if (!pScrn)
		return FALSE;

	pScrn->driverVersion	= WILDCAT_VERSION;
	pScrn->driverName	= (char *)WILDCAT_DRIVER_NAME;
	pScrn->name		= (char *)WILDCAT_NAME;
	pScrn->Probe		= NULL;
	pScrn->PreInit		= WildcatPreInit;
	pScrn->ScreenInit	= WildcatScreenInit;
	pScrn->SwitchMode	= WildcatSwitchMode;
	pScrn->AdjustFrame	= WildcatAdjustFrame;
	pScrn->EnterVT		= WildcatEnterVT;
	pScrn->LeaveVT		= WildcatLeaveVT;
	pScrn->FreeScreen	= WildcatFreeScreen;

	return TRUE;
}

static const struct pci_id_match wildcat_device_match[] = {
	{ PCI_VENDOR_3DLABS, PCI_CHIP_P20, PCI_MATCH_ANY, PCI_MATCH_ANY, 0, 0, 0 },
	{ PCI_VENDOR_3DLABS, PCI_CHIP_U21, PCI_MATCH_ANY, PCI_MATCH_ANY, 0, 0, 0 },
	{ PCI_VENDOR_3DLABS, PCI_CHIP_P25, PCI_MATCH_ANY, PCI_MATCH_ANY, 0, 0, 0 },
	{ 0, 0, 0, 0, 0, 0, 0 }
};

_X_EXPORT DriverRec WILDCAT = {
	WILDCAT_VERSION,
	(char *)WILDCAT_DRIVER_NAME,
	WildcatIdentify,
	NULL,
	WildcatAvailableOptions,
	NULL,
	0,
	NULL,
	wildcat_device_match,
	WildcatPciProbe
};

static XF86ModuleVersionInfo wildcat_vers_rec = {
	WILDCAT_DRIVER_NAME,
	"René Rebe <rene@exactco.de>",
	MODINFOSTRING1,
	MODINFOSTRING2,
	XORG_VERSION_CURRENT,
	WILDCAT_VERSION_MAJOR, WILDCAT_VERSION_MINOR, WILDCAT_VERSION_PATCH,
	ABI_CLASS_VIDEODRV,
	ABI_VIDEODRV_VERSION,
	MOD_CLASS_VIDEODRV,
	{ 0, 0, 0, 0 }
};

static pointer
WildcatSetup(pointer module, pointer opts, int *errmaj, int *errmin)
{
	static Bool setupDone = FALSE;

	if (setupDone) {
		if (errmaj)
			*errmaj = LDR_ONCEONLY;
		return NULL;
	}
	setupDone = TRUE;
	xf86AddDriver(&WILDCAT, module, HaveDriverFuncs);
	return (pointer)1;
}

_X_EXPORT XF86ModuleData wildcatModuleData = {
	&wildcat_vers_rec,
	WildcatSetup,
	NULL
};
