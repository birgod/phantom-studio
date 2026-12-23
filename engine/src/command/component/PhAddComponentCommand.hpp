#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhComponent;
class PhSceneNode;

// Attaches a component to a node of any kind, at `index` among its
// components (past the end appends). A component of another kind is not
// attached.
//
// `withCompanions` is for a new one: what its type says is added with it
// (PhMeta::CompanionComponents) comes along, and goes when this is undone, and
// they start with what a new one does (PhComponent::onMadeNew). One that is
// moved or pasted comes alone, as its companions may be next, and as it is.
class PH_API PhAddComponentCommand : public PhCommand {
  PhRef<PhSceneNode> _nodeRef;
  std::shared_ptr<PhComponent> _component;
  size_t _index = SIZE_MAX;
  bool _withCompanions = false;
  bool _done = false;
  std::vector<std::shared_ptr<PhComponent>> _companions;

public:
  PhAddComponentCommand(PhSceneNode *node,
                        std::shared_ptr<PhComponent> component,
                        size_t index = SIZE_MAX, bool withCompanions = false);

  void execute() override;
  void undo() override;
  std::string name() const override { return "Add Component"; }
};
