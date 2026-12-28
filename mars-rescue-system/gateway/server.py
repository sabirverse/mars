#!/usr/bin/env python3
"""M.A.R.S. gateway. Runs on the Raspberry Pi 5 (or any PC for the simulation).

  python3 gateway/server.py --sim                  # no hardware needed
  python3 gateway/server.py --serial /dev/ttyUSB0  # gateway ESP32 on USB
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from engine import Engine

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
COMMAND = re.compile(r"(reset|loss \d{1,2}|(kill|revive|clear|sos|fault) [1-6]|(gas|co|water|temp) [1-6] \d{1,3}(\.\d)?|link [0-6] [0-6] [01])")


def build_sim():
    out = ROOT / "build" / ("mars_sim.exe" if os.name == "nt" else "mars_sim")
    sources = [ROOT / "sim" / "sim_main.cpp", ROOT / "sim" / "world.h", ROOT / "firmware" / "mars_node" / "mars_core.h"]
    if out.exists() and all(out.stat().st_mtime >= s.stat().st_mtime for s in sources):
        return out
    compiler = shutil.which("g++") or shutil.which("clang++")
    if not compiler:
        sys.exit("The simulator needs a C++ compiler (g++ or clang++). Install one and try again.")
    out.parent.mkdir(exist_ok=True)
    print("Building the simulator...")
    subprocess.check_call([compiler, "-std=c++17", "-O2", "-pthread", str(sources[0]), "-o", str(out)])
    return out


def main():
    ap = argparse.ArgumentParser(description="M.A.R.S. gateway and rescue dashboard")
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--sim", action="store_true", help="run a simulated mine")
    src.add_argument("--serial", metavar="PORT", help="serial port of the gateway ESP32")
    ap.add_argument("--host", default="127.0.0.1", help="use 0.0.0.0 to open the dashboard on your network")
    ap.add_argument("--port", type=int, default=8000)
    ap.add_argument("--db", help="event log file (default: mars_events.db, or memory only in simulation)")
    args = ap.parse_args()

    engine = Engine(json.loads((HERE / "mine.json").read_text()), args.db or (":memory:" if args.sim else "mars_events.db"))
    lock = threading.Lock()
    proc = link = None
    if args.sim:
        proc = subprocess.Popen([str(build_sim())], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        lines = proc.stdout
    else:
        try:
            import serial
        except ImportError:
            sys.exit("Install pyserial first: pip install pyserial")
        link = serial.Serial(args.serial, 115200, timeout=1)
        lines = iter(lambda: link.readline().decode("utf-8", "replace") or " ", None)

    def read():
        for line in lines:
            with lock:
                engine.ingest(line)
        with lock:
            engine.log(0, "offline", "Lost the data source")

    def watch():
        while True:
            time.sleep(0.25)
            with lock:
                engine.check()

    threading.Thread(target=read, daemon=True).start()
    threading.Thread(target=watch, daemon=True).start()

    class Handler(BaseHTTPRequestHandler):
        def reply(self, code, body, kind="application/json"):
            self.send_response(code)
            self.send_header("Content-Type", kind)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            if self.path == "/":
                self.reply(200, (HERE / "static" / "index.html").read_bytes(), "text/html; charset=utf-8")
            elif self.path == "/api/state":
                with lock:
                    state = engine.snapshot()
                state["simulation"] = args.sim
                self.reply(200, json.dumps(state).encode())
            else:
                self.reply(404, b"{}")

        def do_POST(self):
            # JSON only, so another website cannot send commands from a visitor's browser.
            if self.path != "/api/sim" or not proc or self.headers.get("Content-Type") != "application/json":
                return self.reply(404, b"{}")
            try:
                size = min(int(self.headers.get("Content-Length", 0)), 200)
                command = json.loads(self.rfile.read(size))["cmd"]
                assert isinstance(command, str) and COMMAND.fullmatch(command)
            except Exception:
                return self.reply(400, b'{"error":"bad command"}')
            if command == "reset":
                with lock:
                    engine.nodes.clear()
                    engine.db.execute("DELETE FROM events")
                    engine.db.commit()
            proc.stdin.write(command + "\n")
            proc.stdin.flush()
            self.reply(200, b'{"ok":true}')

        def log_message(self, *a):
            pass

    server = ThreadingHTTPServer((args.host, args.port), Handler)
    print(f"Dashboard: http://{'localhost' if args.host in ('127.0.0.1', '0.0.0.0') else args.host}:{args.port}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        if proc:
            proc.terminate()


if __name__ == "__main__":
    main()
