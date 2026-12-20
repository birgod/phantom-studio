#include <asset/PhAsset.hpp>
#include <asset/PhAssetAction.hpp>
#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/PhResource.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/PhObjectPreset.hpp>
#include <scene/PhSceneMeta.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>

#include <algorithm>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

bool hasPreset(const std::vector<PhObjectPreset> &presets,
               const std::string &id) {
  return std::ranges::any_of(
      presets, [&id](const PhObjectPreset &p) { return p.id == id; });
}

const PhObjectPreset *findPreset(const std::vector<PhObjectPreset> &presets,
                                 const std::string &id) {
  auto it = std::ranges::find_if(
      presets, [&id](const PhObjectPreset &p) { return p.id == id; });
  return it == presets.end() ? nullptr : &*it;
}

// A tagged component: becomes a "create a node carrying this" catalog entry.
class PresetTestComponent3d : public PhComponent3d {};

// A resource declaring its own verbs, one of them parameterised.
class ActionTestResource : public PhResource {
public:
  int bakeCount = 0;
  void bake() { ++bakeCount; }
  void tweak(int) {}
};

} // namespace

PH_REGISTRATION {
  PhType<PresetTestComponent3d>("PresetTestComponent3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Preset Test")
      .type_meta(PhMeta::PresetCategory, "Testing");

  PhType<ActionTestResource>("ActionTestResource")
      .constructor<>()
      .base_class<PhResource>()
      .method("bake", &ActionTestResource::bake)
      .meta(PhMeta::AssetAction, "Bake")
      .method("tweak", &ActionTestResource::tweak)
      .params({"amount"})
      .meta(PhMeta::AssetAction, "Tweak...");
}

// ── Presets ────────────────────────────────────────────────────────────────

// A tagged component shows up with no registration call.
TEST(PhObjectPresetTest, TaggedComponentBecomesAPreset) {
  const auto presets = PhObjectPresetRegistry::presets(PhSceneKind::Scene3d);
  const PhObjectPreset *preset = findPreset(presets, "PresetTestComponent3d");
  ASSERT_NE(preset, nullptr);
  EXPECT_EQ(preset->displayName, "Preset Test");
  EXPECT_EQ(preset->category, "Testing");
  EXPECT_EQ(preset->source, PhObjectPreset::Source::Component);
  EXPECT_EQ(preset->sceneKind, PhSceneKind::Scene3d);
}

// The same call answers for a graph scene, which used to need its own catalog,
// its own menu branch and its own signal.
TEST(PhObjectPresetTest, GraphSceneSharesTheCatalogShape) {
  const auto presets = PhObjectPresetRegistry::presets(PhSceneKind::Graph);
  ASSERT_FALSE(presets.empty());
  EXPECT_TRUE(hasPreset(presets, "GraphNode"));
  for (const auto &preset : presets) {
    EXPECT_EQ(preset.sceneKind, PhSceneKind::Graph);
    EXPECT_EQ(preset.source, PhObjectPreset::Source::GraphNode);
    EXPECT_FALSE(preset.category.empty());
  }
}

// Kinds do not leak into each other.
TEST(PhObjectPresetTest, KindsAreSeparate) {
  EXPECT_FALSE(
      hasPreset(PhObjectPresetRegistry::presets(PhSceneKind::SceneComposite),
                "PresetTestComponent3d"));
  EXPECT_FALSE(hasPreset(PhObjectPresetRegistry::presets(PhSceneKind::Graph),
                         "PresetTestComponent3d"));
}

// Entries are ordered by category then name, so menus do not reshuffle.
TEST(PhObjectPresetTest, CatalogIsOrdered) {
  const auto presets = PhObjectPresetRegistry::presets(PhSceneKind::Graph);
  ASSERT_GT(presets.size(), 1u);
  for (size_t i = 1; i < presets.size(); ++i) {
    const bool ordered = presets[i - 1].category < presets[i].category ||
                         (presets[i - 1].category == presets[i].category &&
                          presets[i - 1].displayName <= presets[i].displayName);
    EXPECT_TRUE(ordered) << presets[i - 1].category << "/"
                         << presets[i - 1].displayName << " before "
                         << presets[i].category << "/"
                         << presets[i].displayName;
  }
}

// A preset registered from code overrides the derived entry with the same id.
TEST(PhObjectPresetTest, RegisteredPresetOverridesTheDerivedOne) {
  PhObjectPreset custom;
  custom.id = "PresetTestComponent3d";
  custom.displayName = "Overridden";
  custom.category = "Plugin";
  custom.sceneKind = PhSceneKind::Scene3d;
  PhObjectPresetRegistry::add(custom);

  const auto presets = PhObjectPresetRegistry::presets(PhSceneKind::Scene3d);
  const PhObjectPreset *preset = findPreset(presets, "PresetTestComponent3d");
  ASSERT_NE(preset, nullptr);
  EXPECT_EQ(preset->displayName, "Overridden");

  PhObjectPresetRegistry::remove("PresetTestComponent3d");
  // Kept: what is found points into it.
  const auto afterRemoval =
      PhObjectPresetRegistry::presets(PhSceneKind::Scene3d);
  const PhObjectPreset *restored =
      findPreset(afterRemoval, "PresetTestComponent3d");
  ASSERT_NE(restored, nullptr);
  EXPECT_EQ(restored->displayName, "Preset Test");
}

// What a preset makes is one node, named after it, carrying the component and
// the companions it declares -- the same from the outliner as from a viewport.
TEST(PhObjectPresetTest, APresetMakesItsNodeWithItsCompanions) {
  auto mesh = phMakePresetNode<PhNode3d>("MeshComponent3d");
  ASSERT_NE(mesh, nullptr);
  EXPECT_EQ(mesh->name(), "Mesh");
  EXPECT_NE(mesh->getComponent<PhMeshComponent3d>(), nullptr);
  EXPECT_NE(mesh->getComponent<PhMeshRendererComponent3d>(), nullptr)
      << "companionComponents: drawable as made";

  auto sprite = phMakePresetNode<PhLayer>("SpriteLayerComponent");
  ASSERT_NE(sprite, nullptr);
  EXPECT_EQ(sprite->name(), "Sprite");
  EXPECT_NE(sprite->getComponent<PhSpriteLayerComponent>(), nullptr);
  EXPECT_NE(sprite->getComponent<PhRendererLayerComponent>(), nullptr)
      << "presetCompanions";

  EXPECT_EQ(phMakePresetNode<PhNode3d>("NoSuchComponent"), nullptr);
  EXPECT_EQ(phMakePresetNode<PhLayer>("MeshComponent3d"), nullptr)
      << "a 3D component makes no 2D node";
}

// ── Asset actions ──────────────────────────────────────────────────────────

// Verbs come from reflected methods, including ones declared on a base type.
TEST(PhAssetActionTest, CollectsDeclaredAndInheritedVerbs) {
  const auto actions = PhAssetActions::forType("ActionTestResource");
  auto labelled = [&actions](const char *method) {
    auto it = std::ranges::find_if(actions, [method](const PhAssetAction &a) {
      return a.methodName == method;
    });
    return it == actions.end() ? std::string{} : it->label;
  };
  EXPECT_EQ(labelled("bake"), "Bake");
  EXPECT_EQ(labelled("tweak"), "Tweak...");
  // Declared once on PhResource, inherited by every resource type.
  EXPECT_EQ(labelled("reload"), "Reload");
}

// Parameter counts are reported so a caller knows an argument form is needed.
TEST(PhAssetActionTest, ReportsParameterCount) {
  const auto actions = PhAssetActions::forType("ActionTestResource");
  for (const auto &action : actions) {
    if (action.methodName == "bake")
      EXPECT_EQ(action.parameterCount, 0u);
    if (action.methodName == "tweak")
      EXPECT_EQ(action.parameterCount, 1u);
  }
}

// An unknown type offers nothing rather than crashing.
TEST(PhAssetActionTest, UnknownTypeYieldsNothing) {
  EXPECT_TRUE(PhAssetActions::forType("NoSuchResourceType").empty());
}

// assetActionWhen gates a verb on the asset, so "Reload" is hidden for an
// internally authored asset that has no source file to re-read.
TEST(PhAssetActionTest, ConditionsGateByAssetMode) {
  PhAsset copied;
  copied.id = "a";
  copied.typeName = "ActionTestResource";
  copied.mode = PhAssetMode::Copy;
  copied.source = "assets://thing.dat";

  PhAsset internal = copied;
  internal.mode = PhAssetMode::Internal;

  auto methodNames = [](const std::vector<PhAssetAction> &actions) {
    std::vector<std::string> out;
    for (const auto &a : actions)
      out.push_back(a.methodName);
    return out;
  };

  const auto forCopied = methodNames(PhAssetActions::forAsset(copied));
  const auto forInternal = methodNames(PhAssetActions::forAsset(internal));
  EXPECT_NE(std::ranges::find(forCopied, "reload"), forCopied.end());
  EXPECT_EQ(std::ranges::find(forInternal, "reload"), forInternal.end());
  // An unconditional verb survives either way.
  EXPECT_NE(std::ranges::find(forCopied, "bake"), forCopied.end());
  EXPECT_NE(std::ranges::find(forInternal, "bake"), forInternal.end());
}

// Invoking runs the reflected method on the live resource.
TEST(PhAssetActionTest, InvokeCallsTheMethod) {
  ActionTestResource resource;
  const auto actions = PhAssetActions::forType("ActionTestResource");
  auto bake = std::ranges::find_if(
      actions, [](const PhAssetAction &a) { return a.methodName == "bake"; });
  ASSERT_NE(bake, actions.end());

  EXPECT_TRUE(PhAssetActions::invoke(*bake, resource));
  EXPECT_EQ(resource.bakeCount, 1);

  // A verb that takes arguments is not invocable without them.
  auto tweak = std::ranges::find_if(
      actions, [](const PhAssetAction &a) { return a.methodName == "tweak"; });
  ASSERT_NE(tweak, actions.end());
  EXPECT_FALSE(PhAssetActions::invoke(*tweak, resource));
}
