#  Copyright 2026 René Rebe <rene@exactco.de>
#
#  This program is free software; you can redistribute it and/or modify
#  it under the terms of the GNU General Public License version 2 as
#  published by the Free Software Foundation.

AC_PREREQ([2.60])
AC_INIT([xf86-video-wildcat],
        [0.1.0],
        [https://github.com/rxrbln/xf86-video-wildcat/issues],
        [xf86-video-wildcat])

AC_CONFIG_SRCDIR([Makefile.am])
AC_CONFIG_HEADERS([config.h])
AC_CONFIG_AUX_DIR(.)
AC_CONFIG_MACRO_DIR([m4])

AM_INIT_AUTOMAKE([foreign dist-bzip2])
AM_MAINTAINER_MODE

m4_ifndef([XORG_MACROS_VERSION],
          [m4_fatal([must install xorg-macros 1.8 or later before running autoconf/autogen])])
XORG_MACROS_VERSION(1.8)
XORG_DEFAULT_OPTIONS

AC_DISABLE_STATIC
AC_PROG_LIBTOOL

AH_TOP([#include "xorg-server.h"])

AC_ARG_WITH(xorg-module-dir,
            AS_HELP_STRING([--with-xorg-module-dir=DIR],
                           [Default xorg module directory [[default=$libdir/xorg/modules]]]),
            [moduledir="$withval"],
            [moduledir="$libdir/xorg/modules"])

XORG_DRIVER_CHECK_EXT(RANDR, randrproto)
XORG_DRIVER_CHECK_EXT(RENDER, renderproto)
XORG_DRIVER_CHECK_EXT(XV, videoproto)

PKG_CHECK_MODULES(XORG, [xorg-server >= 1.10 xproto fontsproto $REQUIRED_MODULES])
PKG_CHECK_MODULES(PCIACCESS, [pciaccess >= 0.10])

AC_HEADER_STDC

# XAA was removed from Xorg 1.13+; build the XAA backend only where it exists.
save_CPPFLAGS="$CPPFLAGS"
CPPFLAGS="$CPPFLAGS $XORG_CFLAGS"
AC_CHECK_HEADERS([xaa.h], [], [], [#include "xorg-server.h"])
CPPFLAGS="$save_CPPFLAGS"

AC_SUBST([XORG_CFLAGS])
AC_SUBST([PCIACCESS_CFLAGS])
AC_SUBST([moduledir])

DRIVER_NAME=wildcat
AC_SUBST([DRIVER_NAME])

AC_CONFIG_FILES([
                Makefile
                src/Makefile
                man/Makefile
])
AC_OUTPUT
