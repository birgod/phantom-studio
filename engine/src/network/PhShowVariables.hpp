#pragma once

#include "reflection/PhApi.hpp"
#include "resource/control/PhVariablesResource.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class PhShowGroup;

// The values of the project's Variables, the same on every machine of a show:
// a sensor or a knob is at the leader's only. What is told is what each was set
// to, and a fade as where it goes and since when, so that all are as far with
// it at any moment.
//
// Kept by PhShowGroupServer, on the main thread.
class PH_API PhShowVariables {
public:
  // Once a frame, as the leader and as a follower.
  void lead(PhShowGroup &group);
  void follow(const PhShowGroup &group);
  // Out of the group: the values stay as they are.
  void leave();

  using Settings = std::vector<PhVariablesResource::Setting>;
  static std::string toBytes(const Settings &settings);
  // Nothing for what is not whole. Fades start by `offsetNs` less than told.
  static std::optional<Settings> fromBytes(std::string_view bytes,
                                           int64_t offsetNs);

private:
  using Clock = std::chrono::steady_clock;

  Clock::time_point _nextLook{};

  // The leader's.
  uint64_t _told = 0;               // PhVariablesResource::changes()
  std::map<uint64_t, bool> _shared; // whether it was, or is too long

  // A follower's.
  struct Heard {
    uint32_t revision = 0;
    Settings settings;
    bool isAnimated = false; // any of them
    bool isNew = true;
  };
  std::map<uint64_t, Heard> _heard;
  uint64_t _heardChanges = 0;
  bool _follows = false;
};
