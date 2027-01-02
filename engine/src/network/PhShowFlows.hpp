#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhSceneDirector.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

class PhShowGroup;

// The Scene Flows of a show, in the same state on every machine: what is told
// is where the leader's go, and when a state takes over by its clock
// (PhSceneDirector::leads). Each machine makes it ready by itself.
//
// What its graph makes of it goes on at a follower's as well -- a pulse of a
// state that is entered is one there too -- but for asking for another state.
// Once the leader is gone its own graph does that again.
//
// Kept by PhShowGroupServer, on the main thread.
class PH_API PhShowFlows {
public:
  // What the flows that are open are called among the machines, by their
  // scenes.
  using Paths = std::map<std::string, std::string>;

  // Once a frame, as the leader and as a follower.
  void lead(PhShowGroup &group, const Paths &flows);
  void follow(const PhShowGroup &group, const Paths &flows);
  // Out of the group: they go on by themselves.
  void leave();

  // What one is shared as.
  static uint64_t keyOf(std::string_view path);
  // `offsetNs` is added to the moment in it.
  static std::string toBytes(const PhSceneFlowLead &lead, int64_t offsetNs);
  // Nothing for what is not whole.
  static std::optional<PhSceneFlowLead> fromBytes(std::string_view bytes,
                                                  int64_t offsetNs);

private:
  std::set<uint64_t> _told;
};
