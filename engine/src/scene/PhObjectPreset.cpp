#include "scene/PhObjectPreset.hpp"

#include "reflection/PhMeta.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhSceneNode.hpp"

#include <algorithm>
#include <mutex>
#include <utility>

namespace {

std::mutex g_mutex;
std::vector<PhObjectPreset> g_registered;

const char *componentBaseFor(PhSceneKind kind) {
  switch (kind) {
  case PhSceneKind::SceneComposite:
    return "LayerComponent";
  case PhSceneKind::Scene2d:
    return "Component2d";
  default:
    return "Component3d";
  }
}

// Components tagged PhMeta::NodePreset become "create a node carrying
// this component" entries (Camera, Light, ...).
void appendComponentPresets(PhSceneKind kind,
                            std::vector<PhObjectPreset> &out) {
  PhTypeInfo *base = PhTypeRegistry::findType(componentBaseFor(kind));
  if (!base)
    return;
  for (PhTypeInfo *type : PhTypeRegistry::getAllDerivedTypes(base)) {
    if (!type || type->constructorCount() == 0 ||
        type->meta(PhMeta::NodePreset).empty())
      continue;
    PhObjectPreset preset;
    preset.id = type->name();
    preset.displayName = type->meta(PhMeta::NodePreset);
    preset.category = type->inheritedMeta(PhMeta::PresetCategory);
    preset.sceneKind = kind;
    preset.source = PhObjectPreset::Source::Component;
    out.push_back(std::move(preset));
  }
}

// Every constructible graph node type is creatable; "category" groups them.
void appendGraphPresets(std::vector<PhObjectPreset> &out) {
  PhTypeInfo *base = PhTypeRegistry::findType("GraphNode");
  if (!base)
    return;

  auto append = [&out](PhTypeInfo *type) {
    if (!type || type->isAbstract() || type->constructorCount() == 0)
      return;
    PhObjectPreset preset;
    preset.id = type->name();
    preset.displayName = type->name();
    preset.category = type->inheritedMeta(PhMeta::Category);
    if (preset.category.empty())
      preset.category = "Other";
    preset.sceneKind = PhSceneKind::Graph;
    preset.source = PhObjectPreset::Source::GraphNode;
    out.push_back(std::move(preset));
  };

  append(base);
  for (PhTypeInfo *type : PhTypeRegistry::getAllDerivedTypes(base))
    append(type);
}

// The node a preset is wrapped in is named after it.
std::string presetNodeName(const PhTypeInfo &type) {
  const std::string name = type.meta(PhMeta::NodePreset);
  return name.empty() ? "Node" : name;
}

// The components a preset adds beside its own (PhMeta::PresetCompanions).
std::vector<std::string> presetCompanions(const PhTypeInfo &type) {
  std::vector<std::string> names;
  const std::string list = type.meta(PhMeta::PresetCompanions);
  std::string name;
  for (const char c : list + ' ') {
    if (c == ' ' || c == '\t' || c == '\n') {
      if (!name.empty())
        names.push_back(std::exchange(name, {}));
    } else {
      name.push_back(c);
    }
  }
  return names;
}

} // namespace

bool phFillPresetNode(PhSceneNode &node, const std::string &componentType) {
  const PhTypeInfo *type = PhTypeRegistry::findType(componentType);
  if (!type)
    return false;
  node.setName(presetNodeName(*type));
  // createNodeComponent brings the component's own companions along.
  if (!node.createNodeComponent(componentType))
    return false;
  for (const auto &companion : presetCompanions(*type))
    if (!node.findNodeComponent(companion))
      node.createNodeComponent(companion);
  for (PhComponent *component : node.nodeComponents())
    component->onMadeNew();
  return true;
}

std::vector<PhObjectPreset> PhObjectPresetRegistry::presets(PhSceneKind kind) {
  std::vector<PhObjectPreset> result;
  {
    std::lock_guard lock(g_mutex);
    for (const auto &preset : g_registered)
      if (preset.sceneKind == kind)
        result.push_back(preset);
  }

  if (kind == PhSceneKind::Graph)
    appendGraphPresets(result);
  else
    appendComponentPresets(kind, result);

  // Deduplicate by id, keeping the first (registered presets override derived
  // ones), then order by category and name so menus are stable.
  std::vector<PhObjectPreset> unique;
  unique.reserve(result.size());
  for (auto &preset : result) {
    const bool seen =
        std::ranges::any_of(unique, [&preset](const PhObjectPreset &existing) {
          return existing.id == preset.id;
        });
    if (!seen)
      unique.push_back(std::move(preset));
  }
  std::ranges::stable_sort(
      unique, [](const PhObjectPreset &a, const PhObjectPreset &b) {
        return a.category != b.category ? a.category < b.category
                                        : a.displayName < b.displayName;
      });
  return unique;
}

void PhObjectPresetRegistry::add(PhObjectPreset preset) {
  if (preset.id.empty())
    return;
  std::lock_guard lock(g_mutex);
  std::erase_if(g_registered, [&preset](const PhObjectPreset &existing) {
    return existing.id == preset.id;
  });
  g_registered.push_back(std::move(preset));
}

void PhObjectPresetRegistry::remove(const std::string &id) {
  std::lock_guard lock(g_mutex);
  std::erase_if(g_registered, [&id](const PhObjectPreset &preset) {
    return preset.id == id;
  });
}
