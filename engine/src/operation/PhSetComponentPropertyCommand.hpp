#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include "PhVariant.hpp"
#include <cstddef>
#include <string>

class PhNode3d;
class PhComponent3d;

class PH_API PhSetComponentPropertyCommand : public PhCommand {
  PhRef<PhNode3d> _nodeRef;
  size_t _componentIndex = 0;
  std::string _propertyName;
  PhVariant _oldValue;
  PhVariant _newValue;

public:
  PhSetComponentPropertyCommand(PhNode3d *node, size_t componentIndex,
                                std::string propertyName, PhVariant newValue);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Set Property"; }

  bool canMerge(const PhCommand *other) const override;
  void mergeWith(PhCommand *other) override;
};
