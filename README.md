# M.A.R.S.: Mine AI & Rescue System

A fault-aware safety monitoring and rescue network for underground mines.
Concept from team Mars's Smart India Hackathon 2026 submission (problem statement SIH26039).

**Detect → Validate → Assess → Communicate → Recover**

![Rescue dashboard running the simulation](docs/dashboard.png)

## Status: prototype

| Part | State |
|---|---|
| Sensing, risk levels, mesh networking (C++) | Tested in simulation |
| Gateway, routing and dashboard (Python) | Tested in simulation |
| ESP32 firmware | Written; **not yet compiled with the ESP32 toolchain or run on boards** |
| Real mine use | **Not certified. Do not rely on it to protect anyone.** |

## Try it (no hardware)

Needs Python 3.9+ and a C++17 compiler (`g++` or `clang++`; on Windows, MinGW-w64).

```bash
python3 gateway/server.py --sim      # on Windows: python gateway/server.py --sim
```

Open http://localhost:8000, pick a zone on the map, then use the simulation controls:
leak methane, flood a tunnel, press SOS, break a sensor or destroy a node.

The simulator compiles the same `mars_core.h` that goes on the ESP32. Only the sensors and radio are pretend.

## How it works

```
Sensors → ESP32 node → ESP-NOW multi-hop → Gateway ESP32 → USB → Raspberry Pi 5 → Dashboard
          validate, assess,  reroutes, stores        Dijkstra route, event log
          local alarm        while cut off
```

- **Validate:** median filter; impossible or missing readings are marked `FAULT`.
- **Assess:** NORMAL, CAUTION or DANGER on the node itself, with debounce and hysteresis. The buzzer works without a network.
- **Communicate:** each node picks its best neighbour towards the gateway, using beacons, acknowledgements, retries and duplicate filtering.
- **Recover:** if a route dies, another is chosen; readings are kept and delivered later with their age.
- **Never false safety:** a silent node shows as UNKNOWN, a failed sensor cannot clear an alarm, and an uncalibrated gas sensor reads as FAULT.

## Targets from the proposal, measured in simulation

| Target | Result | How it was measured |
|---|---|---|
| Alert in under 2 s | slowest 1.2 s | 50 runs, 10% packet loss per hop, injected gas to gateway |
| Priority message delivery above 95% | 50 of 50 | same runs |
| Route recovery in under 10 s | slowest 2.3 s | 50 runs, relay node switched off |
| Node failure detected in under 5 s | about 3.6 s in one live run; the timeout is 4.5 s after the last report | dashboard |
| Faults and stale data flagged | covered by tests | not a statistical measurement |

A simulated radio is not rock. These numbers say the logic works, not how it performs underground.

## Tests

```bash
g++ -std=c++17 tests/test_core.cpp -o test_core && ./test_core
python3 tests/test_gateway.py
```

## Hardware

See [docs/hardware.md](docs/hardware.md). On the Pi:

```bash
pip install -r requirements.txt
python3 gateway/server.py --serial /dev/ttyUSB0 --host 0.0.0.0
```

Edit `gateway/mine.json` to match your node positions, tunnels and exits.

## Limitations and next steps

- Radio messages have a checksum but **no encryption or authentication**, so they can be forged.
- The dashboard has no login; only open it on a trusted network.
- No CO₂ sensor yet (needs an NDIR module). Worker health is an SOS button only.
- Location is the zone of the reporting node; workers are not tracked.
- Risk levels are rule-based. There is no machine-learning model yet.
- Thresholds are demonstration values and need calibration and DGMS review.
- ESP-NOW range in real tunnels is untested.
