#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <memory>
#include <string>
#include <vector>

// Gives a graph node's property a pin that drives it, or takes the pin away
// (PhGraphNode::exposeProperty). Taking it keeps the pin and its wires, so undo
// puts back the same pin, id and connections.
class PH_API PhPropertyPinCommand : public PhCommand {
  PhRef<PhGraphNode> _node;
  std::string _property;
  bool _exposed;

  bool _done = false;
  std::shared_ptr<PhGraphPort> _pin; // while the pin is off the node
  std::vector<std::shared_ptr<PhGraphConnection>> _wires;

  void attach();
  void detach();

public:
  PhPropertyPinCommand(PhGraphNode *node, std::string property, bool exposed)
      : _node(node), _property(std::move(property)), _exposed(exposed) {}

  void execute() override;
  void undo() override;
  std::string whyNot() const override;
  std::string getName() const override {
    return _exposed ? "Drive " + _property + " From a Pin"
                    : "Remove the " + _property + " Pin";
  }
};
