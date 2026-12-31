#pragma once

#include "core/PhNode.hpp"
#include "event/PhEvent.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/PhComponent.hpp"

#include <concepts>
#include <cstdint>
#include <map>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <vector>

class PhArchive;
class PhScene;
struct PhAbsentComponent;
struct PhArchiveRefResolver;

enum class PhNodeFlag : uint32_t {
  EditorOnly = 1u << 0,
  HiddenInHierarchy = 1u << 1,
  NotSerializable = 1u << 2,
  NotSelectable = 1u << 3,
  // Made from a prefab that is used in this scene (PhPrefabUse), or from a
  // model that is (PhPartHolder): drawn and played as any, and neither the
  // scene's to save nor a person's to pick -- the node the prefab is on is.
  OfPrefab = 1u << 4,
  // One of the nodes a model used as one part is made of (PhModelComponent3d),
  // whether a person is shown those or not: what is another on it than in the
  // file is saved with the model, and its name and its place are the file's.
  OfModel = 1u << 5,
};

/**
 * @brief What every kind of node shares: a tree, components, a lifecycle
 *
 * A node is owned by its parent (a scene owns its root). Ownership comes in
 * and goes out as a std::unique_ptr; everything else is borrowed. Components
 * are shared: the reflection that makes them by name hands out shared_ptr.
 *
 * Written once for every kind (PhNode3d, PhLayer, PhNode2d). A kind adds its
 * transform and what it alone does, and gets the typed half of this --
 * parent() returning its own type, components of its own base -- from
 * PhSceneNodeOf. What differs between kinds is asked through the protected
 * hooks.
 */
class PH_API PhSceneNode : public PhNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  static void releaseLifecycleFor(PhSceneNode &child,
                                  const PhSceneNode *parent);
  void refreshChildren();

protected:
  PhSceneNode();

public:
  // --- What a kind answers ------------------------------------------------

  // Whether `component` is one of this kind's (a 3D component on a 3D node),
  // and `child` a node of this kind.
  virtual bool acceptsComponent(const PhComponent &component) const = 0;
  virtual bool acceptsChild(const PhSceneNode &child) const = 0;
  // A new, empty node of this kind (what a "Create Node" makes under it).
  virtual std::unique_ptr<PhSceneNode>
  makeNode(const std::string &name) const = 0;
  // Moves this node under `parent`, keeping where it is in the world when the
  // kind can say so (a 3D node rebases its transform). Plain moveNodeTo by
  // default.
  virtual void moveKeepingPlace(PhSceneNode &parent, size_t index) {
    moveNodeTo(parent, index);
  }
  // Whether the transform lock covers `name` (what the Transform card edits,
  // and what is saved for it).
  bool coversTransform(std::string_view name) const {
    return coversTransformProperty(name);
  }

protected:
  // A new component of this kind made by name, or null.
  virtual std::shared_ptr<PhComponent>
  makeComponent(const std::string &typeName) const = 0;
  // Whether `name` (the part before any '.') is one the transform lock covers.
  virtual bool coversTransformProperty(std::string_view name) const = 0;
  // The node was put under another parent, or taken out (parent null).
  virtual void onParentChanged() {}
  // A component was added (it is already in the list and loaded as needed).
  virtual void onComponentAdded(PhComponent & /*component*/) {}

public:
  // What a save writes in place of the node's own reflected values, written
  // over `node` after them (a 3D node posed by something running writes the
  // pose it is saved at). Nothing for most kinds.
  virtual void writeSavedState(PhArchive & /*node*/,
                               const PhArchiveRefResolver & /*refs*/) const {}

protected:
  // Its components, then its children.
  size_t drivenCount() const override;
  PhNode *drivenAt(size_t index) const override;
  bool isTakingPart() const override { return isActiveInHierarchy(); }
  bool isTakingPartHere() const override;
  void onStateChanged() override;
  void onScriptGiven() override;
  friend class PhComponent;
  void onComponentChanged(std::string_view property, std::string_view above);

  void adoptChildNode(std::unique_ptr<PhSceneNode> child, size_t index);
  // What a model made on a node comes before what a person puts there: a path
  // in the model finds the first of a name.
  size_t indexFor(const PhSceneNode &child, size_t index) const;

public:
  ~PhSceneNode() override;

  PhSceneNode(const PhSceneNode &) = delete;
  PhSceneNode &operator=(const PhSceneNode &) = delete;
  PhSceneNode(PhSceneNode &&) = delete;
  PhSceneNode &operator=(PhSceneNode &&) = delete;

  // --- Tree ---------------------------------------------------------------

  PhSceneNode *parentNode() const;
  // Takes `child` (a node of this kind) at `index` and hands it back borrowed;
  // null, and `child` destroyed, when it is of another kind. The typed
  // addChild / insertChild say the same where the kind is known.
  PhSceneNode *insertChildNode(std::unique_ptr<PhSceneNode> child,
                               size_t index = SIZE_MAX);
  PhSceneNode *childNode(size_t index) const;
  size_t childCount() const;
  std::vector<PhSceneNode *> childNodes() const;
  // Moves this node, already in a tree, under `parent` at `index` (past the
  // end appends). Ownership stays in the tree, so a move within one scene
  // keeps the node loaded and started.
  void moveNodeTo(PhSceneNode &parent, size_t index = SIZE_MAX);
  // Detaches `child` and hands its ownership back; null when it is not one of
  // this node's children.
  std::unique_ptr<PhSceneNode> takeChildNode(PhSceneNode *child);
  PhSceneNode *findChildNode(const std::string &name,
                             bool recursive = false) const;
  // The node `path` names below this one: child names joined by '/'
  // ("Armature/Hips/Spine"); empty is this node. Where siblings share a name,
  // the first. Null when there is no such node.
  PhSceneNode *findNodeByPath(const std::string &path) const;
  // Every reference into this tree -- the nodes and their components -- reads
  // null from here on. A scene calls it before it destroys what was taken
  // out, so a destructor that reaches another part of the tree gets nothing
  // instead of an object whose derived part is already gone.
  void invalidateTreeRefs();

  // --- Components ---------------------------------------------------------

  // Name of the component already here that a new one of `typeName` would
  // conflict with, or empty when it may be added. See PhComponentRules.hpp.
  std::string componentConflict(const std::string &typeName) const;
  std::string componentConflict(const PhComponent &component) const;
  // At `index` among the components (past the end appends), and off the node it
  // was on. Ignored when it is not this kind's or conflicts with one already
  // here.
  void insertNodeComponent(std::shared_ptr<PhComponent> component,
                           size_t index);
  // Puts a component already here at `index` (clamped), without detaching it:
  // its lifecycle is untouched. Order is what the scene is saved and driven in.
  bool moveComponent(PhComponent *component, size_t index);
  // Where `component` sits among the components, or SIZE_MAX.
  size_t getComponentIndex(const PhComponent *component) const;
  // Made by name, with the companions its type declares
  // (PhMeta::CompanionComponents).
  PhComponent *createNodeComponent(const std::string &typeName);
  // Makes the companions of one that is here, those the node has none of, and
  // theirs. Returns the ones made, in the order they were added.
  std::vector<std::shared_ptr<PhComponent>>
  createCompanions(const PhComponent &component);
  PhComponent *createNodeComponentWithProperties(
      const std::string &typeName,
      const std::map<std::string, PhVariant> &properties);
  void removeComponent(PhComponent *component);
  std::shared_ptr<PhComponent> detachNodeComponent(PhComponent *component);
  std::shared_ptr<PhComponent> nodeComponentShared(size_t index) const;
  // Null past the end.
  PhComponent *nodeComponentAt(size_t index) const;
  size_t componentCount() const;
  std::vector<PhComponent *> nodeComponents() const;
  PhComponent *findNodeComponent(const std::string &typeName) const;
  std::vector<PhComponent *>
  findNodeComponents(const std::string &typeName) const;
  PhComponent *findNodeComponentInChildren(const std::string &typeName) const;
  PhComponent *findNodeComponentInParent(const std::string &typeName) const;
  // The saved components no loaded plugin can make, in the order they sat
  // (PhAbsentComponent.hpp). Not components: nothing runs them, and nothing
  // but a save and a restore of the node reads them.
  const std::vector<PhAbsentComponent> &absentComponents() const;
  void setAbsentComponents(std::vector<PhAbsentComponent> absent);

  // What the view this is shown in hands it, offered to its components and then
  // its children. True when one of them took it.
  bool onEvent(const PhEvent &event);

  // --- Activity -----------------------------------------------------------

  void setActive(bool active);
  bool isActive() const;
  // Its own `active`, and every component of the parent that chooses children
  // shows it.
  bool isShown() const;
  // Shown, and so is every ancestor.
  bool isActiveInHierarchy() const;
  // Tells the components of this node and every node under it when whether
  // they take part changed. Called by whatever changes the answer.
  void refreshActivity();

  // --- Locks, tag, flags --------------------------------------------------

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

  void setTag(const std::string &tag);
  const std::string &tag() const;
  void setFlags(uint32_t flags);
  uint32_t flags() const;
  void setFlag(PhNodeFlag flag, bool enabled = true);
  bool hasFlag(PhNodeFlag flag) const;

  PhScene *scene() const;
  void setScene(PhScene *scene);
};

/**
 * @brief The typed half of a kind of node
 *
 * `Self` is the kind (PhNode3d), `Component` its component base
 * (PhComponent3d). Everything here is PhSceneNode's, said in those types, so
 * a kind writes none of it. What it still writes is the two hooks that need
 * its component base complete (acceptsComponent, makeComponent), in its own
 * source file, so its header can keep the component base declared only.
 */
template <class Self, class Component>
class PhSceneNodeOf : public PhSceneNode {
public:
  using ComponentType = Component;

  Self *parent() const { return static_cast<Self *>(parentNode()); }
  Self *getChild(size_t index) const {
    return static_cast<Self *>(childNode(index));
  }
  std::vector<Self *> children() const {
    std::vector<Self *> children;
    children.reserve(childCount());
    for (size_t i = 0; i < childCount(); ++i)
      children.push_back(getChild(i));
    return children;
  }
  // Takes `child` and hands it back borrowed. Past the end appends.
  template <std::derived_from<Self> T> T *addChild(std::unique_ptr<T> child) {
    return insertChild(std::move(child), SIZE_MAX);
  }
  template <std::derived_from<Self> T>
  T *insertChild(std::unique_ptr<T> child, size_t index) {
    T *added = child.get();
    adoptChildNode(std::move(child), index);
    return added;
  }
  void moveTo(Self &parent, size_t index = SIZE_MAX) {
    moveNodeTo(parent, index);
  }
  std::unique_ptr<Self> takeChild(Self *child) {
    return std::unique_ptr<Self>(
        static_cast<Self *>(takeChildNode(child).release()));
  }
  Self *findChild(const std::string &name, bool recursive = false) const {
    return static_cast<Self *>(findChildNode(name, recursive));
  }
  Self *findByPath(const std::string &path) const {
    return static_cast<Self *>(findNodeByPath(path));
  }

  // Everything that converts to or from Component is a member template whose
  // C is always Component (std::type_identity_t keeps it from being deduced).
  // A kind is PH_API, and MSVC instantiates every plain member of an exported
  // class's base at the end of each translation unit that sees the kind, also
  // one that never includes the component base -- where the cast cannot
  // compile (C2440). A member template is instantiated only where it is used.
  // Reflection takes these as &Kind::createComponent<>.

  // Ignores `component` when it conflicts with one already on the node.
  template <class C = Component>
  void addComponent(std::shared_ptr<std::type_identity_t<C>> component) {
    insertNodeComponent(std::move(component), SIZE_MAX);
  }
  template <class C = Component>
  void insertComponent(std::shared_ptr<std::type_identity_t<C>> component,
                       size_t index) {
    insertNodeComponent(std::move(component), index);
  }
  template <class C = Component>
  C *createComponent(const std::string &typeName) {
    return static_cast<C *>(createNodeComponent(typeName));
  }
  template <class C = Component>
  C *createComponentWithProperties(
      const std::string &typeName,
      const std::map<std::string, PhVariant> &properties) {
    return static_cast<C *>(
        createNodeComponentWithProperties(typeName, properties));
  }
  template <class C = Component>
  std::shared_ptr<C> detachComponent(std::type_identity_t<C> *component) {
    return std::static_pointer_cast<C>(detachNodeComponent(component));
  }
  template <class C = Component>
  std::shared_ptr<C> getComponentShared(size_t index) const {
    return std::static_pointer_cast<C>(nodeComponentShared(index));
  }
  template <class C = Component> C *getComponentAt(size_t index) const {
    return static_cast<C *>(nodeComponentAt(index));
  }
  template <class C = Component> std::vector<C *> allComponents() const {
    std::vector<C *> components;
    const size_t count = componentCount();
    components.reserve(count);
    for (size_t i = 0; i < count; ++i)
      components.push_back(getComponentAt<C>(i));
    return components;
  }
  // The same in their order, and no list made: for what every frame asks, and
  // only as long as none is added or taken away meanwhile.
  template <class C = Component> auto eachComponent() const {
    return std::views::iota(size_t{0}, componentCount()) |
           std::views::transform(
               [this](size_t i) { return getComponentAt<C>(i); });
  }
  template <class C = Component>
  C *findComponent(const std::string &typeName) const {
    return static_cast<C *>(findNodeComponent(typeName));
  }
  template <class C = Component>
  std::vector<C *> findComponents(const std::string &typeName) const {
    std::vector<C *> found;
    for (auto *component : findNodeComponents(typeName))
      found.push_back(static_cast<C *>(component));
    return found;
  }
  template <class C = Component>
  C *findComponentInChildren(const std::string &typeName) const {
    return static_cast<C *>(findNodeComponentInChildren(typeName));
  }
  template <class C = Component>
  C *findComponentInParent(const std::string &typeName) const {
    return static_cast<C *>(findNodeComponentInParent(typeName));
  }

  // One that is just a T before one that is more.
  template <typename T> T *getComponent() const {
    const size_t count = componentCount();
    for (size_t i = 0; i < count; ++i)
      if (auto *component = nodeComponentAt(i); isJust<T>(*component))
        return dynamic_cast<T *>(component);
    for (size_t i = 0; i < count; ++i)
      if (auto *derived = dynamic_cast<T *>(nodeComponentAt(i)))
        return derived;
    return nullptr;
  }
  // The first enabled component that is a T: what a lookup among siblings
  // that a switched-off component must not answer asks.
  template <typename T> T *getEnabledComponent() const {
    const size_t count = componentCount();
    for (size_t i = 0; i < count; ++i)
      if (auto *component = nodeComponentAt(i); component->isEnabled())
        if (auto *derived = dynamic_cast<T *>(component))
          return derived;
    return nullptr;
  }
  template <typename T> std::vector<T *> getComponents() const {
    // Those that are just a T, where there is one.
    std::vector<T *> result;
    const size_t count = componentCount();
    for (size_t i = 0; i < count; ++i)
      if (auto *component = nodeComponentAt(i); isJust<T>(*component))
        result.push_back(dynamic_cast<T *>(component));
    if (!result.empty())
      return result;
    for (size_t i = 0; i < count; ++i)
      if (auto *derived = dynamic_cast<T *>(nodeComponentAt(i)))
        result.push_back(derived);
    return result;
  }
  template <typename T> T *getComponentInChildren() const {
    if (auto *component = getComponent<T>())
      return component;
    for (size_t i = 0; i < childCount(); ++i)
      if (auto *component = getChild(i)->template getComponentInChildren<T>())
        return component;
    return nullptr;
  }
  template <typename T> T *getComponentInParent() const {
    for (Self *current = parent(); current; current = current->parent())
      if (auto *component = current->template getComponent<T>())
        return component;
    return nullptr;
  }

private:
  template <typename T> static bool isJust(const PhComponent &component) {
    return typeid(component) == typeid(T);
  }
};

// A component made by reflected type name, or null: what a kind's
// makeComponent hands out after checking it is one of its own.
PH_API std::shared_ptr<PhComponent>
phMakeNodeComponent(const std::string &typeName);

// Whether a person sees the node in a list of what is in the scene.
inline bool phIsListed(const PhSceneNode &node) {
  return !node.hasFlag(PhNodeFlag::HiddenInHierarchy) &&
         !node.hasFlag(PhNodeFlag::OfPrefab);
}
// What a pick that lands on `node` is of: the node itself, or the one that the
// prefab it is made from is on.
template <typename Node> Node *phPickedAs(Node *node) {
  while (node && node->hasFlag(PhNodeFlag::OfPrefab) && node->parentNode())
    node = static_cast<Node *>(node->parentNode());
  return node;
}
