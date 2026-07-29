#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhScriptHost.hpp"

// Carries a script class as a graph node. Unlike PhScriptNode -- which runs an
// expression and is a node in its own right -- the class here *is* the node
// type: its ports and its process() come from the script.
//
// Ports are declared by the script in `on_load`, where it can call the node's
// own addInput / addOutput through the reflected surface. The engine base is
// listed first on purpose -- see PhScriptHost.
class PH_API PhScriptGraphNode : public PhGraphNode, public PhScriptHost {
public:
  PhScriptGraphNode() = default;
  ~PhScriptGraphNode() override = default;

  PhScriptGraphNode(const PhScriptGraphNode &) = delete;
  PhScriptGraphNode &operator=(const PhScriptGraphNode &) = delete;

  PhTypeInfo *getTypeInfo() const override;

  bool reloadScript();

  void process() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onUpdate(double deltaTime) override;

  PhObject *scriptOwner() override { return this; }
};
