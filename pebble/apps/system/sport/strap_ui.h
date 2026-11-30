/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <applib/graphics/gtypes.h>

//! Heart rate straps: the straps remembered, and pairing one from a scan. With
//! CONFIG_SERVICE_HR_STRAP only.
void sport_strap_ui_push(GColor accent);

//! Close the straps' windows, if open.
void sport_strap_ui_close(void);
