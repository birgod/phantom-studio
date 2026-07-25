#include "PhObjectPreset.hpp"

#include <algorithm>
#include <mutex>

namespace {

std::mutex g_mutex;
std::vector<PhObjectPreset> g_registered;

const char *componentBaseFor(PhSceneKind kind) {
  return kind == PhSceneKind::Scene2d ? "PhComponent2d" : "PhComponent3d";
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
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PhGraphNode");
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
