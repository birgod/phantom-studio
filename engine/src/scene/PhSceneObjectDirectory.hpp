#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <string>
#include <string_view>
#include <unordered_map>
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

struct PH_API PhSceneObjectDirectory {
  std::string rootObjectId;
  std::string rootObjectKind;
  std::vector<PhSceneObjectDirectoryEntry> objects;

  const PhSceneObjectDirectoryEntry *findObject(std::string_view id) const;
  std::vector<const PhSceneObjectDirectoryEntry *>
  childObjects(std::string_view parentId, std::string_view objectKind,
               bool includeHidden = false) const;
};

PH_API std::vector<PhSceneObjectExpression>
describeExpressions(const PhObject &object);
PH_API PhSceneObjectDirectoryEntry describeSceneObject(const PhObject &object);
PH_API PhSceneObjectDirectory buildSceneObjectDirectory(const PhScene &scene);
