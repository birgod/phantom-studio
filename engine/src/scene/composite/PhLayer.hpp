#pragma once

#include "PhApi.hpp"
#include "PhMatrix.hpp"
#include "PhRect.hpp"
#include "PhSceneObject.hpp"
#include "PhVariant.hpp"
#include "PhVector.hpp"
#include <concepts>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

class PhScene;
class PhLayerComponent;

enum class PhLayerFlag : uint32_t {
  EditorOnly = 1u << 0,
  HiddenInHierarchy = 1u << 1,
  NotSerializable = 1u << 2,
  NotSelectable = 1u << 3,
};

class PH_API PhLayer : public PhSceneObject {
private:
  // Ask the components what size this node should be, and take the first
  // answer -- but only while nobody has chosen one. Run when a component is
  // added and again when the node is parented, because a preference that
  // depends on the parent cannot be answered before there is one.
  void applyPreferredSize();

  struct Impl;
  std::unique_ptr<Impl> _impl;
  void adoptChild(std::unique_ptr<PhLayer> child, size_t index);

public:
  using ComponentType = PhLayerComponent;

  PhLayer();
  explicit PhLayer(const std::string &name);
  ~PhLayer() override;

  PhLayer(const PhLayer &) = delete;
  PhLayer &operator=(const PhLayer &) = delete;
  PhLayer(PhLayer &&) = delete;
  PhLayer &operator=(PhLayer &&) = delete;

  // Transform
  const PhVector2f &position() const;
  void setPosition(const PhVector2f &pos);
  float rotation() const; // degrees
  void setRotation(float deg);
  const PhVector2f &scale() const;
  void setScale(const PhVector2f &scale);
  const PhVector2f &size() const; // bounding box in canvas pixels
  void setSize(const PhVector2f &size);
  // Whether anyone has *chosen* this node's size -- an author, a drag, or a
  // restored scene. setSize is choosing; setSizeIfUnauthored is not.
  bool hasAuthoredSize() const;
  // Fill in a size while nobody has chosen one, without that counting as a
  // choice. A filled-in size stays fillable, so a layer sized to its parent can
  // still take the size of the content that arrives afterwards, and a new
  // source can resize it again.
  //
  // ⚠️ This distinction is the whole of it. Doing this through setSize made the
  // first fit look like a decision, which meant a *restored* scene -- whose
  // size very much was a decision -- was overwritten the moment its media
  // loaded.
  void setSizeIfUnauthored(const PhVector2f &size);
  const PhVector2f &pivot() const; // normalized (0-1), default {0.5, 0.5}
  void setPivot(const PhVector2f &pivot);
  float opacity() const; // 0-1
  void setOpacity(float opacity);

  // World frame (parent chain * local TRS), excluding this node's size/pivot.
  // This is the coordinate frame children attach to.
  PhMatrix4f getWorldMatrix() const;
  // Full matrix for drawing this node's quad: world frame * size * -pivot.
  PhMatrix4f getRenderMatrix() const;
  // Local-space rect (size/pivot), in this node's own frame: origin at
  // -pivot*size, extent = size.
  PhRectf localBounds() const;
  // Axis-aligned canvas-space rect enclosing the local bounds after the world
  // frame transform.
  PhRectf worldBounds() const;
  // True when the canvas-space point lies inside this node's bounds
  // (the size/pivot rect placed by the world frame).
  bool containsPoint(const PhVector2f &canvasPos) const;

  // Hierarchy
  // A node is owned by its parent (a scene owns its root). Ownership comes in
  // and goes out as a std::unique_ptr; everything else is borrowed.
  PhLayer *getParent() const;
  // Takes `child` and hands it back borrowed. Past the end appends.
  template <std::derived_from<PhLayer> T>
  T *addChild(std::unique_ptr<T> child) {
    T *added = child.get();
    adoptChild(std::move(child), SIZE_MAX);
    return added;
  }
  template <std::derived_from<PhLayer> T>
  T *insertChild(std::unique_ptr<T> child, size_t index) {
    T *added = child.get();
    adoptChild(std::move(child), index);
    return added;
  }
  PhLayer *createChild(const std::string &name = "Layer");
  // Moves this node, already in a tree, under `parent` at `index` (past the
  // end appends). Ownership stays in the tree, so a move within one scene
  // keeps the node loaded and started.
  void moveTo(PhLayer &parent, size_t index = SIZE_MAX);
  // Detaches `child` and hands its ownership back; null when it is not one of
  // this node's children.
  std::unique_ptr<PhLayer> takeChild(PhLayer *child);
  PhLayer *getChild(size_t index) const;
  size_t getChildCount() const;
  std::vector<PhLayer *> getChildren() const;
  PhLayer *findChild(const std::string &name, bool recursive = false) const;

  // Components
  // Name of the component already here that a new one of `typeName` would
  // conflict with, or empty when it may be added. See PhComponentRules.hpp.
  std::string componentConflict(const std::string &typeName) const;
  std::string componentConflict(const PhLayerComponent &component) const;
  // Ignores `component` when it conflicts with one already on the node.
  void addComponent(std::shared_ptr<PhLayerComponent> component);
  // The same, at `index` among the components (past the end appends).
  void insertComponent(std::shared_ptr<PhLayerComponent> component,
                       size_t index);
  // Puts a component already here at `index` (clamped), without detaching it:
  // its lifecycle is untouched. Order is what the scene is saved, drawn and
  // driven in.
  bool moveComponent(PhLayerComponent *component, size_t index);
  // Where `component` sits among the components, or SIZE_MAX.
  size_t getComponentIndex(const PhLayerComponent *component) const;
  PhLayerComponent *createComponent(const std::string &typeName);
  PhLayerComponent *createComponentWithProperties(
      const std::string &typeName,
      const std::map<std::string, PhVariant> &properties);
  void removeComponent(PhLayerComponent *component);
  std::shared_ptr<PhLayerComponent> getComponentShared(size_t index) const;
  size_t getComponentCount() const;
  PhLayerComponent *findComponent(const std::string &typeName) const;
  std::vector<PhLayerComponent *>
  findComponents(const std::string &typeName) const;
  PhLayerComponent *findComponentInChildren(const std::string &typeName) const;
  PhLayerComponent *findComponentInParent(const std::string &typeName) const;
  template <typename T> T *getComponent() const;
  // The first enabled one: what a sibling draws with. A switched-off source,
  // shape or material is not there.
  template <typename T> T *getEnabledComponent() const;
  template <typename T> std::vector<T *> getComponents() const;
  std::vector<PhLayerComponent *> getAllComponents() const;

  // Lifecycle
  void load() override;
  void unload() override;
  void start() override;
  void stop() override;
  void update(double deltaTime) override;
  bool onEvent(const PhEvent &event) override;

  // State
  void setActive(bool active);
  bool isActive() const;
  // Whether this node takes part where it hangs: its own `active`, and whether
  // its parent's components show it (a switcher shows one child of many). What
  // a walk down the tree asks at each step.
  bool isShown() const;
  // Shown, and so is every ancestor.
  bool isActiveInHierarchy() const;
  // Re-derive isActiveInHierarchy() over this subtree and tell the components
  // of every node whose answer changed. Called by whatever changes an answer:
  // `active`, the hierarchy, a component deciding what it shows.
  void refreshActivity();
  // Every component of this subtree starts over (PhLayerComponent::onRewind).
  void rewind();
  bool isLockedInHierarchy() const override;
  // Transform lock: the transform (the property panel's Transform card) takes
  // no edits from the editor, while the components still do. Inside the
  // node's own lock, which holds the transform too. Not inherited: a child's
  // transform is its own.
  bool isTransformLocked() const;
  void setTransformLocked(bool locked);
  // Either lock holds the transform: what a gizmo asks before moving it.
  bool isTransformLockedInHierarchy() const;
  bool isPropertyLocked(std::string_view name) const override;
  // The properties the transform lock covers.
  static bool isTransformProperty(std::string_view name);

  // Tags / flags
  void setTag(const std::string &tag);
  const std::string &getTag() const;
  void setFlags(uint32_t flags);
  uint32_t getFlags() const;
  void setFlag(PhLayerFlag flag, bool enabled = true);
  bool hasFlag(PhLayerFlag flag) const;

  // Scene reference
  PhScene *getScene() const;
  void setScene(PhScene *scene);
};

template <typename T> T *PhLayer::getComponent() const {
  for (auto *c : getAllComponents()) {
    if (auto *d = dynamic_cast<T *>(c))
      return d;
  }
  return nullptr;
}

// PhLayerComponent is incomplete here.
PH_API bool phComponentEnabled(const PhLayerComponent *component);

template <typename T> T *PhLayer::getEnabledComponent() const {
  for (auto *c : getAllComponents()) {
    if (!phComponentEnabled(c))
      continue;
    if (auto *d = dynamic_cast<T *>(c))
      return d;
  }
  return nullptr;
}

template <typename T> std::vector<T *> PhLayer::getComponents() const {
  std::vector<T *> result;
  for (auto *c : getAllComponents()) {
    if (auto *d = dynamic_cast<T *>(c))
      result.push_back(d);
  }
  return result;
}
