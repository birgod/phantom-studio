#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include "PhVector.hpp"

class PhNode2d;

// Resize that may also update position (to keep the fixed corner in place)
class PH_API PhResizeNode2dCommand : public PhCommand {
  PhRef<PhNode2d> _nodeRef;
  PhVector2f _oldSize;
  PhVector2f _newSize;
  PhVector2f _oldPos;
  PhVector2f _newPos;

public:
  PhResizeNode2dCommand(PhNode2d *node, PhVector2f newSize, PhVector2f newPos);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Resize 2D"; }

  bool canMerge(const PhCommand *other) const override;
  void mergeWith(PhCommand *other) override;
};
