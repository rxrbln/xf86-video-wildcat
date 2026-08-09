#  Copyright 2026 René Rebe <rene@exactco.de>
#
#  This program is free software; you can redistribute it and/or modify
#  it under the terms of the GNU General Public License version 2 as
#  published by the Free Software Foundation.

AM_CFLAGS = @XORG_CFLAGS@ @PCIACCESS_CFLAGS@

wildcat_drv_la_LTLIBRARIES = wildcat_drv.la
wildcat_drv_la_LDFLAGS = -module -avoid-version
wildcat_drv_ladir = @moduledir@/drivers

wildcat_drv_la_SOURCES = \
	wildcat_driver.c \
	wildcat_pll.c \
	wildcat_mode.c \
	wildcat_crtc.c \
	wildcat_ddc.c \
	wildcat_vga.c \
	wildcat_tmds.c \
	wildcat_cursor.c \
	wildcat_video.c \
	wildcat_ring.c \
	wildcat_exa.c \
	wildcat_xaa.c \
	wildcat.h \
	wildcat_reg.h \
	wildcat_tags.h
