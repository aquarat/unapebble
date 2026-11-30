# SPDX-FileCopyrightText: 2026 The unapebble authors
# SPDX-License-Identifier: Apache-2.0
"""Tests of fieldtest.py, without a watch: python3 -m unittest tools/una/test_fieldtest.py"""

import base64
import math
import os
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fieldtest

BASE = (
    "C,base,ms,step,cur_ua,avg_ua,mv,soc_cpct,plugged,wrist_bpm,wrist_q,strap_bpm,"
    "strap_readings,strap_state,strap_contact,phone,notifications"
)


def base_row(ms, step, cur=5000, wrist=0, strap=0, contact=0):
    return f"S,base,{ms},{step},{cur},{cur},3900,8000,0,{wrist},50,{strap},0,2,{contact},1,0"


class ParseTest(unittest.TestCase):
    TEXT = "\n".join(
        [
            "# unapebble field test, log version 1",
            "I,0,test,gnss",
            "I,0,run,7",
            "I,0,firmware,v4.9-una",
            "I,0,utc,1700000000",
            "I,0,battery_pct,80",
            "I,0,dev_usb_forced,0",
            BASE,
            "I,0,plugged,0",
            "P,0,0,setup",
            "C,orient,ms,name,x,y,z,expected,got,ok",
            base_row(1000, 0),
            "S,orient,1500,face_up,10,-20,-990,-z,-z,1",
            "E,2000,ttff,first,35123",
            "R,2100,wrist,812,87",
            "R,2200,strap,800,819",
            "X,3000,place,-339000000,184000000",
            "S,newkind,3100,1,2",
            "Z,whatever,1",
            "I,3200,end,1700000003",
            "S,base,4000,0,12",
        ]
    )

    def test_records(self):
        log = fieldtest.parse_log(self.TEXT + "\n")
        self.assertEqual(log.comments, ["# unapebble field test, log version 1"])
        self.assertEqual(log.first("test"), "gnss")
        self.assertEqual(log.first("utc"), "1700000000")
        self.assertEqual(log.first("end"), "1700000003")
        self.assertEqual(log.steps, [(0, 0, "setup")])
        self.assertEqual(log.columns["base"][:3], ["ms", "step", "cur_ua"])
        row = log.rows("base")[0]
        self.assertEqual(
            (row["ms"], row["cur_ua"], row["strap_state"]), (1000, 5000, 2)
        )
        o = log.rows("orient")[0]
        self.assertEqual(
            (o["name"], o["z"], o["expected"], o["ok"]), ("face_up", -990, "-z", 1)
        )
        # Commas in E and X values
        self.assertEqual(log.events[0], fieldtest.Event(2000, "ttff", "first,35123"))
        self.assertEqual(log.x("place"), "-339000000,184000000")
        self.assertEqual(log.rr[0], fieldtest.Interval(2100, "wrist", 812, 87))
        self.assertEqual(log.rr[1].extra, 819)
        # Unknown kinds and records
        self.assertEqual(
            log.rows("newkind")[0], {"ms": 3100, "v1": 1, "v2": 2, "_t": 3100}
        )
        self.assertEqual(log.unknown, 1)
        self.assertFalse(log.truncated)

    def test_truncated_last_line(self):
        log = fieldtest.parse_log(
            self.TEXT.encode() + b"\n" + b"S,base,5000,0,1" + b"\xff" * 8
        )
        self.assertTrue(log.truncated)
        self.assertEqual(len(log.rows("base")), 2)
        self.assertEqual(log.rows("base")[-1]["ms"], 4000)
        # A short row is kept with what it has
        self.assertNotIn("avg_ua", log.rows("base")[-1])

    def test_whole_lines(self):
        log = fieldtest.parse_log(self.TEXT)
        self.assertTrue(log.truncated)
        self.assertEqual(len(log.rows("base")), 1)
        lines = fieldtest.parse_log(self.TEXT.split("\n"))
        self.assertEqual(len(lines.rows("base")), 2)

    def test_resume_continues_time(self):
        text = "I,0,test,run\nI,0,utc,1700000000\nP,0,0,setup\nP,5000,1,launch\nI,0,resumed,1700001000\nP,10,2,distance_m\nX,20,distance_m,5012\nX,9000,distance_m,5000\nX,9000,known_m,5000\n"
        log = fieldtest.parse_log(text)
        self.assertEqual(log.steps[-1], (1000010, 2, "distance_m"))
        self.assertEqual(log.results["distance_m"], ["5012", "5000"])
        self.assertIn("5012 m", "\n".join(fieldtest.summarize(log)))

    def test_summary_without_end(self):
        log = fieldtest.parse_log(self.TEXT + "\n")
        text = "\n".join(fieldtest.summarize(log, "ft007-gnss.csv"))
        self.assertIn("no end", text)
        self.assertIn("ft007-gnss.csv: gnss test, run 7", text)
        self.assertIn("2023-11-14T22:13:20Z", text)


class StatsTest(unittest.TestCase):
    def test_hrv(self):
        # 250 out of range; 1200 a jump over 20% from 790; 800 after it is not adjacent
        st = fieldtest.hrv_stats([800, 810, 250, 790, 1200, 800, 805])
        self.assertEqual(st["n"], 5)
        self.assertEqual(st["rejected"], 2)
        self.assertAlmostEqual(st["mean"], 801.0)
        # Deviations -1, 9, -11, -1, 4: 220 / 4
        self.assertAlmostEqual(st["sdnn"], math.sqrt(55))
        # Pairs 800-810 and 800-805: 250 and 1200 break the others
        self.assertEqual(st["successive"], 2)
        self.assertAlmostEqual(st["rmssd"], math.sqrt((10**2 + 5**2) / 2))

    def test_hrv_adjacent(self):
        st = fieldtest.hrv_stats([800, 810, 790, 1200, 800, 805])
        # Pairs 800-810, 810-790, 800-805: (100 + 400 + 25) / 3
        self.assertEqual(st["successive"], 3)
        self.assertAlmostEqual(st["rmssd"], math.sqrt(175))
        self.assertEqual(fieldtest.hrv_stats([])["rmssd"], None)

    def test_diff(self):
        n, mad, bias = fieldtest.diff_stats(
            [(70, 72), (75, 73), (80, 80), (0, 70), (72, 0)]
        )
        self.assertEqual(n, 3)
        self.assertAlmostEqual(mad, 4 / 3)
        self.assertAlmostEqual(bias, 0)
        n, mad, bias = fieldtest.diff_stats([(70, 72), (71, 72)])
        self.assertAlmostEqual(bias, -1.5)
        self.assertEqual(fieldtest.diff_stats([(0, 1)]), (0, None, None))

    def test_power_settle(self):
        lines = [
            "I,0,test,power",
            BASE,
            "C,power,ms,step,cur_ua,avg_ua,counter,resets,fix",
            "P,0,0,setup",
            "P,1000,1,idle",
        ]
        # 20 s of settling at 9 mA, then 11 s at 5 mA
        for s in range(1, 32):
            cur = 9000 if s < 21 else 5000
            lines.append(f"S,power,{s * 1000},1,{cur},{cur + 100},100,0,0")
        lines.append("P,32000,7,gnss_search")
        for s in range(33, 60):
            fix = 1 if s >= 55 else 0
            cur = 30000 if fix else 20000
            lines.append(f"S,power,{s * 1000},7,{cur},{cur},100,0,{fix}")
        lines.append("X,60000,idle_cur_ua,5000")
        log = fieldtest.parse_log("\n".join(lines) + "\n")
        phases = {p["name"]: p for p in fieldtest.power_phases(log)}
        self.assertEqual(phases["idle"]["n"], 11)
        self.assertAlmostEqual(phases["idle"]["cur_ua"], 5000)
        self.assertAlmostEqual(phases["idle"]["avg_ua"], 5100)
        # 52..54 s: 20 s in, without a fix
        self.assertEqual(phases["gnss_search"]["n"], 3)
        self.assertAlmostEqual(phases["gnss_search"]["cur_ua"], 20000)
        self.assertEqual(phases["setup"]["n"], 0)
        text = "\n".join(fieldtest.summarize(log))
        self.assertIn("idle", text)
        self.assertIn("5.00", text)

    def test_axis_and_angle(self):
        self.assertTrue(fieldtest.axis_matches("-z", 10, -20, -990))
        self.assertFalse(fieldtest.axis_matches("+z", 10, -20, -990))
        self.assertFalse(fieldtest.axis_matches("-z", 600, 0, -700))
        self.assertEqual(fieldtest.angle_diff(350, 10), -20)
        self.assertEqual(fieldtest.angle_diff(10, 350), 20)


class SummaryTest(unittest.TestCase):
    def test_hr(self):
        lines = [
            "I,0,test,hr",
            "I,0,plugged,1",
            (
                "C,hr,ms,step,wrist_bpm,wrist_q,strap_bpm,strap_contact,touch,var_ppm,est_bpm,"
                "est_q,motion,dac"
            ),
            "P,0,1,rest",
        ]
        for s in range(1, 11):
            contact = 1 if s == 10 else 2
            lines.append(
                f"S,hr,{s * 1000},1,{70 + s % 2},90,70,{contact},{900 + s},2000,0,0,0,9"
            )
        lines.append("P,11000,2,off")
        for s in range(12, 20):
            lines.append(f"S,hr,{s * 1000},2,0,0,70,2,{100 + s},100,0,0,0,9")
        lines.append("X,20000,rest_mad_x10,5")
        log = fieldtest.parse_log("\n".join(lines) + "\n")
        text = "\n".join(fieldtest.summarize(log))
        self.assertIn("WARNING", text)
        # 9 pairs (the last has no contact): 5 of them 1 bpm off
        self.assertIn("pairs 9, MAD 0.6 bpm, bias 0.6", text)
        self.assertIn("watch: rest MAD 0.5", text)
        self.assertIn("touch: on-wrist", text)
        self.assertIn("threshold about", text)


class TraceTest(unittest.TestCase):
    @staticmethod
    def record(ch, ppg, accel, touch, t_ms, batch, dac):
        n = len(ppg[0]) if ppg else 0
        head = struct.pack(
            "<BBHHHII4B", ord("B"), ch, n, len(accel), touch, t_ms, batch, *dac
        )
        body = b"".join(struct.pack(f"<{n}i", *c) for c in ppg)
        return head + body + b"".join(struct.pack("<3h", *a) for a in accel)

    def test_decode(self):
        data = (
            fieldtest.TRACE_MAGIC
            + self.record(
                2,
                [[1, 2, 3], [-4, 5, 6]],
                [(10, 20, -1000), (11, 21, -999)],
                7,
                1000,
                1,
                (3, 4, 0, 0),
            )
            + self.record(1, [[100, 200]], [], 8, 1100, 3, (5, 0, 0, 0))
            + b"\xff" * 40
        )
        records, used = fieldtest.decode_trace(data)
        self.assertEqual(len(records), 2)
        self.assertEqual(used, len(data) - 40)
        r = records[0]
        self.assertEqual(
            (r["channels"], r["n"], r["touch"], r["t_ms"], r["batch"]),
            (2, 3, 7, 1000, 1),
        )
        self.assertEqual(r["ppg"], [[1, 2, 3], [-4, 5, 6]])
        self.assertEqual(r["accel"], [(10, 20, -1000), (11, 21, -999)])
        ppg, acc = fieldtest.trace_rows(records)
        self.assertEqual(
            ppg[0], ["t_ms", "batch", "channel", "index", "value", "dac", "touch"]
        )
        # 2 channels at 20 Hz, back from 1000 ms
        self.assertEqual(ppg[1], [900, 1, 0, 0, 1, 3, 7])
        self.assertEqual(ppg[4], [900, 1, 1, 0, -4, 4, 7])
        # 1 channel at 25 Hz
        self.assertEqual(ppg[7], [1060, 3, 0, 0, 100, 5, 8])
        self.assertEqual(
            acc[1:], [[960, 1, 0, 10, 20, -1000], [1000, 1, 1, 11, 21, -999]]
        )

    def test_short_record(self):
        data = fieldtest.TRACE_MAGIC + self.record(
            1, [[1, 2]], [], 0, 10, 1, (0, 0, 0, 0)
        )
        records, _ = fieldtest.decode_trace(data[:-1])
        self.assertEqual(records, [])
        with self.assertRaises(ValueError):
            fieldtest.decode_trace(b"nope")


class FakeConsole:
    """The watch's fieldtest command over a file; corrupts the replies listed in bad."""

    def __init__(self, files, bad=()):
        self.files = files
        self.bad = list(bad)
        self.commands = []

    def run(self, command, timeout):
        self.commands.append(command)
        argv = command.split()
        if argv[1] == "list":
            rows = [f"{len(self.files)} files, 100 KiB free: name size used"]
            rows += [f"{n} {len(d) + 100} {len(d)}" for n, d in self.files.items()]
            return "\n".join(rows) + "\n", True
        name = argv[2]
        if name not in self.files:
            return f"error: no file {name} (-2)\n", True
        data = self.files[name]
        off, length = int(argv[3]), int(argv[4])
        part = data[off : min(len(data), off + length)]
        lines = [
            f"D {off + i:08x} {base64.b64encode(part[i : i + 72]).decode()}"
            for i in range(0, len(part), 72)
        ]
        crc = zlib.crc32(part)
        if len(self.commands) in self.bad:
            crc ^= 1
        lines.append(f"E {name} {len(data)} {off:08x} {len(part)} {crc:08x}")
        return "\n".join(lines) + "\n", True


class GetTest(unittest.TestCase):
    DATA = bytes(range(256)) * 100

    def test_list(self):
        files, free = fieldtest.Watch(FakeConsole({"ft001-hr.csv": b"abc"})).list()
        self.assertEqual(files, [{"name": "ft001-hr.csv", "size": 103, "used": 3}])
        self.assertEqual(free, 100)

    def test_fetch_in_chunks(self):
        con = FakeConsole({"ft001-hr.ppg": self.DATA})
        self.assertEqual(fieldtest.Watch(con).fetch("ft001-hr.ppg"), self.DATA)
        self.assertEqual(
            con.commands,
            [
                "fieldtest get ft001-hr.ppg 0 16384",
                "fieldtest get ft001-hr.ppg 16384 16384",
            ],
        )

    def test_retry_after_bad_chunk(self):
        con = FakeConsole({"ft001-hr.ppg": self.DATA}, bad=[2])
        self.assertEqual(fieldtest.Watch(con).fetch("ft001-hr.ppg"), self.DATA)
        self.assertEqual(
            con.commands[1:],
            [
                "fieldtest get ft001-hr.ppg 16384 16384",
                "fieldtest get ft001-hr.ppg 16384 16384",
            ],
        )

    def test_gives_up(self):
        con = FakeConsole({"ft001-hr.csv": b"x" * 10}, bad=[1, 2, 3, 4])
        with self.assertRaises(SystemExit):
            fieldtest.Watch(con).fetch("ft001-hr.csv")
        self.assertEqual(len(con.commands), 1 + fieldtest.RETRIES)

    def test_no_file(self):
        with self.assertRaises(SystemExit):
            fieldtest.Watch(FakeConsole({})).fetch("ft009-hr.csv")

    def test_get_skips_downloaded(self):
        con = FakeConsole(
            {"ft001-hr.csv": b"I,0,test,hr\n", "ft002-hrv.csv": b"I,0,test,hrv\n"}
        )
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, "ft001-hr.csv"), "wb") as f:
                f.write(b"I,0,test,hr\n")
            args = fieldtest.argparse.Namespace(
                names=[], out=d, force=False, summary=False
            )
            with open(os.devnull, "w") as null:
                stdout, sys.stdout = sys.stdout, null
                try:
                    fieldtest.cmd_get(fieldtest.Watch(con), args)
                finally:
                    sys.stdout = stdout
            self.assertEqual(
                con.commands, ["fieldtest list", "fieldtest get ft002-hrv.csv 0 16384"]
            )
            with open(os.path.join(d, "ft002-hrv.csv"), "rb") as f:
                self.assertEqual(f.read(), b"I,0,test,hrv\n")


class CsvTest(unittest.TestCase):
    def test_split(self):
        parts = fieldtest.split_log(ParseTest.TEXT + "\nS,base,9")
        self.assertEqual(parts["base"][0][0], "ms")
        self.assertEqual(len(parts["base"]), 3)
        self.assertEqual(parts["orient"][1][0], "1500")
        self.assertEqual(parts["rr"][1], ["2100", "wrist", "812", "87"])
        self.assertIn(["E", "2000", "ttff", "first,35123"], parts["events"])
        self.assertEqual(parts["newkind"][0], ["ms", "v1", "v2"])


if __name__ == "__main__":
    unittest.main()
