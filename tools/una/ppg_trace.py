#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The unapebble authors
# SPDX-License-Identifier: Apache-2.0
"""Turn the PAH8316 driver's `ppg trace on` log lines into per-sample CSV, with each batch's
variation about its trend (as the driver's pulse gate computes it).

    console.py --follow --for 60 > trace.log
    ppg_trace.py trace.log -o trace.csv
"""

import argparse
import math
import re
import sys

LINE = re.compile(r" ppg (\d+) c(\d+) d(\d+)((?: -?\d+)+)")


def parse(path):
    """Batches in order: {channel: (dac, [samples])}."""
    batches = {}
    order = []
    with open(path, errors="replace") as f:
        for line in f:
            m = LINE.search(line)
            if not m:
                continue
            b, ch, dac = int(m[1]), int(m[2]), int(m[3])
            if b not in batches:
                batches[b] = {}
                order.append(b)
            d, s = batches[b].get(ch, (dac, []))
            s.extend(int(v) for v in m[4].split())
            batches[b][ch] = (dac, s)
    return [(b, batches[b]) for b in order]


def variation_ppm(s):
    n = len(s)
    if n < 3:
        return 0
    xs = range(n)
    sx, sy = sum(xs), sum(s)
    sxx = sum(x * x for x in xs)
    sxy = sum(x * y for x, y in zip(xs, s))
    slope = (n * sxy - sx * sy) / (n * sxx - sx * sx)
    mean = sy / n
    ss = sum((y - (mean + slope * (x - sx / n))) ** 2 for x, y in zip(xs, s))
    return 1e6 * math.sqrt(ss / n) / mean


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("log")
    ap.add_argument("-o", "--out")
    a = ap.parse_args()
    batches = parse(a.log)
    out = open(a.out, "w") if a.out else None
    if out:
        out.write("batch,index,dac,channels...\n")
    for b, chans in batches:
        chs = sorted(chans)
        n = min(len(chans[c][1]) for c in chs)
        total = [sum(chans[c][1][i] for c in chs) for i in range(n)]
        print(f"batch {b}: {n} samples, dac {[chans[c][0] for c in chs]}, "
              f"variation {variation_ppm(total):.0f} ppm")
        if out:
            for i in range(n):
                out.write(f"{b},{i},{chans[chs[0]][0]}," +
                          ",".join(str(chans[c][1][i]) for c in chs) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
