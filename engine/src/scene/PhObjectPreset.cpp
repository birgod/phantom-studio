#include "PhObjectPreset.hpp"
#include "PhComponent3d.hpp"
#include "PhLayer.hpp"
#include "PhLayerComponent.hpp"
#include "PhNode3d.hpp"

#include <algorithm>
#include <mutex>
#include <utility>

namespace {

std::mutex g_mutex;
std::vector<PhObjectPreset> g_registered;

const char *componentBaseFor(PhSceneKind kind) {
  return kind == PhSceneKind::SceneComposite ? "LayerComponent" : "Component3d";
}

// Components tagged type_meta("nodePreset") become "create a node carrying
// this component" entries (Camera, Light, ...).
void appendComponentPresets(PhSceneKind kind,
                            std::vector<PhObjectPreset> &out) {
  PhTypeInfo *base = PhTypeRegistry::getTypeByName(componentBaseFor(kind));
  if (!base)
    return;
  for (PhTypeInfo *type : PhTypeRegistry::getAllDerivedTypes(base)) {
    if (!type || type->getConstructorCount() == 0 ||
        !type->hasMetadata("nodePreset"))
      continue;
    PhObjectPreset preset;
    preset.id = type->getName();
    preset.displayName = type->getMetadata("nodePreset").toString();
    preset.category =
        PhTypeChain::metadataString(type, PhMeta::PresetCategory, "General");
    preset.sceneKind = kind;
    preset.source = PhObjectPreset::Source::Component;
    out.push_back(std::move(preset));
  }
}

// Every constructible graph node type is creatable; "category" groups them.
void appendGraphPresets(std::vector<PhObjectPreset> &out) {
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("GraphNode");
  if (!base)
    return;

  auto append = [&out](PhTypeInfo *type) {
    if (!type || type->isAbstract() || type->getConstructorCount() == 0)
      return;
    PhObjectPreset preset;
    preset.id = type->getName();
    preset.displayName = type->getName();
    preset.category =
        PhTypeChain::metadataString(type, PhMeta::Category, "Other");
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
  return type.hasMetadata("nodePreset")
             ? type.getMetadata("nodePreset").toString()
             : std::string("Node");
}

// type_meta("presetCompanions"): components a preset adds beside its own (a
// source preset adds the renderer that draws it). Whitespace-separated.
std::vector<std::string> presetCompanions(const PhTypeInfo &type) {
  std::vector<std::string> names;
  if (!type.hasMetadata("presetCompanions"))
    return names;
  const std::string list = type.getMetadata("presetCompanions").toString();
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

std::unique_ptr<PhNode3d> phMakePresetNode3d(const std::string &componentType) {
  const PhTypeInfo *type = PhTypeRegistry::getTypeByName(componentType);
  if (!type)
    return nullptr;
  auto node = std::make_unique<PhNode3d>(presetNodeName(*type));
  // createComponent brings the component's own companions along.
  if (!node->createComponent(componentType))
    return nullptr;
  for (const auto &companion : presetCompanions(*type))
    if (!node->findComponent(companion))
      node->createComponent(companion);
  return node;
}

std::unique_ptr<PhLayer> phMakePresetLayer(const std::string &componentType) {
  const PhTypeInfo *type = PhTypeRegistry::getTypeByName(componentType);
  if (!type)
    return nullptr;
  auto component = phCreateComponentInstance<PhLayerComponent>(componentType);
  if (!component)
    return nullptr;
  auto node = std::make_unique<PhLayer>(presetNodeName(*type));
  node->addComponent(std::move(component));
  for (const auto &companion : presetCompanions(*type))
    if (auto made = phCreateComponentInstance<PhLayerComponent>(companion))
      node->addComponent(std::move(made));
  return node;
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
