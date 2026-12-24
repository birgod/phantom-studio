#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

class PhCueGridResource;
class PhObject;

/**
 * @brief Plays a Cue Grid: starts what is asked for on its line of the music
 *
 * What starts is told of it ahead, and what it takes over from as well, so
 * that one ends and the other begins on one sample. What is inside of a
 * Switcher is shown as it begins; where the Switcher takes its time over that,
 * the one before plays on until it is out of sight.
 *
 * The players may be in any open scene, or in the graph of `owner`: they are
 * reached as a Transport node reaches its own.
 *
 * On a machine that follows another (PhShowGroup) which plays the same grid it
 * does as that one does, and nothing that is asked for here.
 */
class PH_API PhCueGridPlayer {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // On whose thread all of this is called.
  explicit PhCueGridPlayer(const PhObject &owner);
  ~PhCueGridPlayer();
  PhCueGridPlayer(const PhCueGridPlayer &) = delete;
  PhCueGridPlayer &operator=(const PhCueGridPlayer &) = delete;

  // What its cells play is its own to start from then on. False when somebody
  // else plays the grid.
  bool begin(const std::shared_ptr<PhCueGridResource> &grid);
  // And stopped with it.
  void end();
  bool isPlaying() const;

  // Once a frame. `moment` is when what is started now may be heard
  // (PhGraph::startMoment). The rows that began with this one.
  std::vector<int> step(double moment);

  // What is wrong, the first of it; empty when nothing is.
  std::string error() const;
};
