#pragma once

#include "command/graph/PhSwapGraphNodeCommand.hpp"

// Turns a node that is another graph into a group with that graph's contents
// for its own: edited here, and no longer following the file.
class PH_API PhUnpackGraphCommand : public PhSwapGraphNodeCommand {
protected:
  std::string whyNotSwap(const PhGraphNode &node) const override;
  std::shared_ptr<PhGraphNode> replacementFor(PhGraphNode &node) override;

public:
  explicit PhUnpackGraphCommand(PhGraphNode *node)
      : PhSwapGraphNodeCommand(node) {}
  std::string getName() const override { return "Unpack to Group"; }
};
