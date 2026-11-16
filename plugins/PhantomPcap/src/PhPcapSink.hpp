#pragma once

#include "PhPcapFrame.hpp"

#include <string>

// Where a player's frames go. Handed whole frames, so a sink decides how much
// of one it wants: the datagram in it, or all of it for the wire.
//
// Called on the player's thread only, except describe(), from any.
class PhPcapSink {
public:
  virtual ~PhPcapSink() = default;

  virtual void deliver(const PhPcapFrame &frame) = 0;
  // The capture jumped (a seek, a loop): what comes next does not follow what
  // came before.
  virtual void reset() {}
  // How it is going, for the player's status. Empty when there is nothing to
  // say.
  virtual std::string describe() const { return {}; }
};
