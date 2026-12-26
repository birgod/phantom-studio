#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>

class PhComponent;
class PhSceneNode;

// Makes what the prefab or the model on `node` shows nodes as any, with the
// values they have here: it is no longer used there, and what becomes of its
// file is nothing to them.
class PH_API PhDetachPrefabCommand : public PhCommand {
  PhRef<PhSceneNode> _node;
  std::shared_ptr<PhComponent> _component;
  size_t _index = 0;
  bool _isModel = false;

public:
  explicit PhDetachPrefabCommand(PhSceneNode *node);

  void execute() override;
  void undo() override;
  std::string name() const override {
    return _isModel ? "Unpack Model" : "Detach from Prefab";
  }
};
