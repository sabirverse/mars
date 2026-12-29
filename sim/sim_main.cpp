// Real-time simulator. Reads commands on stdin, prints gateway reports as JSON lines.
#include <chrono>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include "world.h"

int main() {
  World w((uint32_t)std::chrono::steady_clock::now().time_since_epoch().count());
  std::mutex m;
  std::deque<std::string> commands;
  bool open = true;
  std::thread reader([&] {
    std::string line;
    while (std::getline(std::cin, line)) { std::lock_guard<std::mutex> g(m); commands.push_back(line); }
    std::lock_guard<std::mutex> g(m);
    open = false;
  });
  auto next = std::chrono::steady_clock::now();
  for (;;) {
    {
      std::lock_guard<std::mutex> g(m);
      if (!open) break;
      for (auto& c : commands) w.command(c);
      commands.clear();
    }
    w.step();
    char buf[512];
    for (auto& p : w.delivered) { mars::toJson(p, buf, sizeof buf); puts(buf); }
    if (!w.delivered.empty()) fflush(stdout);
    w.delivered.clear();
    next += std::chrono::milliseconds(50);
    std::this_thread::sleep_until(next);
  }
  reader.join();
}
