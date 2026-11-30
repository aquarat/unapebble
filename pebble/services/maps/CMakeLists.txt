# SPDX-FileCopyrightText: 2026 The unapebble authors
# SPDX-License-Identifier: Apache-2.0

pbl_library()
pbl_library_sources(format.c proto.c service.c store.c)
pbl_library_sources_ifdef(CONFIG_SERVICE_MAPS_USB usb.c)
pbl_library_sources_ifdef(CONFIG_SERVICE_MAPS_SHELL shell.c)
