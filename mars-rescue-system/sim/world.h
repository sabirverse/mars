// A virtual mine: real node code, pretend sensors and a lossy pretend radio.
#pragma once
#include <deque>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "../firmware/mars_node/mars_core.h"

struct World {
  static const int COUNT = 7;  // gateway (0) + six nodes
  struct Port : mars::Radio {
    World* w; int id;
    void send(const mars::Packet& p) override { w->air.push_back({id, p}); }
    void deliver(const mars::Packet& p) override { w->delivered.push_back(p); }
  };
  struct Unit {
    Port port;
    std::unique_ptr<mars::Node> node;
    mars::Assessor assessor;
    mars::Sample sample{};
    bool alive = true;
    mars::Assessment last{};
  };

  Unit unit[COUNT];
  std::set<std::pair<int, int>> links, cut;
  std::deque<std::pair<int, mars::Packet>> air;
  std::vector<mars::Packet> delivered;
  std::mt19937 rng;
  double loss = 0.02;
  uint32_t now = 0;
  uint16_t boot = 1;

  explicit World(uint32_t seed = 1) : rng(seed) {
    // Must match gateway/mine.json
    for (auto l : {std::pair<int, int>{0, 1}, {1, 2}, {2, 3}, {0, 4}, {4, 5}, {5, 6}, {1, 4}, {2, 5}, {3, 6}})
      links.insert(l);
    for (int i = 0; i < COUNT; i++) { unit[i].port.w = this; unit[i].port.id = i; restart(i); }
  }

  void restart(int i) {
    Unit& u = unit[i];
    u.node.reset(new mars::Node((uint8_t)i, boot++, u.port));
    u.assessor = mars::Assessor();
    u.alive = true;
    healthy(i);
  }
  void healthy(int i) {
    mars::Sample& s = unit[i].sample;
    const float v[mars::CHANNELS] = {1.0f, 1.0f, 1.0f, 2.0f, 29.0f, 62.0f, 0.02f};
    for (int c = 0; c < mars::CHANNELS; c++) { s.value[c] = v[c]; s.fitted[c] = true; }
    s.sos = false;
    s.battery = 92 - i * 4;
  }
  bool linked(int a, int b) const {
    auto k = a < b ? std::make_pair(a, b) : std::make_pair(b, a);
    return links.count(k) && !cut.count(k);
  }
  void setLink(int a, int b, bool up) {
    auto k = a < b ? std::make_pair(a, b) : std::make_pair(b, a);
    if (up) cut.erase(k); else cut.insert(k);
  }

  // Advance the world by 50 ms.
  void step() {
    now += 50;
    std::uniform_real_distribution<double> r(0, 1);
    std::deque<std::pair<int, mars::Packet>> batch;
    batch.swap(air);
    for (auto& f : batch) {
      if (!unit[f.first].alive) continue;
      for (int i = 0; i < COUNT; i++) {
        if (i == f.first || !unit[i].alive || !linked(f.first, i) || r(rng) < loss) continue;
        mars::Packet p;
        if (mars::valid((const uint8_t*)&f.second, sizeof f.second, p)) unit[i].node->receive(p, now);
      }
    }
    for (int i = 0; i < COUNT; i++) {
      Unit& u = unit[i];
      if (!u.alive) continue;
      if (i && now % 200 == 0) {
        u.last = u.assessor.update(u.sample);
        u.node->report(u.last, u.sample.battery, now);
      }
      u.node->tick(now);
    }
  }

  // Text commands used by the dashboard's simulation controls.
  bool command(const std::string& line) {
    char op[16] = {0}; int a = 0; float x = 0;
    int n = sscanf(line.c_str(), "%15s %d %f", op, &a, &x);
    std::string o = op;
    if (o == "reset") { cut.clear(); loss = 0.02; for (int i = 0; i < COUNT; i++) restart(i); air.clear(); return true; }
    if (n < 2) return false;
    if (o == "loss") { if (a < 0 || a > 90) return false; loss = a / 100.0; return true; }
    if (o == "link") {
      int b = (int)x, up = 0;
      if (sscanf(line.c_str(), "%*s %*d %*d %d", &up) != 1 || a < 0 || a >= COUNT || b < 0 || b >= COUNT) return false;
      setLink(a, b, up != 0); return true;
    }
    if (a < 1 || a >= COUNT) return false;
    mars::Sample& s = unit[a].sample;
    if (o == "gas" && n == 3) s.value[mars::CH4] = x;
    else if (o == "co" && n == 3) s.value[mars::CO] = x;
    else if (o == "water" && n == 3) s.value[mars::WATER] = x;
    else if (o == "temp" && n == 3) s.value[mars::TEMP] = x;
    else if (o == "fault") s.value[mars::CH4] = NAN;
    else if (o == "sos") s.sos = true;
    else if (o == "kill") unit[a].alive = false;
    else if (o == "revive") restart(a);
    else if (o == "clear") healthy(a);
    else return false;
    return true;
  }
};
