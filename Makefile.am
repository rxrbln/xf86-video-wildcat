#  Copyright 2026 René Rebe <rene@exactco.de>
#
#  This program is free software; you can redistribute it and/or modify
#  it under the terms of the GNU General Public License version 2 as
#  published by the Free Software Foundation.

AUTOMAKE_OPTIONS = foreign
SUBDIRS = src man

MAINTAINERCLEANFILES = ChangeLog INSTALL

EXTRA_DIST = README.md docs

.PHONY: ChangeLog INSTALL

INSTALL:
	$(INSTALL_CMD)

ChangeLog:
	$(CHANGELOG_CMD)

dist-hook: ChangeLog INSTALL
