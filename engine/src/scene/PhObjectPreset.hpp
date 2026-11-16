#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhTypeChain.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <memory>
#include <string>
#include <vector>

class PhSceneNode;

// Which scene a preset can be created in.
enum class PhSceneKind { Scene3d, SceneComposite, Scene2d, Graph };

// One entry in the "what can I add here?" catalog, whatever it is made of.
//
// The editor used to build two separate lists -- tagged components for 3D/2D
// scenes, reflected node types for graph scenes -- with their own menu code and
// their own signal each. They are the same question, so they are one list now,
// and `source` says how to instantiate the chosen entry.
struct PH_API PhObjectPreset {
  // Dispatch key: the reflected component type, the graph node type, or the
  // prefab's asset path.
  std::string id;
  std::string displayName;
  std::string category;
  PhSceneKind sceneKind = PhSceneKind::Scene3d;

  enum class Source {
    Component, // a node carrying this component (type_meta "nodePreset")
    GraphNode, // a reflected PhGraphNode type
    Prefab,    // a saved prefab asset
  };
  Source source = Source::Component;
};

class PH_API PhObjectPresetRegistry {
public:
  // Everything creatable in a scene of this kind, sorted by category then name.
  //
  // 3D/2D: every constructible component declaring type_meta("nodePreset").
  // Graph: every constructible PhGraphNode type, grouped by type_meta
  // ("category"). No manual registration either way.
  static std::vector<PhObjectPreset> presets(PhSceneKind kind);

  // Presets registered from code (a plugin offering something the reflection
  // rules above cannot express). Merged into presets() ahead of the derived
  // entries.
  static void add(PhObjectPreset preset);
  static void remove(const std::string &id);
};

// What choosing a component preset makes, wherever it is chosen (the
// outliner, a viewport): `node` -- a new one of the scene's kind -- named after
// the preset, carrying the component and the companions it brings (type_meta
// "companionComponents" and "presetCompanions"). False when `componentType`
// names no constructible component of that kind.
PH_API bool phFillPresetNode(PhSceneNode &node,
                             const std::string &componentType);

template <typename NodeT>
std::unique_ptr<NodeT> phMakePresetNode(const std::string &componentType) {
  auto node = std::make_unique<NodeT>();
  if (!phFillPresetNode(*node, componentType))
    return nullptr;
  return node;
}

// Instantiate a reflected component by type name and return it as the requested
// component base pointer (adjusting for the base-class offset, across any
// number of inheritance levels). Returns null if the type is unknown,
// non-constructible, or not derived from Base.
template <typename Base>
std::shared_ptr<Base> phCreateComponentInstance(const std::string &typeName) {
  auto *typeInfo = PhTypeRegistry::getTypeByName(typeName);
  if (!typeInfo || typeInfo->getConstructorCount() == 0)
    return nullptr;

  auto *baseType = PhTypeRegistry::getType<Base>();
  if (!baseType)
    return nullptr;

  auto variant = typeInfo->create();
  auto sharedVoid = variant.getObjectRef();
  if (!sharedVoid)
    return nullptr;

  void *basePtrRaw = PhTypeChain::upcast(typeInfo, baseType, sharedVoid.get());
  if (!basePtrRaw)
    return nullptr;
  return std::shared_ptr<Base>(sharedVoid, static_cast<Base *>(basePtrRaw));
}
