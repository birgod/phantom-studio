#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <string>

class PhModelComponent3d;
class PhSceneNode;

// Makes a part of a model used as one part what the file has it be; all of them
// when `node` is the one the model is on, along with what waits for a part that
// is gone from the file. What was put on a part stays.
class PH_API PhResetModelPartsCommand : public PhCommand {
  PhRef<PhModelComponent3d> _model;
  PhRef<PhSceneNode> _part;
  bool _isAll = false;
  PhArchive _before;
  PhArchiveRefTable _known;

public:
  explicit PhResetModelPartsCommand(PhSceneNode *node);

  void execute() override;
  void undo() override;
  std::string name() const override {
    return _isAll ? "Reset Model's Parts" : "Reset Part";
  }
};
