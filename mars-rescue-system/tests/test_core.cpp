// Tests for the node logic, plus measurements of the deck's targets in simulation.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include "../sim/world.h"

static int failures = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); failures++; } } while (0)

static void run(World& w, uint32_t ms) { for (uint32_t t = 0; t < ms; t += 50) w.step(); }
// Time until the gateway receives a matching report, or -1.
template <class F> static int until(World& w, uint32_t limit, F match) {
  size_t seen = w.delivered.size();
  for (uint32_t t = 50; t <= limit; t += 50) {
    w.step();
    for (; seen < w.delivered.size(); seen++) if (match(w.delivered[seen])) return (int)t;
  }
  return -1;
}
static mars::Sample good() { World w; return w.unit[1].sample; }

static void sensing() {
  mars::Assessor a; mars::Sample s = good();
  for (int i = 0; i < 5; i++) CHECK(a.update(s).level == mars::NORMAL);
  s.value[mars::CH4] = 3.0f;                       // one spike is filtered out
  CHECK(a.update(s).level == mars::NORMAL);
  s.value[mars::CH4] = 1.0f;
  CHECK(a.update(s).level == mars::NORMAL);
  s.value[mars::CH4] = 3.0f;
  mars::Assessment r{};
  for (int i = 0; i < 4; i++) r = a.update(s);
  CHECK(r.level == mars::DANGER);
  s.value[mars::CH4] = NAN;                        // failure must not clear the alarm
  r = a.update(s);
  CHECK(r.level == mars::DANGER && (r.flags & mars::FLAG_SENSOR_FAULT) && r.confidence < 100);
  mars::Assessor b; s = good(); s.value[mars::CO] = NAN;
  CHECK(b.update(s).level == mars::CAUTION);       // unknown is not safe
  s = good(); s.value[mars::TEMP] = 500;
  CHECK(mars::Assessor().update(s).faultMask == (1 << mars::TEMP));
  s = good(); s.sos = true;
  CHECK(mars::Assessor().update(s).level == mars::DANGER);
  s = good(); for (int c = 0; c < mars::CHANNELS; c++) s.fitted[c] = false;
  CHECK(mars::Assessor().update(s).level == mars::CAUTION);
}

static void wire() {
  mars::Packet p{}, q{};
  p.magic = mars::MAGIC; p.version = mars::VERSION; mars::seal(p);
  CHECK(mars::valid((uint8_t*)&p, sizeof p, q));
  ((uint8_t*)&p)[9] ^= 1;
  CHECK(!mars::valid((uint8_t*)&p, sizeof p, q));
  CHECK(!mars::valid((uint8_t*)&p, 3, q));
}

static void network() {
  World w(7); run(w, 8000);
  for (int i = 1; i < World::COUNT; i++) CHECK(w.unit[i].node->parent() != mars::NO_NODE);
  CHECK(w.unit[3].node->parent() == 2 || w.unit[3].node->parent() == 6);

  // Cut off, raise an alert, reconnect: the alert must still arrive.
  w.setLink(2, 3, false); w.setLink(3, 6, false); run(w, 8000);
  CHECK(w.unit[3].node->parent() == mars::NO_NODE);
  w.command("gas 3 4.0"); run(w, 3000);
  CHECK(w.unit[3].node->queued() > 0);
  w.command("gas 3 1.0"); run(w, 5000);
  w.setLink(3, 6, true);
  CHECK(until(w, 15000, [](const mars::Packet& p) { return p.src == 3 && p.level == mars::DANGER && p.ageMs > 5000; }) > 0);

  // No duplicate deliveries even with heavy loss.
  World d(3); d.loss = 0.3; run(d, 60000);
  std::set<std::pair<int, uint32_t>> keys;
  for (auto& p : d.delivered) CHECK(keys.insert({p.src, p.seq}).second);
}

static void targets() {
  int worstAlert = 0, worstRecovery = 0, sent = 0, got = 0;
  for (uint32_t seed = 1; seed <= 50; seed++) {
    World w(seed); w.loss = 0.10; run(w, 8000);
    int node = 1 + seed % 6;
    w.command("gas " + std::to_string(node) + " 4.0");
    int t = until(w, 20000, [&](const mars::Packet& p) { return p.src == node && p.level == mars::DANGER; });
    sent++; if (t > 0) { got++; worstAlert = std::max(worstAlert, t); }

    World r(seed); r.loss = 0.10; run(r, 8000);
    int relay = r.unit[3].node->parent();       // break the relay node 3 is using
    if (relay < 1 || relay > 6) continue;
    r.command("kill " + std::to_string(relay));
    int rec = until(r, 20000, [&](const mars::Packet& p) { return p.src == 3 && p.via != relay; });
    CHECK(rec > 0);
    worstRecovery = std::max(worstRecovery, rec);
  }
  printf("Simulated, 50 runs, 10%% packet loss per hop:\n");
  printf("  alerts delivered to gateway : %d/%d\n", got, sent);
  printf("  slowest alert               : %.2f s\n", worstAlert / 1000.0);
  printf("  slowest route recovery      : %.2f s\n", worstRecovery / 1000.0);
  CHECK(got * 100 > sent * 95);
  CHECK(worstRecovery > 0 && worstRecovery < 10000);
}

int main() {
  sensing(); wire(); network(); targets();
  printf(failures ? "%d check(s) failed\n" : "all node tests passed\n", failures);
  return failures ? 1 : 0;
}
