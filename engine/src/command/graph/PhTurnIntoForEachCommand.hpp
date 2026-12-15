#pragma once

#include "command/graph/PhSwapGraphNodeCommand.hpp"
#include "scene/graph/run/PhGraphConversion.hpp"

// Makes a group run once for each element of a list: what was tried out on one
// is what is done with all of them.
class PH_API PhTurnIntoForEachCommand : public PhSwapGraphNodeCommand {
  PhForEachPins _pins;

protected:
  std::string whyNotSwap(const PhGraphNode &node) const override;
  std::shared_ptr<PhGraphNode> replacementFor(PhGraphNode &node) override;
  PhGraphPort *counterpart(const PhGraphNode &next,
                           const PhGraphPort &pin) const override;

public:
  explicit PhTurnIntoForEachCommand(PhGraphNode *group)
      : PhSwapGraphNodeCommand(group) {}
  std::string getName() const override { return "Turn Into For Each"; }
};
