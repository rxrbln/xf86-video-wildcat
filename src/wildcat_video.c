/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm XVideo.
 *
 * The hardware has a real overlay channel per head, sitting between the main
 * channel and the cursor, with its own base addresses, stride, format, extent
 * and colour key.  It is a separate scanout source rather than a blit target,
 * so this is an overlay adaptor: we scale by choosing the region extent and let
 * the display engine sample the buffer.
 *
 * Enabling the overlay also changes the main channel's LUT routing, which is
 * why VideoLUTControl and the per-channel LUT selects are touched here.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#include "wildcat.h"
#include "fourcc.h"
#include "xf86xv.h"
#include <X11/extensions/Xv.h>

#define WC_XV_MAX_WIDTH		2048
#define WC_XV_MAX_HEIGHT	2048
#define WC_XV_NBUF		2

/* Values the vendor writes when the overlay is brought up. */
#define WC_OVL_FORMAT_YUV	0x00049160
#define WC_OVL_LUTCTRL_ON	0x11111111
#define WC_VIDEO_LUTCTRL_OVL	0x0000050a

static XF86VideoEncodingRec wildcat_xv_encoding[] = {
	{ 0, "XV_IMAGE", WC_XV_MAX_WIDTH, WC_XV_MAX_HEIGHT, { 1, 1 } }
};

static XF86VideoFormatRec wildcat_xv_formats[] = {
	{ 15, TrueColor },
	{ 16, TrueColor },
	{ 24, TrueColor },
};

static XF86ImageRec wildcat_xv_images[] = {
	XVIMAGE_YUY2,
	XVIMAGE_UYVY,
};

static XF86AttributeRec wildcat_xv_attributes[] = {
	{ XvSettable | XvGettable, 0, 0x00ffffff, (char *)"XV_COLORKEY" },
};

static Atom xvColorKey;

static Atom
wildcat_atom(const char *name)
{
	return MakeAtom(name, strlen(name), TRUE);
}

typedef struct {
	int		head;
	uint32_t	bufOffset[WC_XV_NBUF];
	int		currentBuf;
	uint32_t	bufSize;
	uint32_t	colorKey;
	Bool		enabled;
	RegionRec	clip;
} WildcatPortPrivRec, *WildcatPortPrivPtr;

static void
wildcat_overlay_disable(ScrnInfoPtr pScrn, WildcatPortPrivPtr pPriv)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[pPriv->head];

	if (!pPriv->enabled)
		return;

	wildcat_video_and(pWc, base, WC_VIDEO_TIMING, ~WC_VTIMING_OVERLAY);
	wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYLUTCTRL, 0);
	wildcat_video_write(pWc, base, WC_VIDEO_LUTCONTROL, WC_VLUT_CTRL_RGB10);
	wildcat_video_or(pWc, base, WC_VIDEO_UPDATE,
			 WC_VUPD_OVERLAY_REG | WC_VUPD_MAIN_REG);

	pPriv->enabled = FALSE;
}

static void
wildcat_overlay_set(ScrnInfoPtr pScrn, WildcatPortPrivPtr pPriv,
		    int dstX, int dstY, int dstW, int dstH,
		    short srcW, short srcH)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	uint32_t base = pWc->headBase[pPriv->head];
	uint32_t addr = pPriv->bufOffset[pPriv->currentBuf];
	int i;

	wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYCONTROL,
			    WC_VCTRL_PIXELSIZE_16);

	for (i = 0; i < 8; i++)
		wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYFORMAT(i),
				    WC_OVL_FORMAT_YUV);

	wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYSTRIDE,
			    WC_TILES_ACROSS(srcW));

	wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYFLADDRESS,
			    addr >> WC_CBUF_ADDR_SHIFT);
	wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYBLADDRESS,
			    addr >> WC_CBUF_ADDR_SHIFT);

	wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYREGIONSTART,
			    WC_TIMING_PAIR(dstX, dstY));
	wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYREGIONEND,
			    WC_TIMING_PAIR(dstX + dstW - 1, dstY + dstH - 1));

	wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYKEYCOLOR0, pPriv->colorKey);
	wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYKEYCOLOR1, pPriv->colorKey);

	/* Overlay on: both channels take their colours through the LUT. */
	wildcat_video_write(pWc, base, WC_VIDEO_OVERLAYLUTCTRL, WC_OVL_LUTCTRL_ON);
	wildcat_video_write(pWc, base, WC_VIDEO_LUTCONTROL, WC_VIDEO_LUTCTRL_OVL);

	wildcat_video_write(pWc, base, WC_VIDEO_UPDATE,
			    WC_VUPD_OVERLAY_REG | WC_VUPD_OVERLAY_BUF |
			    WC_VUPD_MAIN_REG);

	pPriv->enabled = TRUE;
}

static void
WildcatStopVideo(ScrnInfoPtr pScrn, pointer data, Bool cleanup)
{
	WildcatPortPrivPtr pPriv = data;

	REGION_EMPTY(pScrn->pScreen, &pPriv->clip);
	if (cleanup)
		wildcat_overlay_disable(pScrn, pPriv);
}

static int
WildcatSetPortAttribute(ScrnInfoPtr pScrn, Atom attribute, INT32 value,
			pointer data)
{
	WildcatPortPrivPtr pPriv = data;

	if (attribute == xvColorKey) {
		pPriv->colorKey = value;
		return Success;
	}
	return BadMatch;
}

static int
WildcatGetPortAttribute(ScrnInfoPtr pScrn, Atom attribute, INT32 *value,
			pointer data)
{
	WildcatPortPrivPtr pPriv = data;

	if (attribute == xvColorKey) {
		*value = pPriv->colorKey;
		return Success;
	}
	return BadMatch;
}

static void
WildcatQueryBestSize(ScrnInfoPtr pScrn, Bool motion,
		     short vid_w, short vid_h, short drw_w, short drw_h,
		     unsigned int *p_w, unsigned int *p_h, pointer data)
{
	*p_w = drw_w > WC_XV_MAX_WIDTH ? WC_XV_MAX_WIDTH : drw_w;
	*p_h = drw_h > WC_XV_MAX_HEIGHT ? WC_XV_MAX_HEIGHT : drw_h;
}

static int
WildcatQueryImageAttributes(ScrnInfoPtr pScrn, int id, unsigned short *w,
			    unsigned short *h, int *pitches, int *offsets)
{
	int pitch;

	if (*w > WC_XV_MAX_WIDTH)
		*w = WC_XV_MAX_WIDTH;
	if (*h > WC_XV_MAX_HEIGHT)
		*h = WC_XV_MAX_HEIGHT;

	*w = (*w + 1) & ~1;

	/* Packed 4:2:2, and the overlay reads a tiled surface like everything
	 * else, so the pitch is quantised to the tile grid. */
	pitch = WC_PITCH_BYTES(*w, 2);

	if (pitches)
		pitches[0] = pitch;
	if (offsets)
		offsets[0] = 0;

	return pitch * ((*h + WC_TILE_HEIGHT - 1) / WC_TILE_HEIGHT);
}

/*
 * The overlay surface is tiled and plane-separated, so a packed 4:2:2 buffer
 * from the client has to be scattered rather than memcpy'd.
 *
 * Byte-for-byte throughout, so this is endian-neutral: XvImage data arrives as
 * a defined byte sequence, not as host-order words.
 */
static void
wildcat_copy_packed(uint8_t *dst, const uint8_t *src, int srcPitch,
		    int w, int h)
{
	int tilerow = WC_PITCH_BYTES(w, 2);
	int x, y;

	for (y = 0; y < h; y++) {
		const uint8_t *s = src + y * srcPitch;
		int rowbase = (y >> 2) * tilerow + (y & 3) * WC_TILE_WIDTH;

		for (x = 0; x < w; x++) {
			int off = rowbase + (x >> 4) * 2 * WC_TILE_BYTES + (x & 15);

			dst[off] = s[x * 2];
			dst[off + WC_TILE_BYTES] = s[x * 2 + 1];
		}
	}
}

static int
WildcatPutImage(ScrnInfoPtr pScrn, short src_x, short src_y, short drw_x,
		short drw_y, short src_w, short src_h, short drw_w, short drw_h,
		int id, unsigned char *buf, short width, short height,
		Bool sync, RegionPtr clipBoxes, pointer data, DrawablePtr pDraw)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	WildcatPortPrivPtr pPriv = data;
	int srcPitch = ((width << 1) + 3) & ~3;
	uint8_t *dst;

	if (!pPriv->bufSize)
		return BadAlloc;

	pPriv->currentBuf ^= 1;
	dst = pWc->fbBase + pPriv->bufOffset[pPriv->currentBuf];

	wildcat_copy_packed(dst, buf, srcPitch, width, height);

	wildcat_overlay_set(pScrn, pPriv, drw_x, drw_y, drw_w, drw_h,
			    width, height);

	if (pDraw)
		xf86XVFillKeyHelperDrawable(pDraw, pPriv->colorKey, clipBoxes);

	REGION_COPY(pScrn->pScreen, &pPriv->clip, clipBoxes);
	return Success;
}

static XF86VideoAdaptorPtr
wildcat_setup_adaptor(ScrnInfoPtr pScrn)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	XF86VideoAdaptorPtr adapt;
	WildcatPortPrivPtr pPriv;
	uint32_t bufSize, top;
	int i;

	adapt = calloc(1, sizeof(XF86VideoAdaptorRec) + sizeof(DevUnion) +
		       sizeof(WildcatPortPrivRec));
	if (!adapt)
		return NULL;

	adapt->type = XvWindowMask | XvInputMask | XvImageMask;
	adapt->flags = VIDEO_OVERLAID_IMAGES | VIDEO_CLIP_TO_VIEWPORT;
	adapt->name = (char *)"3Dlabs Wildcat Realizm Overlay";
	adapt->nEncodings = 1;
	adapt->pEncodings = wildcat_xv_encoding;
	adapt->nFormats = sizeof(wildcat_xv_formats) / sizeof(wildcat_xv_formats[0]);
	adapt->pFormats = wildcat_xv_formats;
	adapt->nPorts = 1;
	adapt->pPortPrivates = (DevUnion *)(&adapt[1]);

	pPriv = (WildcatPortPrivPtr)(&adapt->pPortPrivates[1]);
	adapt->pPortPrivates[0].ptr = pPriv;

	adapt->nAttributes = sizeof(wildcat_xv_attributes) /
			     sizeof(wildcat_xv_attributes[0]);
	adapt->pAttributes = wildcat_xv_attributes;
	adapt->nImages = sizeof(wildcat_xv_images) / sizeof(wildcat_xv_images[0]);
	adapt->pImages = wildcat_xv_images;

	adapt->StopVideo = WildcatStopVideo;
	adapt->SetPortAttribute = WildcatSetPortAttribute;
	adapt->GetPortAttribute = WildcatGetPortAttribute;
	adapt->QueryBestSize = WildcatQueryBestSize;
	adapt->PutImage = WildcatPutImage;
	adapt->QueryImageAttributes = WildcatQueryImageAttributes;

	xvColorKey = wildcat_atom("XV_COLORKEY");

	pPriv->head = 0;
	pPriv->colorKey = 0x000101fe;
	pPriv->enabled = FALSE;
	pPriv->currentBuf = 0;
	REGION_NULL(pScrn->pScreen, &pPriv->clip);

	/*
	 * Two buffers immediately below the cursor surface.  Sized for the
	 * largest image we advertise, tiled pitch included.
	 */
	bufSize = WC_PITCH_BYTES(WC_XV_MAX_WIDTH, 2) *
		  (WC_XV_MAX_HEIGHT / WC_TILE_HEIGHT);
	top = pWc->cursorOffset ? pWc->cursorOffset : pWc->ringOffset;

	if (top < pWc->fbOffscreenStart + bufSize * WC_XV_NBUF) {
		xf86DrvMsg(pScrn->scrnIndex, X_WARNING,
			   "not enough VRAM for the Xv overlay\n");
		free(adapt);
		return NULL;
	}

	for (i = 0; i < WC_XV_NBUF; i++)
		pPriv->bufOffset[i] = (top - bufSize * (i + 1)) & ~(WC_TILE_BYTES - 1);
	pPriv->bufSize = bufSize;

	pWc->xvAdaptor = adapt;
	pWc->xvBufferBase = pPriv->bufOffset[WC_XV_NBUF - 1];

	return adapt;
}

void
WildcatInitVideo(ScreenPtr pScreen)
{
	ScrnInfoPtr pScrn = xf86ScreenToScrn(pScreen);
	XF86VideoAdaptorPtr *adaptors, *newAdaptors = NULL;
	XF86VideoAdaptorPtr overlay;
	int num;

	num = xf86XVListGenericAdaptors(pScrn, &adaptors);

	overlay = wildcat_setup_adaptor(pScrn);
	if (overlay) {
		newAdaptors = calloc(num + 1, sizeof(XF86VideoAdaptorPtr));
		if (!newAdaptors) {
			free(overlay);
			return;
		}
		if (num)
			memcpy(newAdaptors, adaptors,
			       num * sizeof(XF86VideoAdaptorPtr));
		newAdaptors[num++] = overlay;
		adaptors = newAdaptors;
	}

	if (num)
		xf86XVScreenInit(pScreen, adaptors, num);

	free(newAdaptors);
}
