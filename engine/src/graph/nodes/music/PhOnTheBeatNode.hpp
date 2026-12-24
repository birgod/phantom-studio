#pragma once

#include "audio/PhBeatWait.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>

// Holds a pulse back until the next line of the music's grid, and fires on the
// first step there: for what changes with a picture, a colour or a switch. A
// player is on the sample with its own Quantize instead.
class PH_API PhOnTheBeatNode : public PhGraphNode {
private:
  std::string _every = "1 bar";
  PhBeatWait _wait;
  uint64_t _seenIn = 0;
  uint64_t _seenCancel = 0;
  uint64_t _pulses = 0;

public:
  PhOnTheBeatNode();

  const std::string &every() const { return _every; }
  void setEvery(const std::string &every);
  std::string everyOptions() const;

  void process() override;

protected:
  void onStart() override;
};
