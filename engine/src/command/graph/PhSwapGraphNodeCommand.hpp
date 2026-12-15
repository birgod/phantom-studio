#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>
#include <vector>

// Puts another node in a node's place: where it stands, and on its wires and
// the values set on its pins, by the pins' names.
class PH_API PhSwapGraphNodeCommand : public PhCommand {
  PhRef<PhGraphNode> _node;

  std::string _groupId; // empty = graph root
  std::shared_ptr<PhGraphNode> _former;
  std::shared_ptr<PhGraphNode> _next;
  std::vector<std::shared_ptr<PhGraphConnection>> _formerWires;
  std::vector<std::shared_ptr<PhGraphConnection>> _nextWires;

  void swap(const std::shared_ptr<PhGraphNode> &out,
            const std::vector<std::shared_ptr<PhGraphConnection>> &outWires,
            const std::shared_ptr<PhGraphNode> &in,
            const std::vector<std::shared_ptr<PhGraphConnection>> &inWires);

protected:
  explicit PhSwapGraphNodeCommand(PhGraphNode *node) : _node(node) {}
  // Why not this node; empty when it can be.
  virtual std::string whyNotSwap(const PhGraphNode &node) const = 0;
  // What takes the place of `node`; null to leave it.
  virtual std::shared_ptr<PhGraphNode> replacementFor(PhGraphNode &node) = 0;
  // The pin of `next` that takes the wires of `pin`, one of the node it
  // replaces; null to drop them.
  virtual PhGraphPort *counterpart(const PhGraphNode &next,
                                   const PhGraphPort &pin) const;

public:
  void execute() override;
  void undo() override;
  std::string whyNot() const override;
  // Null before it ran, or when there was nothing to put there.
  PhGraphNode *replacement() const { return _next.get(); }
};
