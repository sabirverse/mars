import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "gateway"))
from engine import Engine  # noqa: E402

MINE = json.loads((ROOT / "gateway" / "mine.json").read_text())


class EngineTests(unittest.TestCase):
    def setUp(self):
        self.now = 1000.0
        self.e = Engine(MINE, clock=lambda: self.now)
        self.seq = 0
        for n in range(1, 7):
            self.send(n)

    def send(self, node, level=0, flags=0, age=0, seq=None, **extra):
        self.seq += 1
        r = dict(node=node, boot=1, seq=seq or self.seq, age_ms=age, hops=0, via=0, level=level,
                 flags=flags, confidence=100, battery=90, **extra)
        return self.e.ingest(json.dumps(r))

    def test_junk_is_ignored(self):
        for line in ["", "boot message", "{}", "[1]", '{"node":99,"boot":1,"seq":1,"level":0,"age_ms":0,"flags":0}']:
            self.assertFalse(self.e.ingest(line))

    def test_route_avoids_danger(self):
        self.assertEqual(self.e.safest_route(3), [3, 2, 1, 0])
        self.send(2, level=2)
        route = self.e.safest_route(3)
        self.assertNotIn(2, route)
        self.assertEqual(route[-1], 0)

    def test_no_route(self):
        self.send(1, level=2)
        self.send(4, level=2)
        self.assertIsNone(self.e.safest_route(3))

    def test_silence_is_unknown_not_safe(self):
        self.now += 3
        self.assertEqual(self.e.status(1), "STALE")
        self.assertEqual(self.e.zone(1), "UNKNOWN")
        self.now += 3
        self.e.check()
        self.assertEqual(self.e.status(1), "OFFLINE")
        self.assertIn("UNKNOWN", self.e.events()[0]["text"])

    def test_danger_stays_after_node_is_lost(self):
        self.send(3, level=2)
        self.now += 60
        self.assertEqual(self.e.zone(3), "DANGER")

    def test_late_report_does_not_overwrite(self):
        self.send(3, seq=500)
        self.send(3, level=2, age=20000, seq=400)
        self.assertEqual(self.e.zone(3), "NORMAL")
        self.assertIn("delivered late", self.e.events()[0]["text"])

    def test_late_report_from_before_a_restart(self):
        self.send(3)
        self.e.ingest(json.dumps(dict(node=3, boot=9, seq=1, age_ms=30000, level=2, flags=0)))
        self.assertEqual(self.e.zone(3), "NORMAL")

    def test_fault_is_logged(self):
        self.send(2, level=1, flags=2, ch4=None)
        self.assertTrue(any("SENSOR FAULT (ch4)" in ev["text"] for ev in self.e.events()))


if __name__ == "__main__":
    unittest.main()
