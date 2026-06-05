#pragma once

#include "PhCommand.hpp"
#include "PhPropertyInfo.hpp"
#include "PhRef.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <cstddef>
#include <string>

template <typename T>
concept PhNodeHasTransform = requires(T &n) { n.transform(); };

// Reparents a node to a new parent at a given index. For nodes with a 3D
// transform the world transform is preserved; the previous local transform is
// captured via reflection and restored on undo (uniform across node types).
template <typename NodeT> class PhMoveNodeCommand : public PhCommand {
  PhRef<NodeT> _nodeRef;
  PhRef<NodeT> _oldParentRef;
  PhRef<NodeT> _newParentRef;
  size_t _oldIndex = 0;
  size_t _newIndex = 0;
  PhVariant _oldPos;
  PhVariant _oldRot;
  PhVariant _oldScale;

  static PhVariant getProp(NodeT *n, std::string_view name) {
    if (auto *t = PhTypeRegistry::getType(&typeid(*n))) {
      void *o = n;
      if (auto *p = t->findProperty(name, o, &o))
        return p->getValue(o);
    }
    return {};
  }
  static void setProp(NodeT *n, std::string_view name, const PhVariant &v) {
    if (!v.isValid())
      return;
    if (auto *t = PhTypeRegistry::getType(&typeid(*n))) {
      void *o = n;
      if (auto *p = t->findProperty(name, o, &o); p && !p->isReadOnly())
        p->setValue(o, v);
    }
  }

public:
  PhMoveNodeCommand(NodeT *node, NodeT *newParent, size_t newIndex)
      : _nodeRef(node), _newParentRef(newParent), _newIndex(newIndex) {
    if (!node)
      return;
    if (auto *oldParent = node->getParent()) {
      _oldParentRef = oldParent;
      for (size_t i = 0; i < oldParent->getChildCount(); ++i) {
        if (oldParent->getChild(i) == node) {
          _oldIndex = i;
          break;
        }
      }
    }
    _oldPos = getProp(node, "position");
    _oldRot = getProp(node, "rotation");
    _oldScale = getProp(node, "scale");
  }

  void execute() override {
    auto *node = _nodeRef.get();
    auto *newParent = _newParentRef.get();
    if (!node || !newParent)
      return;

    if constexpr (PhNodeHasTransform<NodeT>) {
      const auto worldMatrix = node->transform().worldMatrix();
      newParent->insertChild(node, _newIndex);
      const auto localMatrix =
          newParent->transform().worldMatrix().inverse() * worldMatrix;
      node->transform().decompose(localMatrix);
    } else {
      newParent->insertChild(node, _newIndex);
    }
  }

  void undo() override {
    auto *node = _nodeRef.get();
    auto *oldParent = _oldParentRef.get();
    if (!node || !oldParent)
      return;
    oldParent->insertChild(node, _oldIndex);
    setProp(node, "position", _oldPos);
    setProp(node, "rotation", _oldRot);
    setProp(node, "scale", _oldScale);
  }

  std::string getName() const override { return "Move Node"; }
};
