#pragma once

#include <settings/PhSettings.hpp>

enum class PhGraphWires {
  Straight, // from pin to pin the shortest way
  Curved,   // out of a pin and into the next one level, as a cable hangs
};

// How a graph is drawn on its canvas.
//
// User scope: which wires someone finds easier to follow is theirs, whoever
// made the graph. Editor domain: a build draws no graph.
class PhGraphSettings : public PhSettings {
public:
  PhGraphWires wires = PhGraphWires::Straight;
};
