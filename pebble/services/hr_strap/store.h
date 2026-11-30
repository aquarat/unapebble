/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stddef.h>

#include <pbl/services/hr_strap.h>

//! The straps remembered, in the file /hrstraps: a magic, a count and HR_STRAP_MAX_REMEMBERED
//! devices, replaced whole on each change.

#define HR_STRAP_STORE_PATH "/hrstraps"

//! Read the straps remembered into @p out: how many, 0 without a file or with a damaged one.
size_t hr_strap_store_load(HrStrapDevice *out, size_t max);

//! Write the @p count straps remembered: 0, or a negative errno.
int hr_strap_store_save(const HrStrapDevice *devices, size_t count);
