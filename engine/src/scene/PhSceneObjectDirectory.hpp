#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

class PhObject;
class PhScene;
enum class PhGraphPortDirection;
enum class PhGraphPortKind;

struct PH_API PhSceneResourceReference {
  std::string propertyName;
  std::string refTypeName;
  std::string resourceId;
  std::string resourceName;
  int elementIndex = -1;
};

// A graph node's port, as a caller wiring the graph needs it: the id a
// connection takes and the name it is known by.
struct PH_API PhSceneObjectPort {
  std::string id;
  std::string name;
  PhGraphPortDirection direction{};
  PhGraphPortKind kind{};
  std::string dataType;
  std::string drivesProperty; // the property this input drives, if any
};

// A component of a plugin that is not loaded, kept on its node as the file had
// it (PhAbsentComponent): nothing runs it, and it cannot be edited until the
// plugin is on again.
struct PH_API PhSceneAbsentComponent {
  std::string typeName;
  std::string id;
  // Where it sat among the node's components, counting these too.
  int index = -1;
};

// An expression on the object (PhObjectExpressions).
struct PH_API PhSceneObjectExpression {
  std::string key; // "position.x"
  std::string text;
  PhVariant result; // nothing when it has no answer
  std::string error;
  bool driving = false; // the property has its value now
};

struct PH_API PhSceneObjectDirectoryEntry {
  std::string id;
  std::string parentId;
  std::string name;
  std::string objectKind;
  std::string typeName;
  std::string tag;
  std::vector<std::string> editableProperties;
  // Of a node's transform, what something else decides now ("size.x": a layout
  // the layer is in), so that no edit takes.
  std::vector<std::string> decidedProperties;
  std::unordered_map<std::string, PhVariant> propertyValues;
  // Dropdown choices for properties that declare a PhMeta::OptionsMethod,
  // resolved here because only the runtime thread may call into the live
  // object. Values are newline-separated, as the method returns them.
  std::unordered_map<std::string, std::string> propertyOptions;
  // Why this object is broken, in the author's words rather than the engine's:
  // a script that does not compile, a class whose file was deleted. Empty when
  // there is nothing wrong.
  //
  // Carried on the object and not among the properties because the object that
  // needs it most is the one whose properties are missing -- a scripted
  // component with no class has nothing else to show.
  std::string error;
  // The script this object runs, if it runs one: the class it reports and the
  // asset it is in. The panel opens and removes it from here.
  std::string scriptClass;
  std::string scriptAsset;
  bool scriptMissing = false;
  // Set when this object's type needs a physics feature its world's backend
  // does not have (e.g. a tendon under a backend with no constraint solver).
  // Names the feature, so the panel can say why the object is inert.
  std::string unsupportedFeature;
  // Unsupported capability per property. Unlike unsupportedFeature this only
  // disables the affected row, leaving the rest of the component editable.
  std::unordered_map<std::string, std::string> unsupportedProperties;
  std::vector<PhSceneResourceReference> resourceReferences;
  // Graph nodes only. In the snapshot, so a caller wiring the graph reads the
  // ports with the rest of the tree instead of reaching into the live scene.
  std::vector<PhSceneObjectPort> ports;
  std::vector<PhSceneObjectExpression> expressions;
  // Nodes only: the components it keeps for plugins that are not loaded.
  std::vector<PhSceneAbsentComponent> absentComponents;
  int siblingIndex = -1;
  // Its own, whatever a preview shows (PhAnimationPreview).
  bool active = true;
  bool hiddenInHierarchy = false;
  // A model used as one part made it: it is neither named, moved nor taken
  // away (PhNodeFlag::OfModel).
  bool ofModel = false;
  bool locked = false;            // self lock
  bool lockedInHierarchy = false; // self or ancestor locked
  bool transformLocked = false;   // a node's transform lock (own)
};

struct PH_API PhSceneObjectKind {
  static constexpr std::string_view Object = "object";
  // A node of any kind (PhSceneNode: a 3D node, a layer, a 2D node) and a
  // component on one. Which kind is the scene's: one scene holds one kind.
  static constexpr std::string_view Node = "node";
  static constexpr std::string_view Component = "component";
  static constexpr std::string_view GraphNode = "graphNode";
};

// The entries of a directory, read as a list of them. Each is shared with the
// directories before it that said the same of the object, so that a big scene
// is not copied for the one thing in it that is moved.
class PhSceneObjectEntries {
public:
  using Shared = std::shared_ptr<const PhSceneObjectDirectoryEntry>;

  class Iterator {
  public:
    using iterator_category = std::forward_iterator_tag;
    using value_type = PhSceneObjectDirectoryEntry;
    using difference_type = std::ptrdiff_t;
    using pointer = const PhSceneObjectDirectoryEntry *;
    using reference = const PhSceneObjectDirectoryEntry &;

    Iterator() = default;
    explicit Iterator(const Shared *at) : _at(at) {}
    reference operator*() const { return **_at; }
    pointer operator->() const { return _at->get(); }
    Iterator &operator++() {
      ++_at;
      return *this;
    }
    Iterator operator++(int) { return Iterator(_at++); }
    bool operator==(const Iterator &) const = default;

  private:
    const Shared *_at = nullptr;
  };

  Iterator begin() const { return Iterator(_entries.data()); }
  Iterator end() const { return Iterator(_entries.data() + _entries.size()); }
  size_t size() const { return _entries.size(); }
  bool empty() const { return _entries.empty(); }
  const PhSceneObjectDirectoryEntry &operator[](size_t index) const {
    return *_entries[index];
  }
  void reserve(size_t count) { _entries.reserve(count); }
  // Never null.
  void push_back(Shared entry) { _entries.push_back(std::move(entry)); }
  void replace(size_t index, Shared entry) {
    _entries[index] = std::move(entry);
  }

private:
  std::vector<Shared> _entries;
};

struct PH_API PhSceneObjectDirectory {
  std::string rootObjectId;
  std::string rootObjectKind;
  PhSceneObjectEntries objects;

  const PhSceneObjectDirectoryEntry *findObject(std::string_view id) const;
  std::vector<const PhSceneObjectDirectoryEntry *>
  childObjects(std::string_view parentId, std::string_view objectKind,
               bool includeHidden = false) const;

private:
  friend class PhSceneObjectDescriber;
  // Places in `objects`, sorted: what the two above look things up by. Null
  // where nobody made them, and they go through all there are.
  struct Index {
    std::vector<uint32_t> byId;
    std::vector<uint32_t> byParent;
  };
  void index();

  std::shared_ptr<const Index> _index;
};

// Describes a scene again and again, as it changes: of an object that is as it
// was the last time (PhMeta::TellsChanges), the entry is the one from then.
class PH_API PhSceneObjectDescriber {
public:
  PhSceneObjectDescriber();
  ~PhSceneObjectDescriber();
  PhSceneObjectDescriber(const PhSceneObjectDescriber &) = delete;
  PhSceneObjectDescriber &operator=(const PhSceneObjectDescriber &) = delete;

  // On the thread the scene is touched on.
  PhSceneObjectDirectory describe(const PhScene &scene);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

PH_API std::vector<PhSceneObjectExpression>
describeExpressions(const PhObject &object);
PH_API PhSceneObjectDirectoryEntry describeSceneObject(const PhObject &object);
PH_API PhSceneObjectDirectory buildSceneObjectDirectory(const PhScene &scene);
