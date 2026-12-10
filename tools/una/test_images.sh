#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 The unapebble authors
# SPDX-License-Identifier: Apache-2.0
#
# Builds the firmware's test images and packs each into an .ota with its ELF:
#
#   traced     the release build with the boot trace on the boot path
#   firstboot  the traced build, formatting the file system at every boot,
#              as at a watch's first (where the tree has the option)
#   lab        the experiments firmware, which shows the last boot's trace
#
#   tools/una/test_images.sh OUT VERSION
#
# Run from the repository root, with pbl and the toolchain on the PATH. The
# CIs run it for test-* tags (docs/boards/unawatch/index.md, "Test builds").

set -euo pipefail

out=${1:?output folder}
version=${2:?version}
mkdir -p "$out"

build() { # name board args...
    local name=$1 board=$2
    shift 2
    echo "::group::$name"
    pbl configure -b "build-$name" --board "$board" "$@"
    pbl build -b "build-$name"
    python3 tools/una/pack_ota.py "build-$name/pebbleos_resources.bin" --max-size 0x3a0000 \
        -v "$version-$name" -o "$out/unapebble_${name}_$version.ota"
    cp "build-$name/pebbleos.elf" "$out/unapebble_${name}_$version.elf"
    echo "::endgroup::"
}

trace=(-DCONFIG_RELEASE=y -DCONFIG_BOOT_TRACE=y -DCONFIG_BOOT_TRACE_BOOT_PATH=y)

build traced unawatch "${trace[@]}"
if grep -q '^config FS_PFS_FORMAT_AT_BOOT$' subsys/fs/Kconfig; then
    build firstboot unawatch "${trace[@]}" -DCONFIG_FS_PFS_FORMAT_AT_BOOT=y
fi
build lab unawatch/lab
