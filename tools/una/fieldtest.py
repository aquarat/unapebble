#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The unapebble authors
# SPDX-License-Identifier: Apache-2.0
"""Download the UNA Watch's field test logs and summarise them.

Over PebbleOS's console on USB (the USB Developer setting, or a debug build), or a bridge.py on
TCP, like workouts.py. Standard library only; console.py and tether.py next to it in
tools/una/tether. The watch side is pebble/apps/system/field_test: shell.c (the fieldtest
command), app.c and tests.c (what each test logs), trace.h (the PPG trace's format).

    fieldtest.py list
    fieldtest.py get                       # every file not downloaded yet, to the current directory
    fieldtest.py get -o ~/ft --summary     # and summarise the logs
    fieldtest.py get ft007-hr.csv --force  # one, again
    fieldtest.py rm ft007-hr.csv
    fieldtest.py rm all
    fieldtest.py summary ft007-hr.csv ft008-hrv.csv
    fieldtest.py csv ft007-hr.csv -o split  # one CSV file per kind of sample, intervals, events
    fieldtest.py trace ft007-hr.ppg         # the PPG trace as CSV, and its accelerometer samples
    fieldtest.py --tcp 127.0.0.1:4501 list
"""

import argparse
import base64
import collections
import csv
import datetime
import itertools
import math
import os
import re
import statistics
import struct
import sys
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "tether"))
import console

CHUNK = 16384
RETRIES = 3
DATA = re.compile(r"^D ([0-9a-f]{8}) ([A-Za-z0-9+/=]+)$")
END = re.compile(r"^E (\S+) (-?\d+) ([0-9a-f]{8}) (\d+) ([0-9a-f]{8})$")
HEAD = re.compile(r"^(\d+) files, (\d+) KiB free")
ROW = re.compile(r"^(ft\d{3}-\S+) (\d+) (-?\d+)$")

# The watch's own figures (tests.c, stats.h)
SETTLE_MS = 20000
HR_SETTLE_MS = 5000
HRV_MIN_MS = 300
HRV_MAX_MS = 2000
HRV_STEP_PCT = 20
VAR_GATE_PPM = 300
M_PER_E7 = 0.0111319
POWER_PHASES = ("idle", "strap", "wrist", "both", "gnss_search", "gnss_fix")
# CompassStatus, as the watch logs it
COMPASS_STATUS = {-1: "unavailable", 0: "not calibrated", 1: "calibrating", 2: "calibrated"}

TRACE_MAGIC = b"FTPPG1\n\0"
TRACE_HEADER = struct.Struct("<BBHHHII4B")
PPG_PERIOD_MS = {1: 40, 2: 50}
ACCEL_PERIOD_MS = 40


def is_error(line):
    return line.startswith(("error:", "ERR")) or "no file" in line


class Watch:
    def __init__(self, con):
        self.con = con

    def run(self, command, timeout=30.0):
        out, ok = self.con.run(command, timeout)
        if not ok:
            raise SystemExit(f"fieldtest: no answer to '{command}'")
        return out

    def list(self):
        """(files, KiB free): files as dicts of name, size and used."""
        files = []
        free = None
        for line in self.run("fieldtest list").splitlines():
            line = line.strip()
            m = HEAD.match(line)
            if m:
                free = int(m[2])
                continue
            m = ROW.match(line)
            if m:
                files.append({"name": m[1], "size": int(m[2]), "used": int(m[3])})
        return files, free

    def chunk(self, name, offset, length):
        """(bytes used, bytes) of a range of a file, checked."""
        out = self.run(f"fieldtest get {name} {offset} {length}", timeout=60.0)
        data = bytearray()
        end = None
        for line in out.splitlines():
            line = line.strip()
            m = DATA.match(line)
            if m:
                if int(m[1], 16) != offset + len(data):
                    raise ValueError(f"gap at {offset + len(data):#x}")
                data += base64.b64decode(m[2], validate=True)
                continue
            m = END.match(line)
            if m:
                end = m
            elif is_error(line):
                raise SystemExit(f"fieldtest: {line}")
        if end is None:
            raise ValueError("no end line")
        used, start, sent, crc = (
            int(end[2]),
            int(end[3], 16),
            int(end[4]),
            int(end[5], 16),
        )
        if end[1] != name or start != offset:
            raise ValueError(f"end line for {end[1]} at {start:#x}")
        if used < 0:
            raise SystemExit(f"fieldtest: the watch could not read {name} ({used})")
        if sent != len(data) or zlib.crc32(data) != crc:
            raise ValueError("CRC-32 mismatch")
        return used, bytes(data)

    def fetch(self, name):
        data = bytearray()
        used = None
        while used is None or len(data) < used:
            for attempt in range(RETRIES + 1):
                try:
                    used, part = self.chunk(name, len(data), CHUNK)
                    break
                except ValueError as e:
                    if attempt == RETRIES:
                        raise SystemExit(f"fieldtest: {name} at {len(data):#x}: {e}")
            if not part and len(data) < used:
                raise SystemExit(f"fieldtest: {name}: short file")
            data += part
        return bytes(data)

    def rm(self, name):
        out = self.run(f"fieldtest rm {name}")
        for line in out.splitlines():
            if is_error(line.strip()):
                raise SystemExit(f"fieldtest: {line.strip()}")
        return out


# --- The log ------------------------------------------------------------------------------------

Span = collections.namedtuple("Span", "t end index name")
Event = collections.namedtuple("Event", "t what detail")
Interval = collections.namedtuple("Interval", "t source ms extra")


def num(v):
    try:
        return int(v)
    except ValueError:
        return v


class Log:
    """A parsed log. Times (t) are ms since the start, continued across a resume."""

    def __init__(self):
        self.comments = []
        self.info = {}
        self.steps = []
        self.columns = {}
        self.samples = {}
        self.events = []
        self.rr = []
        self.results = {}
        self.unknown = 0
        self.bad = 0
        self.truncated = False
        self.last_t = 0
        self.resumes = []

    def first(self, key, default=None):
        v = self.info.get(key)
        return v[0] if v else default

    def x(self, key, default=None):
        """The watch's result: the last one of that key."""
        v = self.results.get(key)
        return v[-1] if v else default

    def spans(self):
        out = []
        for i, (t, index, name) in enumerate(self.steps):
            end = self.steps[i + 1][0] if i + 1 < len(self.steps) else self.last_t + 1
            out.append(Span(t, max(end, t), index, name))
        return out

    def span(self, name):
        found = [s for s in self.spans() if s.name == name]
        return found[-1] if found else None

    def rows(self, kind, span=None):
        rows = self.samples.get(kind, [])
        if span is None:
            return rows
        return [r for r in rows if in_span(r, span)]

    def kind_rows(self, kinds, span=None):
        """The rows of the first of the kinds the log has."""
        for kind in kinds:
            if self.samples.get(kind):
                return self.rows(kind, span)
        return []

    def events_of(self, what):
        return [e for e in self.events if e.what == what]


def in_span(row, span):
    if isinstance(row.get("step"), int):
        return row["step"] == span.index
    return span.t <= row["_t"] < span.end


def parse_log(data):
    """A Log from the text of a log file (str, bytes or a list of complete lines)."""
    if isinstance(data, list):
        data = "".join(line if line.endswith("\n") else line + "\n" for line in data)
    if isinstance(data, (bytes, bytearray)):
        data = bytes(data).rstrip(b"\xff").decode("utf-8", errors="replace")
    log = Log()
    lines = data.split("\n")
    if lines[-1] == "":
        lines.pop()
    else:
        # Cut short: the last line is not whole
        log.truncated = True
        lines.pop()
    offset = 0
    for line in lines:
        if not line:
            continue
        f = line.split(",")
        kind = f[0]
        try:
            if kind.startswith("#"):
                log.comments.append(line)
            elif kind == "C" and len(f) >= 3:
                log.columns[f[1]] = f[2:]
            elif kind == "S" and len(f) >= 3:
                cols = log.columns.get(f[1]) or ["ms"] + [
                    f"v{i}" for i in range(1, len(f) - 2)
                ]
                row = dict(zip(cols, (num(v) for v in f[2:])))
                if len(f) - 2 > len(cols):
                    row["_extra"] = f[2 + len(cols) :]
                row["_t"] = offset + int(f[2])
                log.samples.setdefault(f[1], []).append(row)
                log.last_t = max(log.last_t, row["_t"])
            elif kind in ("I", "P", "E", "R", "X") and len(f) >= 3:
                ms = int(f[1])
                rest = ",".join(f[3:])
                if kind == "I" and f[2] == "resumed":
                    offset = resume_offset(log, rest)
                    log.resumes.append(offset)
                t = offset + ms
                log.last_t = max(log.last_t, t)
                if kind == "I":
                    log.info.setdefault(f[2], []).append(rest)
                elif kind == "P":
                    log.steps.append((t, int(f[2]), rest))
                elif kind == "E":
                    log.events.append(Event(t, f[2], rest))
                elif kind == "R":
                    log.rr.append(Interval(t, f[2], int(f[3]), num(",".join(f[4:]))))
                else:
                    log.results.setdefault(f[2], []).append(rest)
            else:
                log.unknown += 1
        except (ValueError, IndexError):
            log.bad += 1
    return log


def resume_offset(log, utc):
    """Where the times after a resume start: by the clock, or just after the last."""
    after = log.last_t + 1000
    try:
        start = int(log.first("utc", "0"))
        gap = (int(utc) - start) * 1000
    except ValueError:
        return after
    return gap if start > 0 and gap >= after else after


# --- Statistics ---------------------------------------------------------------------------------


def diff_stats(pairs):
    """(n, MAD, bias) of a - b over the pairs where both are nonzero."""
    d = [a - b for a, b in pairs if a and b]
    if not d:
        return 0, None, None
    return len(d), sum(abs(v) for v in d) / len(d), sum(d) / len(d)


def hrv_filter(intervals, lo=HRV_MIN_MS, hi=HRV_MAX_MS, step_pct=HRV_STEP_PCT):
    """([(ms, adjacent to the previous accepted)], rejected): in range, no jump over step_pct
    from the one before in a run. As on the watch, a rejection ends the run: the next interval in
    range starts a new one, not compared with the last accepted."""
    out = []
    last = None
    adjacent = False
    rejected = 0
    for ms in intervals:
        ok = lo <= ms <= hi and (
            not adjacent or last is None or abs(ms - last) * 100 <= last * step_pct
        )
        if not ok:
            rejected += 1
            adjacent = False
            continue
        out.append((ms, adjacent))
        last = ms
        adjacent = True
    return out, rejected


def hrv_stats(intervals):
    acc, rejected = hrv_filter(intervals)
    total = len(acc) + rejected
    st = {
        "n": len(acc),
        "rejected": rejected,
        "rejected_pct": 100 * rejected / total if total else 0.0,
        "mean": None,
        "sdnn": None,
        "rmssd": None,
        "successive": 0,
    }
    if not acc:
        return st
    v = [ms for ms, _ in acc]
    st["mean"] = sum(v) / len(v)
    st["sdnn"] = statistics.stdev(v) if len(v) > 1 else 0.0
    sq = [(v[i] - v[i - 1]) ** 2 for i in range(1, len(v)) if acc[i][1]]
    st["successive"] = len(sq)
    st["rmssd"] = math.sqrt(sum(sq) / len(sq)) if sq else None
    return st


def median(values):
    """The lower median, as the watch takes it."""
    return statistics.median_low(values) if values else None


def percentile(values, p):
    if not values:
        return None
    v = sorted(values)
    return v[round(p / 100 * (len(v) - 1))]


def power_phases(log):
    """Per step: samples, mean current and mean average current in uA, from SETTLE_MS into the
    step; the GNSS search without the seconds with a fix."""
    kind = "power" if log.samples.get("power") else "base"
    out = []
    for span in log.spans():
        rows = [
            r
            for r in log.rows(kind, span)
            if r["_t"] - span.t >= SETTLE_MS
            and not (span.name == "gnss_search" and r.get("fix"))
            and isinstance(r.get("cur_ua"), int)
        ]
        out.append(
            {
                "name": span.name,
                "n": len(rows),
                "cur_ua": sum(r["cur_ua"] for r in rows) / len(rows) if rows else None,
                "avg_ua": sum(r.get("avg_ua", 0) for r in rows) / len(rows)
                if rows
                else None,
                "kind": kind,
            }
        )
    return out


def axis_matches(axis, x, y, z):
    """As ft_axis_matches: gravity at least 0.9 g along the axis ("+x" ... "-z")."""
    if not isinstance(axis, str) or len(axis) != 2 or axis[1] not in "xyz":
        return False
    v = {"x": x, "y": y, "z": z}[axis[1]] * (1 if axis[0] == "+" else -1)
    len2 = x * x + y * y + z * z
    return len2 > 0 and v > 0 and v * v * 100 >= len2 * 81


def angle_diff(a, b):
    d = (a - b) % 360
    return d - 360 if d >= 180 else d


# --- Summaries ----------------------------------------------------------------------------------


def mmss(ms):
    s = int(ms // 1000)
    return (
        f"{s // 3600}:{s // 60 % 60:02}:{s % 60:02}"
        if s >= 3600
        else f"{s // 60}:{s % 60:02}"
    )


def f1(v, scale=1.0, nd=1):
    return "-" if v is None else f"{v * scale:.{nd}f}"


def xs(log, key, scale=None, nd=1):
    """The watch's result, scaled (x10 keys: /10)."""
    v = log.x(key)
    if v is None:
        return "-"
    if scale is None:
        scale = 0.1 if key.endswith("_x10") else 1.0
    try:
        n = int(v)
    except ValueError:
        return v
    if n < 0 and (key.startswith("ttff_") or key.endswith("spread_m_x10")):
        return "-"  # none: no fix
    return str(n) if scale == 1.0 else f"{n * scale:.{nd}f}"


def iso(utc):
    try:
        t = int(utc)
    except (TypeError, ValueError):
        return "?"
    if t <= 0:
        return "?"
    return datetime.datetime.fromtimestamp(t, datetime.UTC).strftime(
        "%Y-%m-%dT%H:%M:%SZ"
    )


def header(log, name):
    out = [
        (
            f"{name}: {log.first('test', '?')} test, run {log.first('run', '?')}, "
            f"firmware {log.first('firmware', '?')}, started {iso(log.first('utc'))}"
        )
    ]
    plugged = log.first("plugged")
    forced = log.first("dev_usb_forced")
    follows = log.first("dev_usb_follows_vbus")
    plugged_s = sum(1 for r in log.rows("base") if r.get("plugged") == 1)
    out.append(
        f"  battery {log.first('battery_pct', '?')}%, plugged at start {plugged or '?'}, "
        f"dev_usb_forced {forced if forced is not None else 'n/a'}, "
        f"follows_vbus {follows if follows is not None else 'n/a'}"
        + (f", plugged for {plugged_s} s" if plugged_s else "")
    )
    # Forced on without following VBUS, the USB stays powered on battery
    if plugged == "1" or plugged_s:
        out.append(
            "  WARNING: plugged in: the charger feeds the watch, power not representative"
        )
    elif forced == "1" and follows != "1":
        out.append(
            "  WARNING: developer USB kept on unplugged: power not representative"
        )
    stopped = log.events_of("stopped")
    completed = log.x("completed")
    if stopped:
        state = f"stopped in {stopped[-1].detail}"
    elif completed == "1":
        state = "completed"
    elif completed == "0":
        state = "stopped"
    else:
        state = "no end: cut short, or still running"
    dur = f"{mmss(log.last_t)}"
    if log.x("duration_s") is not None:
        dur += f" (watch {log.x('duration_s')} s since the last start)"
    out.append(
        f"  {state}, {dur}" + (f", resumed {len(log.resumes)}x" if log.resumes else "")
    )
    notes = []
    if log.truncated:
        notes.append("last line cut short")
    if log.x("log_full") == "1":
        notes.append("log full")
    if log.bad:
        notes.append(f"{log.bad} unreadable lines")
    if log.unknown:
        notes.append(f"{log.unknown} unknown records")
    if notes:
        out.append("  note: " + ", ".join(notes))
    return out


def summary_hr(log):
    out = []
    kinds = ("hr", "base")
    for span in log.spans():
        rows = log.kind_rows(kinds, span)
        if not rows:
            continue
        pairs = [
            (r.get("wrist_bpm", 0), r.get("strap_bpm", 0))
            for r in rows
            if r.get("strap_contact", r.get("contact")) != 1
        ]
        n, mad, bias = diff_stats(pairs)
        cover = 100 * sum(1 for r in rows if r.get("wrist_bpm")) / len(rows)
        settled = [r for r in rows if r["_t"] - span.t >= HR_SETTLE_MS]
        touch = [r["touch"] for r in settled if isinstance(r.get("touch"), int)]
        var = [r["var_ppm"] for r in settled if isinstance(r.get("var_ppm"), int)]
        out.append(
            f"  {span.name:<6} {len(rows):4} s: pairs {n}, MAD {f1(mad)} bpm, "
            f"bias {f1(bias)}, wrist {cover:.0f}%, touch median {median(touch)}, "
            f"variation median {median(var)} ppm"
        )
    out.append(
        f"  watch: rest MAD {xs(log, 'rest_mad_x10')} bias {xs(log, 'rest_bias_x10')} "
        f"pairs {xs(log, 'rest_pairs')} wrist {xs(log, 'rest_wrist_cover_pct')}%, "
        f"on MAD {xs(log, 'on_mad_x10')} pairs {xs(log, 'on_pairs')}, "
        f"wrist back after {xs(log, 'wrist_back_ms', 0.001)} s"
    )
    out.append(
        f"  watch: touch on median {xs(log, 'touch_on_median')} min "
        f"{xs(log, 'touch_on_min')}, off median {xs(log, 'touch_off_median')} max "
        f"{xs(log, 'touch_off_max')}; variation on median {xs(log, 'var_on_median')} min "
        f"{xs(log, 'var_on_min')}, off median {xs(log, 'var_off_median')} max "
        f"{xs(log, 'var_off_max')}"
    )
    on, off = log.span("rest"), log.span("off")
    if on and off:

        def settled(span, key):
            return [
                r[key]
                for r in log.rows("hr", span)
                if r["_t"] - span.t >= HR_SETTLE_MS and isinstance(r.get(key), int)
            ]

        for key, label, gate in (
            ("touch", "touch", None),
            ("var_ppm", "variation", VAR_GATE_PPM),
        ):
            on_v, off_v = settled(on, key), settled(off, key)
            if not on_v or not off_v:
                continue
            low, high = percentile(on_v, 5), max(off_v)
            text = f"  {label}: on-wrist 5th percentile {low} (min {min(on_v)}), off max {high}"
            if low > high:
                text += f": threshold about {(low + high) // 2}"
            else:
                text += ": they overlap, no clean threshold"
            if gate is not None:
                text += f" (the pulse gate is {gate} ppm)"
            out.append(text)
    return out


def summary_hrv(log):
    out = []
    span = log.span("still") or (log.spans()[-1] if log.steps else None)
    if span is None:
        return ["  no steps"]
    out.append(f"  {span.name}: {mmss(span.end - span.t)}")
    for source in ("wrist", "strap"):
        ivs = [i.ms for i in log.rr if i.source == source and span.t <= i.t < span.end]
        st = hrv_stats(ivs)
        out.append(
            f"  {source:<5} host:  n {st['n']} (rejected {st['rejected_pct']:.0f}%), "
            f"mean {f1(st['mean'], nd=0)}, SDNN {f1(st['sdnn'])}, RMSSD {f1(st['rmssd'])} ms"
        )
        out.append(
            f"  {source:<5} watch: n {xs(log, source + '_intervals')} (rejected "
            f"{xs(log, source + '_rejected_pct')}%), mean {xs(log, source + '_mean_ms')}, "
            f"SDNN {xs(log, source + '_sdnn_ms')}, RMSSD {xs(log, source + '_rmssd_ms')} ms"
        )
    out.append(
        f"  driver: n {xs(log, 'driver_intervals')} (rejected "
        f"{xs(log, 'driver_rejected_pct')}%), SDNN {xs(log, 'driver_sdnn_ms')}, "
        f"RMSSD {xs(log, 'driver_rmssd_ms')} ms, quality {xs(log, 'driver_quality')}, "
        f"enough {xs(log, 'driver_enough')}"
    )
    rows = log.kind_rows(("hrv", "base"), span)
    n, mad, _ = diff_stats(
        [(r.get("wrist_bpm", 0), r.get("strap_bpm", 0)) for r in rows]
    )
    out.append(
        f"  HR MAD host {f1(mad)} bpm ({n} pairs), watch {xs(log, 'hr_mad_x10')}"
    )
    return out


def summary_link(log):
    out = []
    rows = log.kind_rows(("link", "base"))

    def g(r, *keys):
        for k in keys:
            if k in r:
                return r[k]
        return None

    changes = [
        f"{mmss(e.t)} {e.what} {e.detail}"
        for e in sorted(log.events, key=lambda e: e.t)
        if e.what in ("strap_state", "contact", "reconnected")
    ]
    out.append("  changes: " + ("; ".join(changes) if changes else "none"))
    off, on = log.span("contact_off"), log.span("contact_on")
    if off:
        r = [x for x in rows if in_span(x, off)]
        no = sum(1 for x in r if g(x, "contact", "strap_contact") == 1)
        out.append(
            f"  contact off: no contact {no}/{len(r)} s "
            f"(watch {xs(log, 'contact_off_no_s')}/{xs(log, 'contact_off_s')})"
        )
    if on:
        r = [x for x in rows if in_span(x, on)]
        yes = sum(
            1 for x in r if g(x, "strap_bpm") and g(x, "contact", "strap_contact") != 1
        )
        out.append(
            f"  contact on: reading {yes}/{len(r)} s "
            f"(watch {xs(log, 'contact_on_yes_s')}/{xs(log, 'contact_on_s')})"
        )
    pod_off, pod_on = log.span("pod_off"), log.span("pod_on")
    drop = None
    prev = None
    drops = 0
    for x in rows:
        state = g(x, "strap_state")
        if prev == 2 and state != 2:
            drops += 1
            if pod_off and in_span(x, pod_off) and drop is None:
                drop = x["_t"] - pod_off.t
        prev = state
    back = None
    if pod_on:
        for x in rows:
            if in_span(x, pod_on) and g(x, "strap_state") == 2 and g(x, "strap_bpm"):
                back = x["_t"] - pod_on.t
                break
    out.append(
        f"  pod off: dropped after {f1(drop, 0.001)} s (watch {xs(log, 'drop_ms', 0.001)}), "
        f"back after {f1(back, 0.001)} s (watch {xs(log, 'reconnect_ms', 0.001)}), "
        f"drops {drops} (watch {xs(log, 'drops')})"
    )
    phone = log.span("phone")
    if phone:
        r = [x for x in rows if in_span(x, phone)]
        before = [x for x in rows if x["_t"] < phone.t]
        base = before[-1] if before else (r[0] if r else {})
        last = r[-1] if r else {}
        con = sum(1 for x in r if g(x, "phone") == 1)

        def delta(*keys):
            a, b = g(base, *keys), g(last, *keys)
            return b - a if isinstance(a, int) and isinstance(b, int) else None

        out.append(
            f"  phone: connected {con}/{len(r)} s "
            f"(watch {xs(log, 'phone_connected_s')}/{xs(log, 'phone_s')}), strap readings "
            f"{delta('readings', 'strap_readings')} (watch {xs(log, 'phone_strap_readings')}), "
            f"notifications {delta('notifications')} (watch {xs(log, 'phone_notifications')})"
        )
    return out


def summary_power(log):
    idle = {}
    for key, values in log.info.items():
        if re.fullmatch(r"idle\d+", key):
            idle[key] = values[0]
    phases = power_phases(log)
    named = [
        p for p in phases if p["name"] in POWER_PHASES or log.x(p["name"] + "_cur_ua")
    ]
    out = [
        (
            f"  from {phases[0]['kind'] if phases else 'no'} samples, {SETTLE_MS // 1000} s "
            "into each phase; mA"
        ),
        (
            f"  {'phase':<12} {'n':>4} {'cur':>7} {'avg':>7} | {'watch cur':>9} {'avg':>7} "
            f"{'coulomb':>7} {'n':>4}  idle"
        ),
    ]
    for p in named:
        name = p["name"]
        res = [
            f"{idle.get(m[1], m[1])} {log.x(k)}%"
            for k in sorted(log.results)
            for m in [re.fullmatch(re.escape(name) + r"_(idle\d+)_pct", k)]
            if m
        ]
        out.append(
            f"  {name:<12} {p['n']:4} {f1(p['cur_ua'], 0.001, 2):>7} "
            f"{f1(p['avg_ua'], 0.001, 2):>7} | "
            f"{xs(log, name + '_cur_ua', 0.001, 2):>9} {xs(log, name + '_avg_ua', 0.001, 2):>7} "
            f"{xs(log, name + '_coulomb_ua', 0.001, 2):>7} {xs(log, name + '_n'):>4}  "
            + ", ".join(res)
        )
    for e in log.events_of("phase_empty"):
        out.append(f"  watch: phase {e.detail} had no samples")
    return out


def summary_gnss(log):
    out = []
    events = {}
    for e in log.events_of("ttff"):
        step, _, ms = e.detail.partition(",")
        events[step] = num(ms)
    rows = log.rows("gnss")
    for name in ("first", "cold", "warm"):
        span = log.span(name)
        host = None
        if span:
            lost = name == "first"
            for r in rows:
                if not in_span(r, span):
                    continue
                if not r.get("quality"):
                    lost = True
                elif lost:
                    host = r["_t"] - span.t
                    break
        ev = events.get(name)
        out.append(
            f"  TTFF {name}: host {f1(host, 0.001)} s, event "
            f"{f1(ev, 0.001) if isinstance(ev, int) else '-'} s, "
            f"watch {xs(log, f'ttff_{name}_ms', 0.001)} s"
        )
    for e in log.events_of("restart_not_seen"):
        out.append(f"  {e.detail}: the receiver kept its fix through the restart")
    hold = log.span("hold")
    fixes = [r for r in rows if hold and in_span(r, hold) and r.get("quality")]
    spread = None
    if len(fixes) > 1:
        lat0, lon0 = fixes[0]["lat_e7"], fixes[0]["lon_e7"]
        c = math.cos(math.radians(lat0 * 1e-7))
        ys = [(r["lat_e7"] - lat0) * M_PER_E7 for r in fixes]
        xs_ = [(r["lon_e7"] - lon0) * M_PER_E7 * c for r in fixes]
        spread = math.sqrt(statistics.pvariance(xs_) + statistics.pvariance(ys))
    sats = median(
        [r["sats_used"] for r in fixes if isinstance(r.get("sats_used"), int)]
    )
    hdop = median([r["hdop_x10"] for r in fixes if isinstance(r.get("hdop_x10"), int)])
    out.append(
        f"  hold: {len(fixes)} fixes (watch {xs(log, 'hold_fixes')}), sats median {sats} "
        f"(watch {xs(log, 'hold_sats_median')}), HDOP median "
        f"{f1(hdop, 0.1)} (watch {xs(log, 'hold_hdop_median_x10')}), spread "
        f"{f1(spread)} m RMS (watch {xs(log, 'hold_spread_m_x10')})"
    )
    place = log.x("place")
    utc = log.x("fix_utc")
    first = next((r for r in rows if r.get("quality")), None)
    if place is None and first:
        place = f"{first['lat_e7']},{first['lon_e7']}"
    if utc is None and first:
        utc = first.get("utc_s")
    if place:
        try:
            lat, lon = (int(v) * 1e-7 for v in place.split(","))
            place = f"{lat:.6f}, {lon:.6f}"
        except ValueError:
            pass
        out.append(f"  first fix at {place}, {iso(utc)}")
    else:
        out.append("  no fix")
    return out


def summary_run(log):
    d = log.results.get("distance_m", [])
    # The analysis logs distance_m, then the number step logs its own distance_m: the known one
    measured = d[0] if d else None
    known = log.x("known_m")
    err = None
    try:
        if known is not None and int(known) > 0 and measured is not None:
            err = (int(measured) - int(known)) * 100 / int(known)
    except ValueError:
        pass
    wid = log.x("workout")
    out = [
        (
            f"  workout {wid or '-'} ({xs(log, 'sport')}), {measured or '-'} m, known "
            f"{known or '-'} m, error {f1(err)}% (watch {xs(log, 'distance_err_pct_x10')}%), "
            f"timer {xs(log, 'timer_s')} s"
        ),
        (
            f"  wrist HR {xs(log, 'wrist_pct')}%, strap {xs(log, 'strap_pct')}% of "
            f"{xs(log, 'samples')} s, MAD {xs(log, 'mad_x10')} bpm, bias {xs(log, 'bias_x10')}"
        ),
    ]
    if wid and wid != "00000000":
        out.append(f"  the FIT file: workouts.py get {wid}")
    elif wid:
        out.append("  the watch found no workout after the hand-over")
    elif log.events_of("launch") and not log.resumes:
        out.append("  handed to the Sport app and not finished: open Field test again")
    return out


def summary_steps(log):
    rows = [
        r
        for r in log.rows("steps")
        if isinstance(r.get("steps"), int) and r["steps"] >= 0
    ]
    walk, counted_span = log.span("walk"), log.span("counted")
    watch = walk_ms = None
    if walk and rows:
        before = [r for r in rows if r["_t"] <= walk.t] or [
            r for r in rows if in_span(r, walk)
        ]
        end_t = counted_span.t if counted_span else log.last_t + 1
        after = [r for r in rows if r["_t"] <= end_t]
        if before and after:
            watch = after[-1]["steps"] - before[-1]["steps"]
        settle = log.span("settle")
        walk_ms = (settle.t if settle else walk.end) - walk.t
    counted = log.x("counted")
    err = cadence = None
    try:
        if watch is not None and counted and int(counted):
            err = (watch - int(counted)) * 100 / int(counted)
    except ValueError:
        pass
    if watch is not None and walk_ms:
        cadence = max(watch, 0) * 60000 / walk_ms
    return [
        (
            f"  watch {watch if watch is not None else '-'} steps (watch "
            f"{xs(log, 'watch_steps')}), counted {counted or '-'}, error {f1(err)}% (watch "
            f"{xs(log, 'err_pct_x10')}%)"
        ),
        (
            f"  walk {f1(walk_ms, 0.001)} s (watch {xs(log, 'walk_ms', 0.001)}), cadence "
            f"{f1(cadence, nd=0)} steps/min (watch {xs(log, 'cadence_spm')}, counted "
            f"{xs(log, 'cadence_counted_spm')}), activity ok {xs(log, 'activity_ok')}"
        ),
    ]


def summary_imu(log):
    shake = log.span("shake")
    shakes = [e for e in log.events_of("shake") if shake and shake.t <= e.t < shake.end]
    out = [
        f"  shakes {len(shakes)} of 3 (watch {xs(log, 'shakes')}): "
        + ", ".join(e.detail for e in shakes)
    ]
    for r in log.rows("orient"):
        x, y, z = r.get("x"), r.get("y"), r.get("z")
        host = all(isinstance(v, int) for v in (x, y, z)) and axis_matches(
            r.get("expected"), x, y, z
        )
        out.append(
            f"  {r.get('name')!s:<9} expected {r.get('expected')} got {r.get('got')} "
            f"({x}, {y}, {z} mg): {'ok' if r.get('ok') == 1 else 'WRONG'}"
            + (
                ""
                if host == (r.get("ok") == 1)
                else f" (host: {'ok' if host else 'wrong'})"
            )
        )
    for r in log.rows("heading"):
        b, exp = r.get("bearing"), r.get("expected")
        err = angle_diff(b, exp) if isinstance(b, int) and b >= 0 else None
        out.append(
            f"  {r.get('name')!s:<6} expected {exp}, measured {b}, error {r.get('error')} "
            f"(host {err}), {COMPASS_STATUS.get(r.get('status'), r.get('status'))}"
        )
    out.append(
        f"  watch: axes {xs(log, 'axes_ok')}/{xs(log, 'axes')}, headings "
        f"{xs(log, 'headings')}, worst {xs(log, 'heading_worst_deg')} degrees"
    )
    mag = [
        r
        for r in log.rows("mag")
        if all(isinstance(r.get(k), int) for k in ("raw_x", "raw_y", "raw_z"))
        and (r["raw_x"], r["raw_y"], r["raw_z"]) != (0, 0, 0)
    ]
    if mag:
        axes = "xyz"
        lo = [min(r["raw_" + a] for r in mag) for a in axes]
        hi = [max(r["raw_" + a] for r in mag) for a in axes]
        centre = [(a + b) // 2 for a, b in zip(lo, hi)]
        corr = [mag[-1].get("corr_" + a, 0) for a in axes]
        raw_m = [math.dist((0, 0, 0), [r["raw_" + a] for a in axes]) for r in mag]
        cor_m = [
            math.dist(corr, [r["raw_" + a] for a in axes])
            for r in mag
            if [r.get("corr_" + a) for a in axes] == corr
        ]

        def spread(v):
            m = statistics.mean(v)
            return f"{m:.0f} +-{100 * statistics.pstdev(v) / m:.0f}%" if m else "0"

        status = collections.Counter(
            COMPASS_STATUS.get(r.get("status"), "?") for r in mag
        )
        out.append(
            f"  mag: {len(mag)} samples, raw x {lo[0]}..{hi[0]}, y {lo[1]}..{hi[1]}, "
            f"z {lo[2]}..{hi[2]}; centre of range {centre}, watch's correction {corr}"
        )
        out.append(
            f"  mag: |raw| {spread(raw_m)}, |raw - correction| "
            f"{spread(cor_m) if cor_m else '-'}; "
            + ", ".join(f"{k} {v} s" for k, v in status.items())
        )
    return out


SUMMARIES = {
    "hr": summary_hr,
    "hrv": summary_hrv,
    "link": summary_link,
    "power": summary_power,
    "gnss": summary_gnss,
    "run": summary_run,
    "steps": summary_steps,
    "imu": summary_imu,
}


def summarize(log, name=""):
    out = header(log, name)
    test = log.first("test")
    if test in SUMMARIES:
        out += SUMMARIES[test](log)
    counts = ", ".join(f"{k} {len(v)}" for k, v in log.samples.items())
    out.append(
        f"  records: {len(log.steps)} steps, samples {counts or 'none'}, "
        f"{len(log.rr)} intervals, {len(log.events)} events, {len(log.results)} results"
    )
    return out


# --- CSV ----------------------------------------------------------------------------------------


def split_log(text):
    """{suffix: rows} of a log's text, the first row a header: one per kind of sample, rr and
    events (with the I, P and X lines)."""
    if isinstance(text, (bytes, bytearray)):
        text = bytes(text).rstrip(b"\xff").decode("utf-8", errors="replace")
    lines = text.split("\n")
    # The last line, if not whole, is left out
    lines.pop()
    columns = {}
    out = {"rr": [["ms", "source", "interval_ms", "extra"]]}
    out["events"] = [["record", "ms", "key", "value"]]
    for line in lines:
        f = line.split(",")
        if f[0] == "C" and len(f) >= 3:
            columns[f[1]] = f[2:]
        elif f[0] == "S" and len(f) >= 3:
            if f[1] not in out:
                cols = columns.get(f[1]) or ["ms"] + [
                    f"v{i}" for i in range(1, len(f) - 2)
                ]
                out[f[1]] = [cols]
            out[f[1]].append(f[2:])
        elif f[0] == "R" and len(f) >= 4:
            out["rr"].append([f[1], f[2], f[3], ",".join(f[4:])])
        elif f[0] in ("E", "I", "P", "X") and len(f) >= 3:
            out["events"].append([f[0], f[1], f[2], ",".join(f[3:])])
    return out


def write_csv(path, rows):
    with open(path, "w", newline="") as f:
        csv.writer(f, lineterminator="\n").writerows(rows)


# --- The PPG trace ------------------------------------------------------------------------------


def decode_trace(data):
    """(records, bytes read) of a PPG trace. A record is a dict: channels, n, touch, t_ms,
    batch, dac, ppg (a list per channel) and accel ((x, y, z) mg)."""
    if bytes(data[: len(TRACE_MAGIC)]) != TRACE_MAGIC:
        raise ValueError("not a PPG trace")
    pos = len(TRACE_MAGIC)
    records = []
    while pos + TRACE_HEADER.size <= len(data):
        kind, ch, n, accel, touch, t_ms, batch, *dac = TRACE_HEADER.unpack_from(
            data, pos
        )
        if kind != ord("B"):
            break
        size = TRACE_HEADER.size + ch * n * 4 + accel * 6
        if pos + size > len(data):
            break
        p = pos + TRACE_HEADER.size
        samples = struct.unpack_from(f"<{ch * n}i", data, p)
        acc = struct.unpack_from(f"<{accel * 3}h", data, p + ch * n * 4)
        records.append(
            {
                "channels": ch,
                "n": n,
                "touch": touch,
                "t_ms": t_ms,
                "batch": batch,
                "dac": list(dac),
                "ppg": [list(samples[c * n : (c + 1) * n]) for c in range(ch)],
                "accel": [tuple(acc[i * 3 : i * 3 + 3]) for i in range(accel)],
            }
        )
        pos += size
    return records, pos


def trace_rows(records):
    """(PPG rows, accel rows), each sample's time spread back from its batch's t_ms."""
    ppg = [["t_ms", "batch", "channel", "index", "value", "dac", "touch"]]
    acc = [["t_ms", "batch", "index", "x", "y", "z"]]
    for r in records:
        period = PPG_PERIOD_MS.get(r["channels"], 50)
        for c, values in enumerate(r["ppg"]):
            dac = r["dac"][c] if c < len(r["dac"]) else ""
            for i, v in enumerate(values):
                t = r["t_ms"] - (len(values) - 1 - i) * period
                ppg.append([t, r["batch"], c, i, v, dac, r["touch"]])
        k = len(r["accel"])
        for i, (x, y, z) in enumerate(r["accel"]):
            acc.append(
                [r["t_ms"] - (k - 1 - i) * ACCEL_PERIOD_MS, r["batch"], i, x, y, z]
            )
    return ppg, acc


# --- Commands -----------------------------------------------------------------------------------


def stem_of(path):
    return os.path.splitext(os.path.basename(path))[0]


def cmd_summary(paths):
    for path in paths:
        with open(path, "rb") as f:
            data = f.read()
        print("\n".join(summarize(parse_log(data), os.path.basename(path))))


def cmd_csv(path, out_dir):
    with open(path, "rb") as f:
        parts = split_log(f.read())
    os.makedirs(out_dir, exist_ok=True)
    for suffix, rows in parts.items():
        out = os.path.join(out_dir, f"{stem_of(path)}-{suffix}.csv")
        write_csv(out, rows)
        print(f"{out}  {len(rows) - 1} rows")


def cmd_trace(path, out):
    with open(path, "rb") as f:
        data = f.read()
    records, used = decode_trace(data)
    ppg, acc = trace_rows(records)
    out = out or os.path.join(os.path.dirname(path), stem_of(path) + "-ppg.csv")
    acc_out = os.path.join(os.path.dirname(out), stem_of(path) + "-accel.csv")
    write_csv(out, ppg)
    write_csv(acc_out, acc)
    batches = [r["batch"] for r in records]
    missing = sum(b - a - 1 for a, b in itertools.pairwise(batches) if b > a + 1)
    print(
        f"{out}  {len(ppg) - 1} PPG samples, {len(records)} batches, {missing} missing"
    )
    print(f"{acc_out}  {len(acc) - 1} accelerometer samples")
    if records:
        print(
            f"{mmss(records[0]['t_ms'])} to {mmss(records[-1]['t_ms'])}, {used} bytes read"
        )


def cmd_get(watch, args):
    files, _ = watch.list()
    by_name = {f["name"]: f for f in files}
    names = args.names or list(by_name)
    os.makedirs(args.out, exist_ok=True)
    got = []
    for name in names:
        if name not in by_name:
            raise SystemExit(f"fieldtest: no file {name} on the watch")
        used = by_name[name]["used"]
        if used < 0:
            print(f"fieldtest: {name}: unreadable ({used})", file=sys.stderr)
            continue
        path = os.path.join(args.out, name)
        if not args.force and os.path.exists(path) and os.path.getsize(path) == used:
            got.append(path)
            continue
        data = watch.fetch(name)
        with open(path + ".part", "wb") as f:
            f.write(data)
        os.replace(path + ".part", path)
        print(f"{path}  {len(data)} bytes")
        got.append(path)
    if args.summary:
        cmd_summary([p for p in got if p.endswith(".csv")])


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument(
        "--port", help="PebbleOS's console port (default: found by its USB IDs)"
    )
    p.add_argument(
        "--tcp", help="HOST:PORT of a bridge.py serving the console, usually :4501"
    )
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list", help="the field test's files on the watch")
    g = sub.add_parser("get", help="download logs and traces")
    g.add_argument("names", nargs="*", help="file names (default: every file)")
    g.add_argument("-o", "--out", default=".", help="directory for the files")
    g.add_argument("--all", action="store_true", help="every file (the default)")
    g.add_argument(
        "--force", action="store_true", help="download again files already here"
    )
    g.add_argument("--summary", action="store_true", help="summarise the logs")
    r = sub.add_parser("rm", help="delete files from the watch")
    r.add_argument("names", nargs="+", help="file names, or all")
    s = sub.add_parser("summary", help="summarise downloaded logs")
    s.add_argument("files", nargs="+")
    c = sub.add_parser("csv", help="split a log into CSV files by kind")
    c.add_argument("file")
    c.add_argument("-o", "--out", default=".", help="directory for the files")
    t = sub.add_parser("trace", help="decode a PPG trace to CSV")
    t.add_argument("file")
    t.add_argument("-o", "--out", help="the PPG CSV (default: <stem>-ppg.csv)")
    args = p.parse_args(argv)

    if args.cmd == "summary":
        cmd_summary(args.files)
        return 0
    if args.cmd == "csv":
        cmd_csv(args.file, args.out)
        return 0
    if args.cmd == "trace":
        cmd_trace(args.file, args.out)
        return 0
    if args.cmd == "get" and args.all and args.names:
        p.error("--all or names, not both")

    transport = console.open_console(args.port, args.tcp)
    con = console.Console(transport)
    try:
        if not con.prompt():
            print("fieldtest: no prompt from the watch", file=sys.stderr)
            return 2
        watch = Watch(con)
        if args.cmd == "list":
            files, free = watch.list()
            for f in files:
                print(f"{f['name']:<24} {f['size']:>8} {f['used']:>8}")
            print(f"{len(files)} files, {free if free is not None else '?'} KiB free")
        elif args.cmd == "get":
            cmd_get(watch, args)
        elif args.cmd == "rm":
            for name in args.names:
                print(watch.rm(name).strip())
    except (TimeoutError, ConnectionError) as e:
        print(f"fieldtest: {e}", file=sys.stderr)
        return 2
    finally:
        transport.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
