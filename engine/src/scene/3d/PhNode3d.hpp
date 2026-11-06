#pragma once

#include "PhApi.hpp"
#include "PhSceneObject.hpp"
#include "PhTransform.hpp"
#include "PhVariant.hpp"
#include <concepts>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <typeindex>
#include <vector>

class PhScene;
class PhComponent3d;

enum class PhNodeFlag : uint32_t {
  EditorOnly = 1u << 0,
  HiddenInHierarchy = 1u << 1,
  NotSerializable = 1u << 2,
  NotSelectable = 1u << 3,
};

class PH_API PhNode3d : public PhSceneObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  void adoptChild(std::unique_ptr<PhNode3d> child, size_t index);
  const std::vector<PhComponent3d *> *
  componentsOfExactType(std::type_index type) const;

public:
  using ComponentType = PhComponent3d;

  PhNode3d();
  explicit PhNode3d(const std::string &name);
  ~PhNode3d() override;

  PhNode3d(const PhNode3d &) = delete;
  PhNode3d &operator=(const PhNode3d &) = delete;
  PhNode3d(PhNode3d &&) = delete;
  PhNode3d &operator=(PhNode3d &&) = delete;

  PhTransformf &transform();
  const PhTransformf &transform() const;

  // What a save writes in place of where the node is now, while something
  // running poses it: a robot's joint, whose zero is what the scene holds and
  // whose angle right now is only what its servo says. Not saved itself; null
  // when the node is saved as it stands.
  const PhTransformf *savedPose() const;
  void setSavedPose(const PhTransformf &pose);
  void clearSavedPose();
  // A hold on the pose as it stands, for what lays poses over the node
  // (PhPoseOverride3d): the first hold takes it as the saved pose, which
  // stays while any hold is kept, whatever is laid over it; the last let go
  // clears it again.
  void holdSavedPose();
  void dropSavedPose();

  // The Euler angles (degrees, PhQuaternionf::toEulerYXZ order) the rotation
  // was last typed as. Display only, saved with the scene: a rotation has more
  // than one Euler triple, and this says which one to show -- Y 180 stays Y
  // 180, not X 180 Z 180, and 270 stays 270. Nothing keeps it in step with
  // the rotation; a reader shows it while it still makes the rotation, and
  // the triple nearest it once it does not.
  const PhVector3f &eulerHint() const;
  void setEulerHint(const PhVector3f &degrees);

  // A node is owned by its parent (a scene owns its root). Ownership comes in
  // and goes out as a std::unique_ptr; everything else is borrowed.
  PhNode3d *getParent() const;
  // Takes `child` and hands it back borrowed. Past the end appends.
  template <std::derived_from<PhNode3d> T> T *addChild(std::unique_ptr<T> child) {
    T *added = child.get();
    adoptChild(std::move(child), SIZE_MAX);
    return added;
  }
  template <std::derived_from<PhNode3d> T>
  T *insertChild(std::unique_ptr<T> child, size_t index) {
    T *added = child.get();
    adoptChild(std::move(child), index);
    return added;
  }
  PhNode3d *createChild(const std::string &name = "Node");
  // Moves this node, already in a tree, under `parent` at `index` (past the
  // end appends). Ownership stays in the tree, so a move within one scene
  // keeps the node loaded and started.
  void moveTo(PhNode3d &parent, size_t index = SIZE_MAX);
  // Detaches `child` and hands its ownership back; null when it is not one of
  // this node's children.
  std::unique_ptr<PhNode3d> takeChild(PhNode3d *child);
  PhNode3d *getChild(size_t index) const;
  size_t getChildCount() const;
  std::vector<PhNode3d *> getChildren() const;
  // The node `path` names below this one: child names joined by '/'
  // ("Armature/Hips/Spine"); empty is this node. Where siblings share a name,
  // the first. How a skin finds its joints and an animation its targets, so
  // that both serve every copy of a model. Null when there is no such node.
  PhNode3d *findByPath(const std::string &path) const;

  // Name of the component already here that a new one of `typeName` would
  // conflict with, or empty when it may be added. See PhComponentRules.hpp.
  std::string componentConflict(const std::string &typeName) const;
  std::string componentConflict(const PhComponent3d &component) const;
  // Ignores `component` when it conflicts with one already on the node.
  void addComponent(std::shared_ptr<PhComponent3d> component);
  // The same, at `index` among the components (past the end appends).
  void insertComponent(std::shared_ptr<PhComponent3d> component, size_t index);
  // Puts a component already here at `index` (clamped), without detaching it:
  // its lifecycle is untouched. Order is what the scene is saved and driven in.
  bool moveComponent(PhComponent3d *component, size_t index);
  // Where `component` sits among the components, or SIZE_MAX.
  size_t getComponentIndex(const PhComponent3d *component) const;
  PhComponent3d *createComponent(const std::string &typeName);
  PhComponent3d *createComponentWithProperties(
      const std::string &typeName,
      const std::map<std::string, PhVariant> &properties);
  void removeComponent(PhComponent3d *component);
  std::shared_ptr<PhComponent3d> detachComponent(PhComponent3d *component);
  std::shared_ptr<PhComponent3d> getComponentShared(size_t index) const;
  size_t getComponentCount() const;
  PhComponent3d *findComponent(const std::string &typeName) const;
  std::vector<PhComponent3d *>
  findComponents(const std::string &typeName) const;
  PhComponent3d *findComponentInChildren(const std::string &typeName) const;
  PhComponent3d *findComponentInParent(const std::string &typeName) const;
  template <typename T> T *getComponent() const;
  template <typename T> std::vector<T *> getComponents() const;
  std::vector<PhComponent3d *> getAllComponents() const;

  void load() override;
  void unload() override;
  void start() override;
  void stop() override;
  void update(double deltaTime) override;
  bool onEvent(const PhEvent &event) override;

  void setActive(bool active);
  bool isActive() const;
  bool isActiveInHierarchy() const;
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

  void setTag(const std::string &tag);
  const std::string &getTag() const;
  void setLayer(uint32_t layer);
  uint32_t getLayer() const;
  void setFlags(uint32_t flags);
  uint32_t getFlags() const;
  void setFlag(PhNodeFlag flag, bool enabled = true);
  bool hasFlag(PhNodeFlag flag) const;

  PhScene *getScene() const;
  void setScene(PhScene *scene);

  PhNode3d *findChild(const std::string &name, bool recursive = false) const;
  template <typename T> T *getComponentInChildren() const;
  template <typename T> T *getComponentInParent() const;

  PhMatrix4f getWorldMatrix() const;

  // A world-space direction expressed in the space this node's own transform is
  // stated in (its parent's). Anything computed in world space -- a gizmo drag
  // along a global axis, a physics write-back -- has to come back through this
  // before it is written to the local transform, or a rotated ancestor sends it
  // off along the wrong axis.
  PhVector3f worldDirectionToParent(const PhVector3f &worldDirection) const;

  void destroyLater();
  bool isDestroyPending() const;
};

template <typename T> T *PhNode3d::getComponent() const {
  if (const auto *components = componentsOfExactType(typeid(T));
      components && !components->empty())
    return dynamic_cast<T *>(components->front());
  for (auto *component : getAllComponents()) {
    if (auto *derived = dynamic_cast<T *>(component)) {
      return derived;
    }
  }
  return nullptr;
}

template <typename T> std::vector<T *> PhNode3d::getComponents() const {
  std::vector<T *> result;
  if (const auto *components = componentsOfExactType(typeid(T)); components) {
    result.reserve(components->size());
    for (auto *component : *components)
      result.push_back(dynamic_cast<T *>(component));
    return result;
  }
  for (auto *component : getAllComponents()) {
    if (auto *derived = dynamic_cast<T *>(component)) {
      result.push_back(derived);
    }
  }
  return result;
}

template <typename T> T *PhNode3d::getComponentInChildren() const {
  if (auto *component = getComponent<T>()) {
    return component;
  }
  for (size_t i = 0; i < getChildCount(); ++i) {
    if (auto *child = getChild(i)) {
      if (auto *component = child->getComponentInChildren<T>()) {
        return component;
      }
    }
  }
  return nullptr;
}

template <typename T> T *PhNode3d::getComponentInParent() const {
  PhNode3d *current = getParent();
  while (current) {
    if (auto *component = current->getComponent<T>()) {
      return component;
    }
    current = current->getParent();
  }
  return nullptr;
}
