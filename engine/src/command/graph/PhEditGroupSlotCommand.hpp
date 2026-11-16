#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGroupNode.hpp"

#include <string>
#include <utility>
#include <vector>

// Edits a group interface slot as one undoable step: renames it, changes its
// data type and/or flips its kind (Data <-> Exec). A kind flip makes the slot's
// existing connections cross-kind, so they are dropped (and kept alive for
// undo). The caller passes the full desired {name, dataType, kind}.
class PhEditGroupSlotCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  std::string _groupId;
  std::string _slotId;
  std::string _newName;
  std::string _newType;
  PhGraphPortKind _newKind;

  bool _captured = false;
  std::string _oldName;
  std::string _oldType;
  PhGraphPortKind _oldKind = PhGraphPortKind::Data;
  std::vector<std::shared_ptr<PhGraphConnection>> _extConns;
  std::vector<std::shared_ptr<PhGraphConnection>> _proxyConns;

public:
  PhEditGroupSlotCommand(PhGraphScene *scene, std::string groupId,
                         std::string slotId, std::string name,
                         std::string dataType, PhGraphPortKind kind)
      : _scene(scene), _groupId(std::move(groupId)), _slotId(std::move(slotId)),
        _newName(std::move(name)), _newType(std::move(dataType)),
        _newKind(kind) {}

  void execute() override {
    auto *scene = _scene.get();
    auto *group = resolveGroup();
    if (!scene || !group)
      return;
    const auto *slot = group->findSlot(_slotId);
    if (!slot)
      return;
    if (!_captured) {
      _oldName = slot->name;
      _oldType = slot->dataType;
      _oldKind = slot->kind;
      _captured = true;
    }
    apply(*scene, *group, _newName, _newType, _newKind);
    if (_newKind != _oldKind)
      dropIncident(*scene, *group);
    scene->rebindConnections();
  }

  void undo() override {
    auto *scene = _scene.get();
    auto *group = resolveGroup();
    if (!scene || !group)
      return;
    apply(*scene, *group, _oldName, _oldType, _oldKind);
    if (_newKind != _oldKind)
      restoreIncident(*scene, *group);
    scene->rebindConnections();
  }

  std::string getName() const override { return "Edit Group Slot"; }

private:
  PhGroupNode *resolveGroup() {
    auto *scene = _scene.get();
    return scene
               ? dynamic_cast<PhGroupNode *>(scene->findNodeRecursive(_groupId))
               : nullptr;
  }

  static PhGraphContainer *enclosingContainer(PhGraphScene &scene,
                                              PhGroupNode &group) {
    return group.getParent() ? &group.getParent()->container()
                             : &scene.rootContainer();
  }

  void apply(PhGraphScene &, PhGroupNode &group, const std::string &name,
             const std::string &type, PhGraphPortKind kind) {
    group.renameSlot(_slotId, name);
    group.retypeSlot(_slotId, type);
    group.setSlotKind(_slotId, kind);
  }

  void dropIncident(PhGraphScene &scene, PhGroupNode &group) {
    _extConns.clear();
    _proxyConns.clear();
    const auto *slot = group.findSlot(_slotId);
    if (!slot)
      return;
    if (auto *enclosing = enclosingContainer(scene, group))
      for (auto *c : enclosing->getConnections())
        if (c->fromPortId() == slot->externalPortId ||
            c->toPortId() == slot->externalPortId)
          _extConns.push_back(enclosing->detachConnection(c));
    for (auto *c : group.container().getConnections())
      if (c->fromPortId() == slot->proxyPortId ||
          c->toPortId() == slot->proxyPortId)
        _proxyConns.push_back(group.container().detachConnection(c));
  }

  void restoreIncident(PhGraphScene &scene, PhGroupNode &group) {
    if (auto *enclosing = enclosingContainer(scene, group))
      for (auto &c : _extConns)
        enclosing->addConnection(c);
    for (auto &c : _proxyConns)
      group.container().addConnection(c);
    _extConns.clear();
    _proxyConns.clear();
  }
};
