#pragma once

#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

class PhShowGroup;

// The musical clock (PhMusicalClock), the same on every machine of a show: what
// waits for a bar waits for the same one everywhere. What is told is where the
// leader's music was at a moment of its clock, and how fast it goes.
//
// A leader whose music has not played yet says nothing, and leaves a follower
// its own. Kept by PhShowGroupServer, on the main thread.
class PH_API PhShowMusic {
public:
  // Once a frame, as the leader and as a follower.
  void lead(PhShowGroup &group);
  void follow(const PhShowGroup &group);
  // Out of the group: the music goes on as it is.
  void leave() { *this = {}; }

  struct Told {
    bool playing = false;
    double quarter = 0.0;
    int64_t atNs = 0; // where it is `quarter`, on the leader's clock
    double tempo = 120.0;
    int beatsPerBar = 4;
    int beatUnit = 4;
    bool operator==(const Told &) const = default;
  };
  // What it is shared as.
  static uint64_t key();
  static std::string toBytes(const Told &told);
  // Nothing for what is not whole.
  static std::optional<Told> fromBytes(std::string_view bytes);

private:
  using Clock = std::chrono::steady_clock;

  Clock::time_point _next{};
  std::optional<Told> _told; // the last, as the leader or as a follower
};
