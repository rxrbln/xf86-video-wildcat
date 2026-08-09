/* SPDX-License-Identifier: GPL-2.0 */
/*
 * 3Dlabs Wildcat Realizm (P20/P25/U21/U22) register definitions.
 *
 * Recovered by reverse engineering the vendor Linux driver binaries and
 * cross-checked against the 3Dlabs P9/P10 documentation; see docs/ for the
 * analysis this is built on.
 *
 * Register offsets are UNIT-RELATIVE.  A board carries one or more units:
 *
 *	0x00000	VPU 0
 *	0x10000	VPU 1		(dual-VPU boards only: Realizm 800)
 *	0x20000	U21/U22 bridge	(scalable boards: Realizm 400/800)
 *
 * Each unit repeats the same sub-region map, so a dual-VPU board has four
 * display heads, not two.
 *
 * Copyright 2026 René Rebe <rene@exactco.de>
 */

#ifndef WILDCAT_REG_H
#define WILDCAT_REG_H

/* --- unit bases ------------------------------------------------------------ */

#define WC_UNIT_VPU0			0x00000
#define WC_UNIT_VPU1			0x10000
#define WC_UNIT_BRIDGE			0x20000
#define WC_UNIT_STRIDE			0x10000

/* --- sub-regions within a unit --------------------------------------------- */

#define WC_RGN_BUSCSR			0x0000
#define WC_RGN_INTERRUPT		0x1000
#define WC_RGN_VIDEO0			0x2000
#define WC_RGN_MEMORY			0x3000
#define WC_RGN_BYPASS			0x6000
#define WC_RGN_VIDEO1			0x8000
#define WC_RGN_GPIO_DRV			0x20000	/* the BusInt_* block */
#define WC_RGN_GPIO_USR			0x21000	/* 16 contexts x 4 KiB */

#define WC_VIDEO_HEAD(h)		((h) ? WC_RGN_VIDEO1 : WC_RGN_VIDEO0)

/*
 * Each head's 0x400-byte video block is aliased three times: the plain window
 * writes the value, +0x400 ORs it in, +0x800 ANDs it.  Stated verbatim in the
 * P9/P10 Programmer's Guide and confirmed in the vendor binary.
 */
#define WC_VIDEO_OR			0x400
#define WC_VIDEO_AND			0x800

/* --- interrupt block (unit + 0x1000) --------------------------------------- */

#define WC_ITC_INT_ENABLE		0x1000
#define WC_ITC_INT_PENDING		0x1008	/* write 1 to clear */
#define WC_ITC_ERR_ENABLE		0x1010
#define WC_ITC_ERR_PENDING		0x1018
#define WC_ITC_TRIGGER			0x1020

#define WC_INT_PAGEFAULT		(1u << 5)
#define WC_INT_PAGEDMA			(1u << 6)
#define WC_INT_BRIDGEDMA		(1u << 10)
#define WC_INT_HOST			(1u << 30)

/* --- video / CRTC block (head-relative) ------------------------------------ */

#define WC_VIDEO_CONTROL		0x040
#define WC_VIDEO_LOCKCONTROL		0x044
#define WC_VIDEO_UPDATE			0x048
#define WC_VIDEO_WIDADDRESS		0x050
#define WC_VIDEO_WIDSTRIDE		0x054
#define WC_VIDEO_WIDPAN			0x058

#define WC_VIDEO_MAINCONTROL		0x0b0
#define WC_VIDEO_MAINSTRIDE		0x0b4
#define WC_VIDEO_MAINKEYCOLOR0		0x0b8
#define WC_VIDEO_MAINKEYCOLOR1		0x0bc
#define WC_VIDEO_MAINFLADDRESS		0x0c0
#define WC_VIDEO_MAINFRADDRESS		0x0c4
#define WC_VIDEO_MAINBLADDRESS		0x0c8
#define WC_VIDEO_MAINBRADDRESS		0x0cc
#define WC_VIDEO_MAINFORMAT(n)		(0x0d0 + (n) * 4)	/* n = 0..7 */
#define WC_VIDEO_MAINREGIONSTART	0x0f0
#define WC_VIDEO_MAINREGIONEND		0x0f4
#define WC_VIDEO_MAINLUTCTRL		0x0f8

#define WC_VIDEO_OVERLAYCONTROL		0x100
#define WC_VIDEO_OVERLAYSTRIDE		0x104
#define WC_VIDEO_OVERLAYKEYCOLOR0	0x108
#define WC_VIDEO_OVERLAYKEYCOLOR1	0x10c
#define WC_VIDEO_OVERLAYFLADDRESS	0x110
#define WC_VIDEO_OVERLAYFRADDRESS	0x114
#define WC_VIDEO_OVERLAYBLADDRESS	0x118
#define WC_VIDEO_OVERLAYBRADDRESS	0x11c
#define WC_VIDEO_OVERLAYFORMAT(n)	(0x120 + (n) * 4)
#define WC_VIDEO_OVERLAYREGIONSTART	0x140
#define WC_VIDEO_OVERLAYREGIONEND	0x144
#define WC_VIDEO_OVERLAYLUTCTRL		0x148

#define WC_VIDEO_CURSORCONTROL		0x150
#define WC_VIDEO_CURSORSTRIDE		0x154
#define WC_VIDEO_CURSORKEYCOLOR0	0x158
#define WC_VIDEO_CURSORKEYCOLOR1	0x15c
#define WC_VIDEO_CURSORFLADDRESS	0x160
#define WC_VIDEO_CURSORFRADDRESS	0x164
#define WC_VIDEO_CURSORBLADDRESS	0x168
#define WC_VIDEO_CURSORBRADDRESS	0x16c
#define WC_VIDEO_CURSORFORMAT(n)	(0x170 + (n) * 4)
/* 64x64 cursor; the core X source and mask together are 2 x 64 x 64 bits. */
#define WC_CURSOR_SIZE			64
#define WC_CURSOR_SRC_BYTES		(2 * WC_CURSOR_SIZE * WC_CURSOR_SIZE / 8)

#define WC_VIDEO_CURSORREGIONSTART	0x190
#define WC_VIDEO_CURSORREGIONEND	0x194
#define WC_VIDEO_CURSORLUTCTRL		0x198

#define WC_VIDEO_INTERLEAVECONTROL	0x1a0
#define WC_VIDEO_BACKGROUNDCOLOR	0x1a4
#define WC_VIDEO_ID			0x1ac
#define WC_VIDEO_TIMING			0x1b0
#define WC_VIDEO_HSYNC			0x1b4
#define WC_VIDEO_HSIZE			0x1b8
#define WC_VIDEO_VSYNC			0x1bc
#define WC_VIDEO_VSIZE			0x1c0
#define WC_VIDEO_GENLOCKPOS		0x1c4
#define WC_VIDEO_GENLOCKDELAY		0x1c8
#define WC_VIDEO_INTERRUPTLINE		0x1cc
#define WC_VIDEO_LUTWRITEADDRESS	0x1d0
#define WC_VIDEO_LUTREADADDRESS		0x1d4
#define WC_VIDEO_LUTDATA		0x1d8
#define WC_VIDEO_LUTMASK		0x1dc
#define WC_VIDEO_LUTCONTROL		0x1e0
#define WC_VIDEO_DACCONTROL		0x1e4
#define WC_VIDEO_DIGITALCONTROL0	0x1e8
#define WC_VIDEO_DIGITALCONTROL1	0x1ec
#define WC_VIDEO_TEST			0x1f0
#define WC_VIDEO_CRC			0x1f4
#define WC_VIDEO_CHANFIFOCONTROL	0x1f8
#define WC_VIDEO_WIDFIFOCONTROL		0x1fc
#define WC_VIDEO_MAINBUFTABLEDATA(n)	(0x240 + (n) * 4)

#define WC_VIDEO_RESET			0x300
#define WC_VIDEO_PORTCONTROL		0x304
#define WC_VIDEO_TMDSCONTROL		0x308
#define WC_VIDEO_DDCCONTROL		0x30c
#define WC_VIDEO_BLOCKCONTROL		0x31c

/*
 * Timing.  The CRTC counts from end-of-active, so each register holds a pair of
 * 16-bit counts rather than the absolute positions X hands us.  P10 documents
 * HSyncStart/End/BlankEnd/Total and has no HDisplay register at all, which is
 * only consistent with this reading.
 */
#define WC_TIMING_PAIR(lo, hi)		(((hi) << 16) | ((lo) & 0xffff))

/* VideoControl: PixelSize moved here on P20 (it is not in the Format regs). */
#define WC_VCTRL_PIXELSIZE_MASK		0x3
#define WC_VCTRL_PIXELSIZE_8		0
#define WC_VCTRL_PIXELSIZE_16		1
#define WC_VCTRL_PIXELSIZE_32		2
#define WC_VCTRL_PIXELSIZE_64		3
/* Bit 2 is NOT an enable -- it is set only on dual-die boards when the overlay
 * is in use.  Plane enables live in VideoTiming. */
#define WC_VCTRL_W20_OVERLAY		(1u << 2)
#define WC_VCTRL_W20_NO_OVERLAY		(1u << 3)
#define WC_VCTRL_WID_LOOKUP		(1u << 4)

/* Video*Format: 3-bit format code, plus layout/LUT selects. */
#define WC_VFMT_MASK			0x7
#define WC_VFMT_CI8			0
#define WC_VFMT_332			1
#define WC_VFMT_5551			2
#define WC_VFMT_565			3
#define WC_VFMT_8888			4
#define WC_VFMT_16161616		6
#define WC_VFMT_LINEAR			(1u << 4)
#define WC_VFMT_ALPHALUTSELECT		(1u << 6)
/*
 * The vendor unconditionally ORs 0x400 into every main-channel format word.
 * Its meaning is not recovered.  It is a candidate for a byte-order or
 * component-swizzle control, which would make it the first thing to try if
 * colours come out wrong on a big-endian host.
 */
#define WC_VFMT_VENDOR_BIT10		(1u << 10)

/*
 * VideoUpdate: a {Reg, Buffer} latch pair per channel.  P10 documents the byte
 * as Underlay/Main/Overlay/Cursor pairs in bits 0..7; P20 places it at [23:16]
 * and adds a WID pair above.  "Reg" covers pan/stride/format/extent/key/blend,
 * "Buffer" covers the base address registers.
 */
#define WC_VUPD_UNDERLAY_REG		(1u << 16)
#define WC_VUPD_UNDERLAY_BUF		(1u << 17)
#define WC_VUPD_MAIN_REG		(1u << 18)
#define WC_VUPD_MAIN_BUF		(1u << 19)
#define WC_VUPD_OVERLAY_REG		(1u << 20)
#define WC_VUPD_OVERLAY_BUF		(1u << 21)
#define WC_VUPD_CURSOR_REG		(1u << 22)
#define WC_VUPD_CURSOR_BUF		(1u << 23)
#define WC_VUPD_WID_REG			(1u << 24)
#define WC_VUPD_WID_BUF			(1u << 25)

/* VideoLUTControl: two 256x10 LUTs; bit 16 picks which one the CPU writes. */
#define WC_VLUT_CPU_BANK1		(1u << 16)
#define WC_VLUT_EXTEND			(1u << 17)

/*
 * DDC is bit-banged through VideoDDCControl.  The pads are open drain and there
 * is no direction register: an output bit high means released.  Head selection
 * is purely by base address, so each head has its own DDC bus.
 */
#define WC_DDC_SCL_OUT			(1u << 0)
#define WC_DDC_SDA_OUT			(1u << 1)
#define WC_DDC_SCL_IN			(1u << 2)
#define WC_DDC_SDA_IN			(1u << 3)
#define WC_DDC_HALF_PERIOD_US		17	/* ~29 kHz, as the vendor drives it */

/*
 * Board serial bus -- a second, board-wide I2C bus carrying the EEPROM
 * controller, the TMDS transmitters and the PCA9557 board-control expander.
 * It shares pins with the hardware ROM controller, so bit 0 has to be set to
 * take manual control and cleared to hand them back.
 */
#define WC_ROM_TIMING			0x5000
#define WC_ROM_COMMAND			0x5008		/* P20 / P25 */
#define WC_ROM_COMMAND_W20		0x23008		/* U21 / U22 */

#define WC_ROMI2C_MANUAL		(1u << 0)
#define WC_ROMI2C_SCL_IN		(1u << 6)
#define WC_ROMI2C_SDA_IN		(1u << 7)
#define WC_ROMI2C_SCL_OUT		(1u << 8)
#define WC_ROMI2C_SDA_OUT		(1u << 9)

/* 8-bit write addresses on the board serial bus. */
#define WC_I2C_PCA9557			0x30
#define WC_I2C_TMDS_PRIMARY		0x70
#define WC_I2C_TMDS_SECONDARY		0x72

/* PCA9557 output port register 1: bit 5 selects which head owns the board bus. */
#define WC_PCA9557_OUTPUT_REG		0x01
#define WC_PCA9557_CONFIG_REG		0x03
#define WC_PCA9557_HEAD_SELECT		(1u << 5)
#define WC_PCA9557_GENLOCK_OUT		(1u << 6)

/* SiI164 / TFP410 register map, as the vendor programs it. */
#define WC_TMDS_VENDOR_LO		0x00
#define WC_TMDS_DEVICE_LO		0x02
#define WC_TMDS_CTL1			0x08
#define WC_TMDS_CTL2			0x09
#define WC_TMDS_CTL3			0x0a
#define WC_TMDS_CFG_0C			0x0c
#define WC_TMDS_CFG_0D			0x0d
#define WC_TMDS_CFG_0F			0x0f
#define WC_TMDS_DUALLINK_PRESENT	(1u << 6)	/* read back from 0x0c */

#define WC_TMDS_CTL1_ENABLE		0x3b	/* PD#, rising edge, 12-bit DDR bus */
#define WC_TMDS_CTL1_LINK_DOWN		0x3a	/* same, second link powered down */
#define WC_TMDS_CTL1_DISABLE		0x00
#define WC_TMDS_CTL2_VALUE		0x01
#define WC_TMDS_CTL2_MASTER		0x11
#define WC_TMDS_CTL3_VALUE		0x90
#define WC_TMDS_0C_VALUE		0x89
#define WC_TMDS_0D_VALUE		0x80
#define WC_TMDS_0F_VALUE		0x0c

/* Recognised transmitters: {vendor, device}. */
#define WC_TMDS_ID_TFP410_VENDOR	0x014c
#define WC_TMDS_ID_TFP410_DEVICE	0x0410
#define WC_TMDS_ID_SII_VENDOR		0x5448
#define WC_TMDS_ID_SII164_DEVICE	0x0006
#define WC_TMDS_ID_SII1178_DEVICE	0x0008

/* Above this dot clock the transmitter pair runs dual link. */
#define WC_TMDS_DUALLINK_KHZ		165000

/*
 * VideoTiming 0x1b0 -- the timing generator and the per-plane fetch enables.
 * Bit 0 must be set or there is no sync, no blanking and no pixel fetch, and
 * every VideoUpdate poll hangs because the request bits never clear.
 */
#define WC_VTIMING_ENABLE		(1u << 0)
#define WC_VTIMING_MAIN			(1u << 2)
#define WC_VTIMING_OVERLAY		(1u << 3)
#define WC_VTIMING_CURSOR		(1u << 4)
#define WC_VTIMING_WID			(1u << 5)

/*
 * Sync override fields, 2 bits each: 0 = Run, 2 = force low, 3 = force high.
 * DPMS drives these.  Analog outputs use VideoDACControl, digital outputs use
 * VideoDigitalControl0 -- they are NOT in VideoControl.
 */
#define WC_SYNC_RUN			0
#define WC_SYNC_LOW			2
#define WC_SYNC_HIGH			3

#define WC_DAC_POWER			(1u << 0)
#define WC_DAC_BLANK_RED		(1u << 2)
#define WC_DAC_BLANK_GREEN		(1u << 3)
#define WC_DAC_BLANK_BLUE		(1u << 4)
#define WC_DAC_HPOL			(1u << 8)
#define WC_DAC_VPOL			(1u << 9)
#define WC_DAC_HSYNC_SHIFT		10
#define WC_DAC_VSYNC_SHIFT		12
#define WC_DAC_SYNC_MASK		0x00003c00

/* VideoDigitalControl0: the 0x00a00000 strobe field is board-fixed and appears
 * in every value the vendor writes, including "port off". */
#define WC_DP_STROBE			0x00a00000
#define WC_DP_MODE_OFF			0
#define WC_DP_MODE_SINGLE		1
#define WC_DP_MODE_DOUBLE		2
#define WC_DP_HSYNC_ACTIVE_HIGH		(1u << 2)
#define WC_DP_VSYNC_ACTIVE_HIGH		(1u << 3)
#define WC_DP_HSYNC_SHIFT		4
#define WC_DP_VSYNC_SHIFT		6
#define WC_DP_OFF			(WC_DP_STROBE | 0xa0)	/* both syncs forced low */

/* VideoPortControl descriptor: 13 bits, head 0 at [12:0], head 1 at [28:16]. */
#define WC_PORT_FIELD_MASK		0x1fff
#define WC_PORT_ANALOG(p)		(((p) ? 0x400 : 0x200) | 0x40)
#define WC_PORT_DIGITAL_SINGLE(p)	(0x7b2 | ((p) ? 0x0c : 0))
#define WC_PORT_DIGITAL_DUAL(p)		(0x7f1 | ((p) ? 0x0c : 0))

/* LUT: the CPU bank select is bit 16 of VideoLUTWriteAddress, not of
 * VideoLUTControl.  Bit 17 extends an 8-bit value to the LUT width. */
#define WC_VLUT_ADDR_BANK1		(1u << 16)
#define WC_VLUT_ADDR_EXTEND		(1u << 17)
#define WC_VLUT_CTRL_OVERLAY		0x0000050a
#define WC_VLUT_CTRL_RGB10		0x00000202

/* Two unidentified head registers the vendor always writes on a mode set. */
#define WC_VIDEO_UNK010			0x010	/* always 0xff */
#define WC_VIDEO_UNK038			0x038	/* always 1 */
#define WC_VIDEO_BACKGROUND_DEFAULT	0x08020080

/* Dot-clock gate, head-relative, in the 0x320 block. */
#define WC_CLKGATE			0x320
#define WC_CLKGATE_HEAD(h)		((h) ? (1u << 4) : (1u << 3))

/* ClkControl0 selector nibble: head 0 at [19:16], head 1 at [27:24].
 * Nibble bit 3 is a divide-by-2 in the clock output path. */
#define WC_CLKSEL_SHIFT(h)		((h) ? 24 : 16)
#define WC_CLKSEL_MASK(h)		(0xfu << WC_CLKSEL_SHIFT(h))
#define WC_CLKSEL_DIV2			0x8

/*
 * Clock sources.  Head 0 drives PLL1 and head 1 PLL0 divider set D -- PLL0 is
 * chip-wide, so giving both heads set D makes them fight over one PLL.
 * PLL1..3 live at fixed absolute addresses in head 0's window.
 */
#define WC_CLKID_PLL0			2
#define WC_CLKID_PLL1			3
#define WC_CLKID_X2			0x10
#define WC_PLL_ABS(id)			(0x2390 + ((id) - WC_CLKID_PLL1) * 4)
#define WC_PLL_SEL_NIBBLE(id)		((id) - WC_CLKID_PLL0)

/* VGA sequencer, through the legacy-port MMIO alias, unit-relative, 8-bit. */
#define WC_VGA_SEQ_INDEX		0x43c4
#define WC_VGA_SEQ_DATA			0x43c5
#define WC_SR_VGACONTROL		0x05
#define WC_SR_LOCK1			0x06
#define WC_SR_LOCK2			0x07
#define WC_SR_HEADSELECT		0x37
#define WC_SR_UNLOCK1			0x3d
#define WC_SR_UNLOCK2			0xdb
#define WC_SR05_ENABLE_VGA_DISPLAY	(1u << 3)
#define WC_SR37_HEAD(h)			((h) ? 2u : 1u)

/* Vblank bits in ItcInterruptPending.  Always VPU 0's block: on a dual-die
 * board the dies are genlocked and the vendor waits on VPU 0 for both.
 * fam is WildcatFamily; 2 = P25, which moved these bits. */
#define WC_VBLANK_BIT(fam, h) \
	((fam) == 2 ? ((h) ? 0x8000u : 0x4000u) \
		    : ((h) ? 0x1000u : 0x0800u))
#define WC_VBLANK_BOTH(fam)		(WC_VBLANK_BIT(fam, 0) | WC_VBLANK_BIT(fam, 1))

/* Free-running microsecond counter used for settle delays. */
#define WC_TIMER_P20			0x00100
#define WC_TIMER_U21			0x20200
#define WC_TIMER_P25			0x00200

/* --- PLLs (head-relative) --------------------------------------------------- */

#define WC_PLL0SELECT			0x37c
#define WC_PLL0CONTROL(n)		(0x380 + (n) * 4)	/* A..D */
#define WC_PLLCONTROL(n)		(0x38c + (n) * 4)	/* PLL1..4 */
#define WC_CLKCONTROL0			0x3b0
#define WC_CLKCONTROL1			0x3b4

/*
 * Fout = M * Fref / (N * 2^P), packed {ctrl[7:0], N[15:8], M[23:16], P[26:24]}.
 * Divider sets A and B are reserved for the VGA core, so we use D.
 */
#define WC_PLL_ENABLE			(1u << 0)
#define WC_PLL_REFSEL_SHIFT		1
#define WC_PLL_REFSEL_INTERNAL		0	/* 14.318 MHz */
#define WC_PLL_REFSEL_EXTERNAL		1	/* 54 MHz */
#define WC_PLL_REFSEL_PCLK		2
#define WC_PLL_LOCKED			(1u << 3)	/* read-only */
#define WC_PLL_RESET			(1u << 4)

#define WC_PLL0SEL_SET_SHIFT		24
#define WC_PLL0SEL_SET_D		3

#define WC_PLL_REF_INTERNAL_KHZ		14318
#define WC_PLL_REF_EXTERNAL_KHZ		54000

#define WC_PLL_M_MIN			4
#define WC_PLL_M_MAX			128
#define WC_PLL_N_MIN			1
#define WC_PLL_N_MAX			16
#define WC_PLL_P_MAX			3
#define WC_PLL_VCO_MIN_KHZ		120000
#define WC_PLL_VCO_MAX_KHZ		800000
#define WC_PLL_PFD_MIN_KHZ		1190
#define WC_PLL_PFD_MAX_KHZ		14320

/* --- host command ring (unit + GPIO driver/user pages) ---------------------- */

#define WC_BUSINT_IMSGREADY_DRV		0x20000
#define WC_BUSINT_IMSGHDR		0x20008
#define WC_BUSINT_IMSGDATA(i)		(0x20010 + (i) * 8)	/* i = 0..3 */
#define WC_BUSINT_SCHEDULER_USR		0x20060
#define WC_BUSINT_MAGICWRPTR_USR	0x20068
#define WC_BUSINT_SUSPEND_USR		0x20070
#define WC_BUSINT_HOSTFILTERCONTROL	0x20138

#define WC_BUSINT_CBUFENABLEBUSY(n)	(0x20d00 + (n) * 8)
#define WC_BUSINT_CBUFADDR(n)		(0x20e00 + (n) * 8)
#define WC_BUSINT_CMDIDTEST(n)		(0x20f00 + (n) * 8)
#define WC_BUSINT_CBUFWRPTR(n)		(0x21010 + (n) * 0x1000)
#define WC_BUSINT_CBUFRDPTR(n)		(0x21018 + (n) * 0x1000)
#define WC_BUSINT_COMMANDID(n)		(0x21020 + (n) * 0x1000)
#define WC_BUSINT_SYNCID(n)		(0x21028 + (n) * 0x1000)
#define WC_BUSINT_FEEDBACKID(n)		(0x21030 + (n) * 0x1000)

/* CBufAddr takes the ring base as a 64-byte tile address. */
#define WC_CBUF_ADDR_SHIFT		6
/* Write pointer is a dword index in [23:0]; [31:24] carries an anti-corruption key. */
#define WC_CBUF_PTR_MASK		0x00ffffff
#define WC_CBUF_WRPTR_MAGIC		(0x76u << 24)

/*
 * Context bring-up, from mia2InitCB.  The chip discards write-pointer updates
 * whose magic does not match MagicWrPtrUsr, and SuspendUsr holds one suspend bit
 * per user context -- 0xfffe runs context 0 and parks the other fifteen.
 */
#define WC_SCHEDULER_USR_INIT		0xfffffff3
#define WC_SUSPEND_USR_INIT		0x0000fffe
#define WC_HOSTFILTER_INIT		0xffffffff

#define WC_RING_SIZE			(64 * 1024)
#define WC_RING_DWORDS			(WC_RING_SIZE / 4)
#define WC_RING_ALIGN			4096

/* --- memory controller (unit + 0x3000) -------------------------------------- */

#define WC_MEM_SPINLOCK			0x3000
#define WC_MEM_TRANSLATION		0x3008
#define WC_MEM_SUSPEND			0x3010
#define WC_MEM_STATUS			0x3018
#define WC_MEM_RESTART			0x3020
#define WC_MEM_KILL			0x3028
#define WC_MEM_TABLEBASE_GP		0x3060
#define WC_MEM_TABLELIMIT_GP		0x3068
#define WC_MEM_TABLEBASE_BYPASS		0x3070
#define WC_MEM_TABLELIMIT_BYPASS	0x3078
#define WC_MEM_TABLEBASE_GPIO		0x3080
#define WC_MEM_TABLELIMIT_GPIO		0x3088

/* --- bypass aperture region descriptors (unit + 0x6000) --------------------- */

/*
 * The PCI bypass aperture converts between the CPU's linear view and the tiled
 * surface layout, per region.  Four tables, entry n at base + n * 0x100; the
 * firmware leaves region 0 cut for its own console and a DDX has to re-cut it
 * for the mode, or every scanline the CPU writes lands skewed.
 */
#define WC_BYPASS_FORMAT(n)		(WC_RGN_BYPASS + 0x200 + (n) * 0x100)
#define WC_BYPASS_START(n)		(WC_RGN_BYPASS + 0x240 + (n) * 0x100)
#define WC_BYPASS_END(n)		(WC_RGN_BYPASS + 0x280 + (n) * 0x100)
#define WC_BYPASS_WIDTH(n)		(WC_RGN_BYPASS + 0x2c0 + (n) * 0x100)

/* Width is in 16-px tiles.  The format word is the value the firmware programs
 * for a 32-bpp de-tiled window; the field layout is not otherwise known. */
#define WC_BYPASS_FMT_8888		0xff000105

/* --- surface geometry ------------------------------------------------------- */

/*
 * A tile is 16 px x 4 lines = 64 bytes holding ONE 8-bit component plane; a
 * B-bytes-per-pixel block spans B consecutive tiles.  There is no linear layout
 * for engine surfaces, so pitch is quantised to the tile grid with no slack.
 */
#define WC_TILE_WIDTH			16
#define WC_TILE_HEIGHT			4
#define WC_TILE_BYTES			64

#define WC_TILES_ACROSS(w)		(((w) + WC_TILE_WIDTH - 1) / WC_TILE_WIDTH)
#define WC_PITCH_BYTES(w, bpp_bytes)	(WC_TILES_ACROSS(w) * (bpp_bytes) * WC_TILE_BYTES)

/* 13-bit coordinates throughout the pixel path; only the destination tile field
 * reaches further. */
#define WC_COORD_MAX			8191
#define WC_DST_WIDTH_MAX		16384
#define WC_SRC_WIDTH_MAX		8192

#define WC_FB_BASE_ALIGN_P20		(32 * 1024)
#define WC_FB_BASE_ALIGN_OTHER		(16 * 1024)
#define WC_FB_PAD_BEFORE_FRONT		(128 * 1024)

#endif /* WILDCAT_REG_H */
