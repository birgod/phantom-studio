#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

// What all the channels are together: how many, their sum and average, the
// lowest and the highest, and the name of the highest. One that is not a finite
// number is left out. All are 0 of none.
class PH_API PhAnalyzeChannelsNode : public PhGraphNode {
public:
  PhAnalyzeChannelsNode();

  void process() override;
};
