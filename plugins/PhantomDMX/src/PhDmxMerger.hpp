#pragma once

#include "PhDmxPackets.hpp"

#include <chrono>
#include <map>
#include <string>
#include <vector>

// One universe made of what every source of it sends: a console, its backup,
// another program. The sources of the highest priority count, and of several
// of the same, each channel is the highest of theirs, as dimmers merge two
// consoles.
class PhDmxMerger {
public:
  using Clock = std::chrono::steady_clock;

  // False when it changes nothing by rule: overtaken by a later one, or from a
  // source too many.
  bool take(const PhDmxPacket &packet, Clock::time_point now);
  // Lets go of the sources that were silent for `timeout`. Whether one was.
  bool expire(Clock::time_point now, Clock::duration timeout);

  bool isLive() const { return !_sources.empty(); }
  // As the sources have it, and after the last one went as it was left.
  const PhDmxUniverse &levels() const { return _levels; }
  // Those that count, by name; an address for one that gives none.
  std::vector<std::string> names() const;

private:
  struct Source {
    std::string name;
    int priority = 0;
    int sequence = -1;
    Clock::time_point heard;
    PhDmxUniverse levels{};
  };
  int priority() const;
  void merge();

  std::map<std::string, Source> _sources;
  PhDmxUniverse _levels{};
};
