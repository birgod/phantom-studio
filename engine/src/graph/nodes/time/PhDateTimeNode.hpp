#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

// Source node: outputs the current local system date/time on each process().
// Emits the value both as a PhDateTime object ("datetime") and as a Unix
// timestamp ("unix") so numeric nodes (Math, Compare, ...) can consume it.
class PH_API PhDateTimeNode : public PhGraphNode {
public:
  PhDateTimeNode();

  void process() override;
};
