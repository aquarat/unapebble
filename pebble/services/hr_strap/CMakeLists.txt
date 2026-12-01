# SPDX-FileCopyrightText: 2026 The unapebble authors
# SPDX-License-Identifier: Apache-2.0

pbl_library()
pbl_library_sources(parse.c service.c store.c)
pbl_library_sources_ifdef(CONFIG_SERVICE_HR_STRAP_SHELL shell.c)
