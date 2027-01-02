#pragma once

#include "core/PhSubsystem.hpp"
#include "network/PhShowGroup.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

// This machine's place among those that play one show, as its settings
// (PhShowGroupSettings) or its launch (PhEngineConfig) say. While it follows,
// the scenes' contents count from the leader's moment (PhShowClock), and its
// scenes play as the leader's do: they are opened, started and stopped here,
// and what plays in them goes with it by itself (PhShowPlaying). Its Variables
// have the values of the leader's (PhShowVariables), and its Scene Flows are in
// the same state (PhShowFlows).
class PH_API PhShowGroupServer : public PhSubsystem {
public:
  PhShowGroupServer();
  ~PhShowGroupServer() override;

  bool initialize() override;
  void finalize() override;
  // Once a frame of the application, on the main thread: takes up what was
  // changed in the settings, and says how this machine is doing.
  void update();

  // From any thread.
  PhShowGroupState state() const;
  // In words: whom it follows, what is wrong.
  std::string status() const;
  std::vector<PhShowMachine> machines() const;
  // Null while it is in none.
  std::shared_ptr<PhShowGroup> group() const;

  // What one of the open scenes is called among the machines: its asset, as
  // the project names it, wherever each of them has the project. Key 0 for one
  // that takes no part.
  struct Place {
    uint64_t key = 0;
    std::string path;
    bool isInFlow = false; // as PhShowScene has it
  };
  Place placeOf(const std::string &sceneId) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
