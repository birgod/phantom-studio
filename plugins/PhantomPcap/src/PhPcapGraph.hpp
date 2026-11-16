#pragma once

#include <scene/graph/PhGraphNode.hpp>
#include <scene/graph/PhGraphPort.hpp>

#include <cstdint>

// Whether the exec pin has pulsed since `last`.
inline bool phPcapPulsed(PhGraphNode &node, const char *name, uint64_t &last) {
  auto *port = node.findInput(name);
  if (!port)
    return false;
  const uint64_t revision = port->revision();
  if (revision == 0 || revision == last)
    return false;
  last = revision;
  return true;
}
