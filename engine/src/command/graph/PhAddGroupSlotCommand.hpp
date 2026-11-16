#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "scene/graph/PhGraphInterfaceNode.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGroupNode.hpp"

#include <memory>
#include <string>
#include <utility>

// Adds one interface slot (input or output) to a group. Undo detaches the two
// created ports but keeps them alive, so redo reattaches the very same ports
// (and ids), keeping any later connect commands on the stack valid.
class PhAddGroupSlotCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  std::string _groupId;
  PhGraphPortDirection _direction;
  std::string _name;
  std::string _dataType;
  PhGraphPortKind _kind;

  bool _built = false;
  PhGraphInterfaceSlot _slot;
  std::shared_ptr<PhGraphPort> _extPort;
  std::shared_ptr<PhGraphPort> _proxyPort;

public:
  PhAddGroupSlotCommand(PhGraphScene *scene, std::string groupId,
                        PhGraphPortDirection direction, std::string name,
                        std::string dataType = "any",
                        PhGraphPortKind kind = PhGraphPortKind::Data)
      : _scene(scene), _groupId(std::move(groupId)), _direction(direction),
        _name(std::move(name)), _dataType(std::move(dataType)), _kind(kind) {}

  void execute() override {
    auto *group = resolveGroup();
    if (!group)
      return;
    if (!_built) {
      const std::string id =
          group->addSlot(_direction, _name, _dataType, _kind);
      if (const auto *slot = group->findSlot(id))
        _slot = *slot;
      _built = true;
      return;
    }
    // Redo: reattach the stored ports and slot record.
    group->addPort(_extPort);
    if (auto *anchor = anchorOf(*group))
      anchor->addPort(_proxyPort);
    group->restoreSlot(_slot);
  }

  void undo() override {
    auto *group = resolveGroup();
    if (!group)
      return;
    if (auto *ext = group->findPort(_slot.externalPortId))
      _extPort = group->detachPort(ext);
    if (auto *anchor = anchorOf(*group))
      if (auto *proxy = anchor->findPort(_slot.proxyPortId))
        _proxyPort = anchor->detachPort(proxy);
    group->eraseSlotRecord(_slot.id);
  }

  std::string getName() const override { return "Add Group Slot"; }

private:
  PhGroupNode *resolveGroup() {
    auto *scene = _scene.get();
    return scene
               ? dynamic_cast<PhGroupNode *>(scene->findNodeRecursive(_groupId))
               : nullptr;
  }
  PhGraphInterfaceNode *anchorOf(PhGroupNode &group) const {
    return _direction == PhGraphPortDirection::Input ? group.inputAnchor()
                                                     : group.outputAnchor();
  }
};
