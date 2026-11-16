#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphInterfaceNode.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGroupNode.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

// Removes one interface slot from a group, keeping its two ports and every
// incident connection alive so undo restores them exactly.
class PhRemoveGroupSlotCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  std::string _groupId;
  std::string _slotId;

  bool _captured = false;
  PhGraphInterfaceSlot _slot;
  std::shared_ptr<PhGraphPort> _extPort;
  std::shared_ptr<PhGraphPort> _proxyPort;
  std::vector<std::shared_ptr<PhGraphConnection>> _extConns;
  std::vector<std::shared_ptr<PhGraphConnection>> _proxyConns;

public:
  PhRemoveGroupSlotCommand(PhGraphScene *scene, std::string groupId,
                           std::string slotId)
      : _scene(scene), _groupId(std::move(groupId)),
        _slotId(std::move(slotId)) {}

  void execute() override {
    auto *scene = _scene.get();
    auto *group = resolveGroup();
    if (!scene || !group)
      return;
    if (!_captured) {
      if (const auto *slot = group->findSlot(_slotId))
        _slot = *slot;
      else
        return;
      _captured = true;
    }

    _extConns.clear();
    _proxyConns.clear();
    if (auto *enclosing = enclosingContainer(*scene, *group))
      for (auto *c : enclosing->getConnections())
        if (c->fromPortId() == _slot.externalPortId ||
            c->toPortId() == _slot.externalPortId)
          _extConns.push_back(enclosing->detachConnection(c));
    for (auto *c : group->container().getConnections())
      if (c->fromPortId() == _slot.proxyPortId ||
          c->toPortId() == _slot.proxyPortId)
        _proxyConns.push_back(group->container().detachConnection(c));

    if (auto *ext = group->findPort(_slot.externalPortId))
      _extPort = group->detachPort(ext);
    if (auto *anchor = anchorOf(*group))
      if (auto *proxy = anchor->findPort(_slot.proxyPortId))
        _proxyPort = anchor->detachPort(proxy);
    group->eraseSlotRecord(_slot.id);
  }

  void undo() override {
    auto *scene = _scene.get();
    auto *group = resolveGroup();
    if (!scene || !group)
      return;
    group->addPort(_extPort);
    if (auto *anchor = anchorOf(*group))
      anchor->addPort(_proxyPort);
    group->restoreSlot(_slot);
    if (auto *enclosing = enclosingContainer(*scene, *group))
      for (auto &c : _extConns)
        enclosing->addConnection(c);
    for (auto &c : _proxyConns)
      group->container().addConnection(c);
    scene->rebindConnections();
  }

  std::string getName() const override { return "Remove Group Slot"; }

private:
  PhGroupNode *resolveGroup() {
    auto *scene = _scene.get();
    return scene
               ? dynamic_cast<PhGroupNode *>(scene->findNodeRecursive(_groupId))
               : nullptr;
  }
  PhGraphInterfaceNode *anchorOf(PhGroupNode &group) const {
    return _slot.direction == PhGraphPortDirection::Input
               ? group.inputAnchor()
               : group.outputAnchor();
  }
  static PhGraphContainer *enclosingContainer(PhGraphScene &scene,
                                              PhGroupNode &group) {
    return group.getParent() ? &group.getParent()->container()
                             : &scene.rootContainer();
  }
};
