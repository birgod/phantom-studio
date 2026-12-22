#pragma once

#include "graph/PhGraphNode.hpp"
#include "graph/PhSignalGraphNode.hpp"

#include <memory>
#include <string>
#include <vector>

// As many signal pins of a kind as a node is told to have, called 1, 2, 3 ...
// Those taken away are kept, and come back with their wires when the number
// goes up again.
class PhSignalPinRow {
private:
  std::vector<std::shared_ptr<PhGraphPort>> _former; // the last taken away last
  int _count = 0;

public:
  int count() const { return _count; }

  void resize(PhGraphNode &node, PhGraphPortDirection direction, int count) {
    const bool in = direction == PhGraphPortDirection::Input;
    for (; _count < count; ++_count) {
      const std::string name = std::to_string(_count + 1);
      if (!_former.empty() && _former.back()->name() == name) {
        node.addPort(std::move(_former.back()));
        _former.pop_back();
      } else if (in) {
        node.addDataInput(name, PhSignalGraphNode::kSignalType);
      } else {
        node.addDataOutput(name, PhSignalGraphNode::kSignalType);
      }
    }
    for (; _count > count; --_count) {
      const std::string name = std::to_string(_count);
      if (PhGraphPort *port = in ? node.findInput(name) : node.findOutput(name))
        _former.push_back(node.detachPort(port));
    }
  }
};
