#pragma once

#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// What plays where on the machine that leads a show, as it tells the others
// (PhShowGroup). Moments are of the leader's clock.

// One player of a scene: a timeline, a movie, a sound.
struct PhShowPlayhead {
  uint64_t key = 0; // of the object it is, phShowKey of its id
  PhPlaybackState state = PhPlaybackState::Stopped;
  // A timeline plays it: whoever follows leaves it to its own.
  bool isConducted = false;
  bool loop = false;
  float rate = 1.0f;
  int64_t atNs = 0;
  // At that moment. Not wound back to within its length: before its beginning
  // it is still to start.
  double position = 0.0;

  bool isPlaying() const { return state == PhPlaybackState::Playing; }
  double positionAt(int64_t leaderNs) const {
    return isPlaying() ? position + static_cast<double>(leaderNs - atNs) *
                                        1e-9 * static_cast<double>(rate)
                       : position;
  }
};

struct PhShowScene {
  enum class State : uint8_t { Stopped, Running, Paused, Closed };

  uint64_t key = 0; // phShowKey of its path
  std::string path; // of its asset, as the project names it
  State state = State::Stopped;
  // Another each time it starts, from which the followers' start anew too.
  uint64_t run = 0;
  // How long it has run at that moment: what its steps came to.
  int64_t atNs = 0;
  double age = 0.0;
  // A Scene Flow has it play, and has it do so on each machine by itself
  // (PhShowFlows): nobody else starts or stops it.
  bool isInFlow = false;
  std::vector<PhShowPlayhead> heads;

  double ageAt(int64_t leaderNs) const {
    return state == State::Running
               ? age + static_cast<double>(leaderNs - atNs) * 1e-9
               : age;
  }
};

// The same on every machine and in every build.
constexpr uint64_t phShowKey(std::string_view text) {
  uint64_t hash = 0xcbf29ce484222325u; // FNV-1a
  for (const char c : text)
    hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3u;
  return hash;
}
