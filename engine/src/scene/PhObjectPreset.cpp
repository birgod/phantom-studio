#include "PhObjectPreset.hpp"

#include <algorithm>
#include <mutex>

namespace {

std::mutex g_mutex;
std::vector<PhObjectPreset> g_registered;

const char *componentBaseFor(PhSceneKind kind) {
  return (kind == PhSceneKind::Scene2d || kind == PhSceneKind::Output)
             ? "Component2d"
             : "Component3d";
}

// The scene kinds, spelled the way the scene types themselves declare them
// (PhScene2d says "2D", PhOutputScene says "Output"), so a component naming one
// and a scene naming one are talking about the same thing.
const char *sceneKindName(PhSceneKind kind) {
  switch (kind) {
  case PhSceneKind::Scene3d:
    return "3D";
  case PhSceneKind::Scene2d:
    return "2D";
  case PhSceneKind::Graph:
    return "Graph";
  case PhSceneKind::Output:
    return "Output";
  }
  return "";
}

// A component may declare which kind of scene it belongs in. Output scenes are
// 2D scenes, so an output component is a Component2d and would otherwise be
// offered in every content scene -- where adding one does nothing, which is the
// worst kind of nothing a menu can do.
//
// Declaring one means "only here". Saying nothing means "wherever the base
// fits", which is what almost every component wants: a renderer, a warp and a
// mask are as much at home on a screen as on a canvas.
bool belongsInScene(PhTypeInfo *type, PhSceneKind kind) {
  const std::string declared =
      PhTypeChain::metadataString(type, PhMeta::SceneKind, "");
  return declared.empty() || declared == sceneKindName(kind);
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
        !type->hasMetadata("nodePreset") || !belongsInScene(type, kind))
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

} // namespace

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
