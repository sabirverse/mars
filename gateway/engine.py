"""Gateway state: node freshness, hazard-aware routing (Dijkstra) and the event log."""
import heapq
import json
import sqlite3
import time

LEVELS = ["NORMAL", "CAUTION", "DANGER"]
SENSORS = ["ch4", "co", "air", "water", "temp", "hum", "vib"]
STALE_AFTER = 2.5    # seconds without a report
OFFLINE_AFTER = 4.5
# Extra walking cost through a zone. DANGER is not walked through at all.
PENALTY = {"NORMAL": 1, "CAUTION": 3, "UNKNOWN": 5}
ADVICE = {
    "sos": "Worker SOS: send the rescue team to this zone.",
    "ch4": "Methane high: withdraw, isolate ignition sources, check ventilation.",
    "co": "Carbon monoxide high: rescue team needs breathing apparatus.",
    "air": "Poor air quality: check ventilation.",
    "water": "Water rising: keep away from low sections, start pumps.",
    "temp": "High temperature: check for fire.",
    "vib": "Strong vibration: inspect roof and supports.",
}
CAUTION_AT = {"ch4": 1.5, "co": 1.5, "air": 1.8, "water": 30, "temp": 35, "vib": 0.35}


class Engine:
    def __init__(self, mine, db=":memory:", clock=time.monotonic):
        self.clock = clock
        self.names = {int(k): v for k, v in mine["nodes"].items()}
        self.tunnels = [tuple(t) for t in mine["tunnels"]]
        self.exits = set(mine["exits"])
        self.nodes = {}
        self.db = sqlite3.connect(db, check_same_thread=False)
        self.db.execute("CREATE TABLE IF NOT EXISTS events (id INTEGER PRIMARY KEY, at REAL, node INTEGER, kind TEXT, text TEXT)")

    def log(self, node, kind, text):
        self.db.execute("INSERT INTO events (at, node, kind, text) VALUES (?, ?, ?, ?)", (time.time(), node, kind, text))
        self.db.commit()

    def events(self, limit=40):
        rows = self.db.execute("SELECT at, node, kind, text FROM events ORDER BY id DESC LIMIT ?", (limit,))
        return [dict(zip(("at", "node", "kind", "text"), r)) for r in rows]

    def ingest(self, line):
        """Accept one JSON line from the gateway node. Returns False if it is not a report."""
        try:
            r = json.loads(line)
            node, boot, seq, level = int(r["node"]), int(r["boot"]), int(r["seq"]), int(r["level"])
            age = max(0.0, float(r["age_ms"]) / 1000)
            flags = int(r["flags"])
        except (ValueError, KeyError, TypeError):
            return False
        if node not in self.names or node == 0 or not 0 <= level <= 2:
            return False
        measured = self.clock() - age
        name = self.names[node]["name"]
        old = self.nodes.get(node)
        if old and ((old["boot"] == boot and seq <= old["seq"]) or measured < old["measured"] - 1):
            # A late, stored report: keep it in the history without overwriting newer data.
            if level == 2:
                self.log(node, "history", f"{name}: DANGER recorded {age:.0f} s ago, delivered late")
            return True
        report = {**r, "measured": measured, "online": True}
        was_level = old["level"] if old else 0
        was_flags = old["flags"] if old else 0
        self.nodes[node] = report
        if old and not old["online"]:
            self.log(node, "recovery", f"{name} is reporting again")
        if level != was_level:
            late = f" (measured {age:.0f} s ago)" if age > 3 else ""
            self.log(node, "level", f"{name}: {LEVELS[was_level]} to {LEVELS[level]}{late}")
        elif age > 5 and level == 2:
            self.log(node, "history", f"{name}: DANGER recorded {age:.0f} s ago, delivered late")
        if flags & 1 and not was_flags & 1:
            self.log(node, "sos", f"{name}: SOS pressed")
        if flags & 2 and not was_flags & 2:
            bad = [s for s in SENSORS if s in r and r[s] is None]
            self.log(node, "fault", f"{name}: SENSOR FAULT ({', '.join(bad) or 'unknown'})")
        return True

    def status(self, node):
        r = self.nodes.get(node)
        if not r:
            return "NO DATA"
        age = self.clock() - r["measured"]
        return "OFFLINE" if age > OFFLINE_AFTER else "STALE" if age > STALE_AFTER else "ONLINE"

    def check(self):
        """Log nodes that have gone quiet. Call a few times a second."""
        for node, r in self.nodes.items():
            if r["online"] and self.status(node) == "OFFLINE":
                r["online"] = False
                self.log(node, "offline", f"{self.names[node]['name']}: no report, treat zone as UNKNOWN")

    def zone(self, node):
        """What we can honestly say about a zone. Missing data is never NORMAL."""
        if node == 0:
            return "NORMAL"
        r = self.nodes.get(node)
        if not r:
            return "UNKNOWN"
        # The last known danger stays until fresh data says otherwise.
        if r["level"] == 2:
            return "DANGER"
        return "UNKNOWN" if self.status(node) != "ONLINE" else LEVELS[r["level"]]

    def safest_route(self, start):
        """Dijkstra to the nearest exit. None when every way out crosses a DANGER zone."""
        graph = {}
        for a, b, length in self.tunnels:
            graph.setdefault(a, []).append((b, length))
            graph.setdefault(b, []).append((a, length))
        queue, done = [(0, start, [start])], set()
        while queue:
            cost, node, path = heapq.heappop(queue)
            if node in self.exits:
                return path
            if node in done:
                continue
            done.add(node)
            for nxt, length in graph.get(node, []):
                z = "NORMAL" if nxt in self.exits else self.zone(nxt)
                if nxt not in done and z != "DANGER":
                    heapq.heappush(queue, (cost + length * PENALTY[z], nxt, path + [nxt]))
        return None

    def advice(self, node):
        r = self.nodes.get(node)
        if not r:
            return []
        out = [ADVICE["sos"]] if r["flags"] & 1 else []
        for s, limit in CAUTION_AT.items():
            if isinstance(r.get(s), (int, float)) and r[s] >= limit:
                out.append(ADVICE[s])
        if r["flags"] & 2:
            out.append("Sensor fault: verify this zone by another means.")
        if r["flags"] & 4:
            out.append("Node battery low: replace or recharge.")
        return out

    def snapshot(self):
        nodes = []
        for i, meta in sorted(self.names.items()):
            item = {"id": i, **meta, "zone": self.zone(i)}
            if i:
                r = self.nodes.get(i)
                item["status"] = self.status(i)
                item["advice"] = self.advice(i)
                item["route"] = self.safest_route(i)
                if r:
                    item["age"] = round(self.clock() - r["measured"], 1)
                    item["report"] = {k: v for k, v in r.items() if k not in ("measured", "online")}
            nodes.append(item)
        worst = [n["zone"] for n in nodes[1:]]
        system = "DANGER" if "DANGER" in worst else "UNKNOWN" if "UNKNOWN" in worst else "CAUTION" if "CAUTION" in worst else "NORMAL"
        return {"system": system, "nodes": nodes, "tunnels": self.tunnels, "events": self.events()}
