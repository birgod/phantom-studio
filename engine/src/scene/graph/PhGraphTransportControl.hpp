#pragma once

#include "PhApi.hpp"
#include <cstdint>

class PhGraphNode;
class PhTransport;

/**
 * @brief Standard transport control ports for a player-owning graph node
 *
 * Adds exec pulses (play / pause / stop) plus a mute input to a node and applies
 * incoming pulses / values to a PhTransport each process(). Lets any source node
 * that owns a player be driven from the graph with the same exec convention as
 * PhAnimationNode, so a "reference" node and its "playback control" are one node.
 */
class PH_API PhGraphTransportControl {
public:
  // Add the control ports to a node (call in its constructor).
  static void addPorts(PhGraphNode &node);
  // Apply incoming pulses / values to the transport (call in process()).
  void apply(PhGraphNode &node, PhTransport &transport);

private:
  uint64_t _lastPlay = 0;
  uint64_t _lastPause = 0;
  uint64_t _lastStop = 0;
};
