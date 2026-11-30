#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 The unapebble authors
# SPDX-License-Identifier: Apache-2.0
#
# Checks the C files changed since BASE with clang-format, the version pinned
# in requirements.txt, as upstream's compliance check does for the whole tree.
# Only changed files are checked, so upstream's code is never reformatted
# here; .clang-format-ignore still applies.
#
#   tools/una/check-format.sh [BASE]     (default: merge-base with origin/main)
#
# FIX=1 rewrites the files instead of failing.

set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

base=${1:-$(git merge-base origin/main HEAD)}
want=$(sed -n 's/^clang-format==//p' requirements.txt)
have=$(clang-format --version | sed -n 's/.*clang-format version \([0-9.]*\).*/\1/p')
if [[ $have != "$want" ]]; then
    echo "clang-format $have found, requirements.txt pins $want" >&2
    exit 1
fi

mapfile -t files < <(git diff --name-only --diff-filter=d "$base" HEAD -- '*.c' '*.h')
if ((${#files[@]} == 0)); then
    echo "No C files changed since $(git rev-parse --short "$base")."
    exit 0
fi
echo "Checking ${#files[@]} C file(s) changed since $(git rev-parse --short "$base")."

if [[ -n ${FIX:-} ]]; then
    clang-format -i "${files[@]}"
else
    clang-format --dry-run --Werror "${files[@]}"
fi
