#pragma once

#include "network/PhShowPlayback.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>

class PhScene;
class PhShowGroup;

// How a scene plays in a show of several machines (PhShowGroup): where this one
// leads, what its players do is told to the others; where it follows, they are
// made to do as the leader's do -- started on one moment, put where those are,
// and kept there though the clocks of the two machines' sound drift apart.
//
// Looked at once a step, on the scene's own thread.
class PH_API PhShowPlaying {
public:
  PhShowPlaying();
  ~PhShowPlaying();
  PhShowPlaying(const PhShowPlaying &) = delete;
  PhShowPlaying &operator=(const PhShowPlaying &) = delete;

  // As the scene starts: how long it has run at the leader already, for what
  // counts from its beginning.
  double begin(const PhScene &scene);
  // How long this step is, `elapsed` having gone by here: a little more or less
  // while the scene has not run as long as it has at the leader.
  double step(double elapsed);

  // Every step begins with this, whether the scene runs or not.
  void look(const PhScene &scene);
  // Before the scene steps: its players as the leader's are.
  void follow(PhScene &scene);
  // And after, whether it runs or not: as they now are, for the others.
  void lead(PhScene &scene);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
