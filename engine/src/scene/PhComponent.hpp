#pragma once

#include "core/PhNode.hpp"
#include "event/PhEvent.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

class PhSceneNode;

// Flags shared by 2D/3D components (mirrors PhNodeFlag for nodes).
// EditorOnly components (e.g. gizmos) are skipped by serialization and hidden
// from the inspector.
enum class PhComponentFlag : uint32_t {
  EditorOnly = 1u << 0,
  // Made from a model used as one part (PhModelComponent3d): drawn and played
  // as any, and not the scene's to save; what is another on it than in the file
  // is saved with the model.
  OfModel = 1u << 1,
  // Not shown to a person among those of its node: what a model has on the
  // node it is on, while its parts are not shown.
  Hidden = 1u << 2,
};

/**
 * @brief What every kind of node's components share
 *
 * The node a component is on, its flags, a lock that the node's covers, and
 * whether it takes part in the scene. Each kind of node has its own component
 * base on top of this (PhComponent3d, PhLayerComponent, PhComponent2d) with
 * what that kind draws and is asked.
 */
class PH_API PhComponent : public PhNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhComponent();
  ~PhComponent() override;

  PhComponent(const PhComponent &) = delete;
  PhComponent &operator=(const PhComponent &) = delete;
  PhComponent(PhComponent &&) = delete;
  PhComponent &operator=(PhComponent &&) = delete;

  PhSceneNode *ownerNode() const;
  // Set by the node that takes or lets go of this component.
  void setOwnerNode(PhSceneNode *node);

  bool isLockedInHierarchy() const override;

  void setFlag(PhComponentFlag flag, bool enabled = true);
  bool hasFlag(PhComponentFlag flag) const;

  // What the view this is shown in hands it. True when it took it, and nobody
  // after it is asked.
  virtual bool onEvent(const PhEvent & /*event*/) { return false; }

  // Somebody just made it, on its node and with what comes with it: New in the
  // editor, Add Component. What a new one starts with that one made for a
  // file, a copy or code to fill in must not have is given here, and undoing
  // takes it back along with the component. Told once; done again after an
  // undo, it is the same one.
  virtual void onMadeNew() {}

  // --- Children -------------------------------------------------------------

  // Whether this component decides which of its node's children take part (a
  // switcher showing one of many). Only these are asked showsChild, and only
  // their changes make the node look at its children again.
  virtual bool choosesChildren() const { return false; }
  // Whether `child` of this component's node takes part in the scene. A child
  // not shown is inactive in hierarchy -- not drawn, not updated, its content
  // paused -- exactly as if its own `active` were off. Whoever changes the
  // answer calls PhSceneNode::refreshActivity() on the node.
  virtual bool showsChild(const PhSceneNode & /*child*/) const { return true; }

  // --- Activity -------------------------------------------------------------

  // The component started or stopped taking part in the scene: its node's
  // `active`, an ancestor's, a switcher choosing another child, or its own
  // `enabled`. Content with a clock of its own (a movie) pauses here rather
  // than playing on unseen. A component is told only of changes; until then
  // it may assume it is active.
  virtual void onActiveInHierarchyChanged(bool /*active*/) {}

  // Whether this component takes part: enabled, and its node is active in
  // hierarchy as last told (`nodeActive`). Tells onActiveInHierarchyChanged
  // when the answer changes. Driven by the node and by `enabled`.
  void noteActivity(bool nodeActive);

protected:
  // The node it is on changed (a node took it or let it go).
  virtual void onOwnerChanged() {}
  void onEnabledChanged(bool enabled) override;
  void onStateChanged() override;
  void onScriptGiven() override;
  // Its node tells of it as well, as "component." and what it is.
  void onPropertyChanged(std::string_view property,
                         std::string_view above) override;
};

// Whether a person sees the component among those of its node.
inline bool phIsListed(const PhComponent &component) {
  return !component.hasFlag(PhComponentFlag::EditorOnly) &&
         !component.hasFlag(PhComponentFlag::Hidden);
}
// Whether it is the scene's own, saved with the node it is on.
inline bool phIsSaved(const PhComponent &component) {
  return !component.hasFlag(PhComponentFlag::EditorOnly) &&
         !component.hasFlag(PhComponentFlag::OfModel);
}
