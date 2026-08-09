/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Wildcat Realizm DDC/EDID over the per-head bit-banged I2C lines.
 *
 * VideoDDCControl is head-relative, so the connector is selected simply by
 * which head's register block we drive.  The vendor DDX gets this wrong -- it
 * reads head 0's bus for every head because its adapter index is still zero
 * during PreInit -- so a dual-head board reports head 0's monitor twice.  We
 * pass the head in explicitly.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#include "wildcat.h"
#include "xf86i2c.h"
#include "xf86DDC.h"

typedef struct {
	ScrnInfoPtr	pScrn;
	uint32_t	base;
} WildcatI2CRec;

static void
wildcat_ddc_putbits(I2CBusPtr b, int clock, int data)
{
	WildcatI2CRec *rec = b->DriverPrivate.ptr;
	WildcatPtr pWc = WILDCATPTR(rec->pScrn);
	uint32_t val = 0;

	/* Open-drain: driving the output bit low pulls the line down. */
	if (clock)
		val |= WC_DDC_SCL_OUT;
	if (data)
		val |= WC_DDC_SDA_OUT;

	wildcat_write32(pWc, rec->base + WC_VIDEO_DDCCONTROL, val);
}

static void
wildcat_ddc_getbits(I2CBusPtr b, int *clock, int *data)
{
	WildcatI2CRec *rec = b->DriverPrivate.ptr;
	WildcatPtr pWc = WILDCATPTR(rec->pScrn);
	uint32_t val = wildcat_read32(pWc, rec->base + WC_VIDEO_DDCCONTROL);

	*clock = (val & WC_DDC_SCL_IN) ? 1 : 0;
	*data  = (val & WC_DDC_SDA_IN) ? 1 : 0;
}

xf86MonPtr
WildcatDDCRead(ScrnInfoPtr pScrn, int head)
{
	WildcatPtr pWc = WILDCATPTR(pScrn);
	WildcatI2CRec *rec;
	I2CBusPtr bus;
	xf86MonPtr mon;

	if (head < 0 || head >= pWc->nHeads)
		return NULL;

	/* The board expander muxes the DDC pairs as well as the transmitter
	 * bus; without this both heads read whichever monitor it points at. */
	WildcatBoardSelectHead(pScrn, head);

	bus = xf86CreateI2CBusRec();
	if (!bus)
		return NULL;

	rec = calloc(1, sizeof(*rec));
	if (!rec) {
		xf86DestroyI2CBusRec(bus, TRUE, FALSE);
		return NULL;
	}
	rec->pScrn = pScrn;
	rec->base = pWc->headBase[head];

	bus->BusName = "Wildcat DDC";
	bus->scrnIndex = pScrn->scrnIndex;
	bus->I2CPutBits = wildcat_ddc_putbits;
	bus->I2CGetBits = wildcat_ddc_getbits;
	bus->DriverPrivate.ptr = rec;

	/* ~29 kHz, matching the rate the vendor bit-bangs these pads at. */
	bus->HoldTime = WC_DDC_HALF_PERIOD_US;
	bus->RiseFallTime = WC_DDC_HALF_PERIOD_US;
	bus->AcknTimeout = 5;

	if (!xf86I2CBusInit(bus)) {
		free(rec);
		xf86DestroyI2CBusRec(bus, TRUE, FALSE);
		return NULL;
	}

	mon = xf86DoEDID_DDC2(pScrn, bus);
	xf86DestroyI2CBusRec(bus, TRUE, TRUE);
	free(rec);

	if (mon)
		xf86DrvMsg(pScrn->scrnIndex, X_INFO, "head %d: EDID found\n", head);

	return mon;
}
