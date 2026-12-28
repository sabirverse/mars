// M.A.R.S. node logic. Plain C++ so the same code runs on the ESP32 and in the simulator.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

namespace mars {

enum Channel : uint8_t { CH4, CO, AIR, WATER, TEMP, HUM, VIB, CHANNELS };
enum Level : uint8_t { NORMAL, CAUTION, DANGER };
enum Flag : uint8_t { FLAG_SOS = 1, FLAG_SENSOR_FAULT = 2, FLAG_LOW_BATTERY = 4, FLAG_EVENT = 8 };  // EVENT: something changed, never discard for a newer reading

inline const char* channelName(int c) {
  static const char* n[CHANNELS] = {"ch4", "co", "air", "water", "temp", "hum", "vib"};
  return n[c];
}

// Demonstration thresholds only. They are NOT regulatory limits and must be
// replaced after calibrating real sensors against DGMS requirements.
struct Limit { float minValid, maxValid, caution, danger; bool critical; };
inline const Limit& limitFor(int c) {
  static const Limit t[CHANNELS] = {
    {0.0f, 20.0f, 1.5f, 2.5f, true},    // CH4: ratio to calibrated clean-air voltage
    {0.0f, 20.0f, 1.5f, 2.5f, true},    // CO: same
    {0.0f, 20.0f, 1.8f, 3.0f, false},   // air quality / VOC: same
    {0.0f, 100.0f, 30.0f, 60.0f, true}, // water probe, percent
    {-20.0f, 80.0f, 35.0f, 45.0f, true},// temperature, C
    {0.0f, 100.0f, 101.0f, 101.0f, false}, // humidity, information only
    {0.0f, 16.0f, 0.35f, 1.0f, false},  // vibration, g away from rest
  };
  return t[c];
}

struct Sample {
  float value[CHANNELS];  // NAN means the sensor gave no usable reading
  bool fitted[CHANNELS];
  bool sos;
  uint8_t battery;        // percent
};

struct Assessment {
  Level level;
  uint8_t flags;
  uint8_t faultMask;      // bit per channel
  uint8_t fittedMask;
  uint8_t confidence;     // percent of fitted sensors that are healthy
  float value[CHANNELS];  // filtered
};

// Median filter, fault detection and a risk level with debounce and hysteresis.
class Assessor {
 public:
  Assessment update(const Sample& s) {
    Assessment a{};
    int fitted = 0, healthy = 0;
    Level worst = NORMAL;
    for (int c = 0; c < CHANNELS; c++) {
      a.value[c] = NAN;
      if (!s.fitted[c]) continue;
      fitted++;
      a.fittedMask |= 1 << c;
      const Limit& l = limitFor(c);
      float v = s.value[c];
      if (isnan(v) || v < l.minValid || v > l.maxValid) {
        a.faultMask |= 1 << c;
        count_[c] = 0;  // restart the filter after a fault
        // A failed sensor must never lower an alarm it had raised.
        if (held_[c] > worst) worst = held_[c];
        if (l.critical && worst < CAUTION) worst = CAUTION;
        continue;
      }
      healthy++;
      window_[c][next_[c]] = v;
      next_[c] = (next_[c] + 1) % N;
      if (count_[c] < N) count_[c]++;
      float m = median(c);
      a.value[c] = m;
      Level now = m >= l.danger ? DANGER : m >= l.caution ? CAUTION : NORMAL;
      if (now > held_[c]) {
        below_[c] = 0;
        if (++above_[c] >= 2) { held_[c] = now; above_[c] = 0; }
      } else if (now < held_[c]) {
        above_[c] = 0;
        if (++below_[c] >= 10) { held_[c] = now; below_[c] = 0; }
      } else {
        above_[c] = below_[c] = 0;
      }
      if (held_[c] > worst) worst = held_[c];
    }
    if (a.faultMask) a.flags |= FLAG_SENSOR_FAULT;
    if (s.sos) { a.flags |= FLAG_SOS; worst = DANGER; }
    if (s.battery < 20) a.flags |= FLAG_LOW_BATTERY;
    a.level = worst;
    a.confidence = fitted ? (uint8_t)(100 * healthy / fitted) : 0;
    if (!fitted && a.level < CAUTION) a.level = CAUTION;
    return a;
  }

 private:
  static const int N = 3;
  float window_[CHANNELS][N] = {};
  int next_[CHANNELS] = {}, count_[CHANNELS] = {}, above_[CHANNELS] = {}, below_[CHANNELS] = {};
  Level held_[CHANNELS] = {};

  float median(int c) const {
    if (count_[c] < N) return window_[c][(next_[c] + N - 1) % N];
    float x = window_[c][0], y = window_[c][1], z = window_[c][2];
    return fmaxf(fminf(x, y), fminf(fmaxf(x, y), z));
  }
};

// ---------- wire format (little-endian on both ESP32 and PC) ----------
enum Type : uint8_t { BEACON = 1, DATA = 2, ACK = 3 };
const uint8_t GATEWAY_ID = 0, NO_NODE = 255, VERSION = 1;
const uint16_t MAGIC = 0x524D, NO_ROUTE = 0xFFFF;

#pragma pack(push, 1)
struct Packet {
  uint16_t magic;
  uint8_t version, type;
  uint8_t src;        // node that made the report
  uint8_t from;       // node transmitting this hop
  uint8_t to;         // intended next hop (NO_NODE = everyone)
  uint8_t ttl, hops;
  uint16_t boot;      // changes at every restart so old sequence numbers are not confused
  uint32_t seq;
  uint32_t ageMs;     // how long ago the measurement was taken
  // beacon fields
  uint16_t cost;
  uint8_t parent;
  uint32_t rootSeq;
  // report fields
  uint8_t level, flags, faultMask, fittedMask, confidence, battery, via;
  int16_t value[CHANNELS];  // x100, INT16_MIN = no reading
  uint16_t crc;
};
#pragma pack(pop)
static_assert(sizeof(Packet) <= 250, "must fit in one ESP-NOW frame");

inline uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t c = 0xFFFF;
  while (n--) {
    c ^= (uint16_t)(*d++) << 8;
    for (int i = 0; i < 8; i++) c = (c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1;
  }
  return c;
}
inline void seal(Packet& p) { p.crc = crc16((const uint8_t*)&p, sizeof p - 2); }
inline bool valid(const uint8_t* d, size_t n, Packet& p) {
  if (n != sizeof(Packet)) return false;
  memcpy(&p, d, n);
  return p.magic == MAGIC && p.version == VERSION && p.crc == crc16(d, n - 2);
}

// One line of JSON per delivered report: the gateway ESP32 and the simulator both print this.
inline int toJson(const Packet& p, char* out, size_t cap) {
  int n = snprintf(out, cap,
      "{\"node\":%u,\"boot\":%u,\"seq\":%lu,\"age_ms\":%lu,\"hops\":%u,\"via\":%u,\"level\":%u,"
      "\"flags\":%u,\"confidence\":%u,\"battery\":%u",
      p.src, p.boot, (unsigned long)p.seq, (unsigned long)p.ageMs, p.hops, p.via, p.level,
      p.flags, p.confidence, p.battery);
  for (int c = 0; c < CHANNELS && n < (int)cap; c++) {
    if (!(p.fittedMask & (1 << c))) continue;
    if (p.faultMask & (1 << c))
      n += snprintf(out + n, cap - n, ",\"%s\":null", channelName(c));
    else
      n += snprintf(out + n, cap - n, ",\"%s\":%.2f", channelName(c), p.value[c] / 100.0);
  }
  if (n < (int)cap) n += snprintf(out + n, cap - n, "}");
  return n;
}

// ---------- multi-hop mesh ----------
struct Radio {
  virtual void send(const Packet& p) = 0;     // broadcast to whoever is in range
  virtual void deliver(const Packet&) {}      // gateway only
  virtual ~Radio() {}
};

class Node {
 public:
  static const uint32_t BEACON_MS = 1000, NEIGHBOUR_MS = 3500, ACK_MS = 250, REPORT_MS = 1000;
  static const int NEIGHBOURS = 12, QUEUE = 32, SEEN = 96, MAX_TRIES = 3;

  Node(uint8_t id, uint16_t boot, Radio& radio) : id_(id), boot_(boot), radio_(radio) {}

  uint8_t parent() const { return parent_; }
  uint32_t dropped() const { return dropped_; }
  int queued() const { int n = 0; for (auto& q : queue_) n += q.used; return n; }

  // Call with each new assessment. Changes are sent at once, otherwise once a second.
  void report(const Assessment& a, uint8_t battery, uint32_t now) {
    if (id_ == GATEWAY_ID) return;
    bool changed = !reported_ || a.level != lastLevel_ || a.flags != lastFlags_ || a.faultMask != lastFault_;
    if (!changed && now - lastReport_ < REPORT_MS) return;
    reported_ = true; lastReport_ = now; lastLevel_ = a.level; lastFlags_ = a.flags; lastFault_ = a.faultMask;
    Packet p = blank(DATA);
    p.src = id_; p.ttl = 16; p.boot = boot_; p.seq = ++seq_;
    p.level = a.level; p.flags = a.flags | (changed ? FLAG_EVENT : 0); p.faultMask = a.faultMask; p.fittedMask = a.fittedMask;
    p.confidence = a.confidence; p.battery = battery;
    for (int c = 0; c < CHANNELS; c++)
      p.value[c] = isnan(a.value[c]) ? INT16_MIN : (int16_t)lroundf(a.value[c] * 100);
    enqueue(p, now);
  }

  void receive(const Packet& p, uint32_t now) {
    if (p.from == id_) return;
    if (p.type == BEACON) { onBeacon(p, now); return; }
    if (p.to != id_) return;
    if (p.type == ACK) {
      for (auto& q : queue_)
        if (q.used && q.p.src == p.src && q.p.seq == p.seq && q.p.boot == p.boot && p.from == q.sentTo) {
          q.used = false;
          if (Neighbour* n = find(p.from)) n->fails = 0;
        }
      return;
    }
    if (p.type != DATA) return;
    if (seen(p)) { ack(p); return; }  // our earlier ACK was lost
    if (id_ == GATEWAY_ID) {
      remember(p); ack(p); radio_.deliver(p); return;
    }
    if (p.ttl <= 1) return;
    Packet f = p;
    f.ttl--; f.hops++;
    if (enqueue(f, now)) { remember(p); ack(p); }
  }

  void tick(uint32_t now) {
    if (now - lastBeacon_ >= BEACON_MS || !beaconed_) {
      beaconed_ = true; lastBeacon_ = now;
      if (id_ == GATEWAY_ID) rootSeq_++;
      else choose(now);
      Packet b = blank(BEACON);
      b.cost = id_ == GATEWAY_ID ? 0 : cost_;
      b.parent = parent_; b.rootSeq = rootSeq_;
      b.level = lastLevel_;
      transmit(b);
    }
    if (id_ == GATEWAY_ID) return;
    // One packet in flight at a time: alerts first, then oldest.
    Item* best = nullptr;
    for (auto& q : queue_) {
      if (!q.used) continue;
      if (q.tries && now - q.sentAt < ACK_MS) return;
      if (!best || q.urgent > best->urgent || (q.urgent == best->urgent && q.order < best->order)) best = &q;
    }
    if (!best) return;
    if (best->tries >= MAX_TRIES) {  // the parent is not answering: try another route
      if (Neighbour* n = find(best->sentTo)) n->fails++;
      best->tries = 0;               // keep the packet (store and forward)
      choose(now);
    }
    if (parent_ == NO_NODE) return;
    Packet p = best->p;
    p.from = id_; p.to = parent_;
    p.ageMs = best->p.ageMs + (now - best->queuedAt);
    if (p.src == id_) p.via = parent_;
    best->sentTo = parent_; best->sentAt = now; best->tries++;
    transmit(p);
  }

 private:
  struct Neighbour { uint8_t id = NO_NODE, parent = NO_NODE, level = 0, fails = 0; uint16_t cost = NO_ROUTE; uint32_t heard = 0, rootSeq = 0; };
  struct Item { bool used = false, urgent = false, keep = false; uint8_t tries = 0, sentTo = NO_NODE; uint32_t queuedAt = 0, sentAt = 0, order = 0; Packet p; };
  struct Key { uint8_t src = NO_NODE; uint16_t boot = 0; uint32_t seq = 0; };

  uint8_t id_;
  uint16_t boot_;
  Radio& radio_;
  uint8_t parent_ = NO_NODE, lastLevel_ = 0, lastFlags_ = 0, lastFault_ = 0;
  uint16_t cost_ = NO_ROUTE;
  uint32_t seq_ = 0, rootSeq_ = 0, order_ = 0, dropped_ = 0, lastBeacon_ = 0, lastReport_ = 0;
  bool beaconed_ = false, reported_ = false;
  Neighbour nb_[NEIGHBOURS];
  Item queue_[QUEUE];
  Key seen_[SEEN];
  int seenNext_ = 0;

  Packet blank(Type t) const {
    Packet p; memset(&p, 0, sizeof p);
    p.magic = MAGIC; p.version = VERSION; p.type = t; p.src = id_; p.from = id_; p.to = NO_NODE; p.parent = NO_NODE; p.via = NO_NODE;
    return p;
  }
  void transmit(Packet& p) { seal(p); radio_.send(p); }
  void ack(const Packet& d) {
    Packet a = blank(ACK);
    a.src = d.src; a.seq = d.seq; a.boot = d.boot; a.to = d.from;
    transmit(a);
  }
  Neighbour* find(uint8_t id) {
    for (auto& n : nb_) if (n.id == id) return &n;
    return nullptr;
  }
  void onBeacon(const Packet& p, uint32_t now) {
    Neighbour* n = find(p.from);
    if (!n) {
      for (auto& x : nb_)
        if (x.id == NO_NODE || now - x.heard > NEIGHBOUR_MS) { n = &x; break; }
      if (!n) return;
      *n = Neighbour();
      n->id = p.from;
    }
    // A neighbour we had written off gets another chance as it keeps beaconing.
    if (n->fails) n->fails--;
    n->heard = now; n->cost = p.cost; n->parent = p.parent; n->level = p.level; n->rootSeq = p.rootSeq;
    if (id_ != GATEWAY_ID && p.rootSeq > rootSeq_) rootSeq_ = p.rootSeq;
  }
  // Cost = hops, plus a penalty for unreliable links and for relaying through a danger zone.
  uint32_t via(const Neighbour& n, uint32_t now) const {
    if (n.id == NO_NODE || n.cost == NO_ROUTE || n.parent == id_) return NO_ROUTE;
    if (now - n.heard > NEIGHBOUR_MS) return NO_ROUTE;
    if (n.rootSeq + 6 < rootSeq_) return NO_ROUTE;  // its path to the gateway is out of date
    uint32_t c = n.cost + 10u + n.fails * 25u + (n.level == DANGER ? 15u : 0u);
    return c >= 200 ? NO_ROUTE : c;
  }
  void choose(uint32_t now) {
    uint32_t best = NO_ROUTE, current = NO_ROUTE;
    uint8_t who = NO_NODE;
    for (auto& n : nb_) {
      uint32_t c = via(n, now);
      if (n.id == parent_) current = c;
      if (c < best) { best = c; who = n.id; }
    }
    if (current != NO_ROUTE && best + 5 > current) { cost_ = current; return; }  // avoid flapping
    parent_ = who; cost_ = best;
  }
  // Changes are all kept. Repeated readings collapse to the newest one per node.
  bool enqueue(const Packet& p, uint32_t now) {
    bool keep = p.flags & FLAG_EVENT;
    bool urgent = keep || p.level != NORMAL || (p.flags & (FLAG_SOS | FLAG_SENSOR_FAULT));
    Item* slot = nullptr;
    if (!keep)
      for (auto& q : queue_)
        if (q.used && !q.keep && q.p.src == p.src && q.tries == 0) { slot = &q; break; }
    if (!slot)
      for (auto& q : queue_) if (!q.used) { slot = &q; break; }
    if (!slot) {  // full: give up the least important, oldest entry
      auto rank = [](const Item& q) { return q.keep * 2 + q.urgent; };
      for (auto& q : queue_)
        if (!slot || rank(q) < rank(*slot) || (rank(q) == rank(*slot) && q.order < slot->order)) slot = &q;
      dropped_++;
      if (rank(*slot) > keep * 2 + urgent) return false;
    }
    slot->used = true; slot->urgent = urgent; slot->keep = keep; slot->tries = 0; slot->queuedAt = now; slot->order = ++order_; slot->p = p;
    return true;
  }
  bool seen(const Packet& p) const {
    for (auto& k : seen_) if (k.src == p.src && k.seq == p.seq && k.boot == p.boot) return true;
    return false;
  }
  void remember(const Packet& p) {
    seen_[seenNext_] = Key{p.src, p.boot, p.seq};
    seenNext_ = (seenNext_ + 1) % SEEN;
  }
};

}  // namespace mars
