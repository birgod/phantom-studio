// An imported model used as one part: what is in it is as its asset has it, and
// follows that.

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "command/PhCommandServer.hpp"
#include "command/component/PhDetachPrefabCommand.hpp"
#include "command/component/PhRemoveComponentCommand.hpp"
#include "command/component/PhResetModelPartsCommand.hpp"
#include "command/node/PhDeleteNodeCommand.hpp"
#include "command/node/PhMoveNodeCommand.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "command/property/PhSetExpressionCommand.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "core/PhBase64.hpp"
#include "os/PhFilePath.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/components/PhAnimationComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhModelComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/PhDropServer.hpp"
#include "scene/PhSceneEdits.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/prefab/PhPrefabUse.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Members = std::map<std::string, PhVariant>;

template <typename T>
void append(std::string &bytes, std::initializer_list<T> values) {
  for (T value : values)
    bytes.append(reinterpret_cast<const char *>(&value), sizeof(T));
}

// Two bones and a skinned arm of wood on them that waves, and a base of metal
// beside it with `more`, a node, on it.
//
//   the model's root
//   ├─ Bone0
//   │  └─ Bone1
//   ├─ Arm           skinned by both, Wood
//   └─ Base          `metal`
//      └─ `more`     the same mesh again
std::string figure(const std::string &more, const std::string &metal) {
  std::string bin;
  append<float>(bin, {0, 0, 0, 0.1f, 0, 0, 0, 2, 0});         // positions 0
  append<uint8_t>(bin, {0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0}); // joints 36
  append<float>(bin, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0});   // weights 48
  append<uint16_t>(bin, {0, 1, 2, 0});                        // indices 96
  append<float>(bin, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}); // 104
  append<float>(bin, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 1});
  append<float>(bin, {0, 1}); // times 232
  const float s = std::sqrt(0.5f);
  append<float>(bin, {0, 0, 0, 1, 0, 0, s, s}); // rotations 240
  return R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0, 2, 3]}],
  "nodes": [
    {"name": "Bone0", "children": [1]},
    {"name": "Bone1", "translation": [0, 1, 0]},
    {"name": "Arm", "mesh": 0, "skin": 0},
    {"name": "Base", "mesh": 1, "children": [4]},
    {"name": ")" +
         more + R"(", "mesh": 1, "translation": [3, 0, 0]}
  ],
  "materials": [{"name": "Wood"}, {"name": ")" +
         metal + R"("}],
  "meshes": [
    {"name": "Arm", "primitives": [{"material": 0, "indices": 3,
      "attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2}}]},
    {"name": "Base", "primitives": [{"material": 1, "indices": 3,
      "attributes": {"POSITION": 0}}]}
  ],
  "skins": [{"joints": [0, 1], "inverseBindMatrices": 4}],
  "animations": [{"name": "Wave",
    "channels": [{"sampler": 0, "target": {"node": 1, "path": "rotation"}}],
    "samplers": [{"input": 5, "output": 6}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
     "min": [0, 0, 0], "max": [0.1, 2, 0]},
    {"bufferView": 1, "componentType": 5121, "count": 3, "type": "VEC4"},
    {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"},
    {"bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR"},
    {"bufferView": 4, "componentType": 5126, "count": 2, "type": "MAT4"},
    {"bufferView": 5, "componentType": 5126, "count": 2, "type": "SCALAR",
     "min": [0], "max": [1]},
    {"bufferView": 6, "componentType": 5126, "count": 2, "type": "VEC4"}
  ],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 36},
    {"buffer": 0, "byteOffset": 36, "byteLength": 12},
    {"buffer": 0, "byteOffset": 48, "byteLength": 48},
    {"buffer": 0, "byteOffset": 96, "byteLength": 6},
    {"buffer": 0, "byteOffset": 104, "byteLength": 128},
    {"buffer": 0, "byteOffset": 232, "byteLength": 8},
    {"buffer": 0, "byteOffset": 240, "byteLength": 32}
  ],
  "buffers": [{"byteLength": )" +
         std::to_string(bin.size()) +
         R"(, "uri": "data:application/octet-stream;base64,)" +
         phBase64Encode(bin) + R"("}]
})";
}

class PhModelComponentTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.display = PhEngineDisplay::Off;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    root = fs::temp_directory_path() /
           (std::string("PhModelTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Show"));
    ASSERT_NE(PhEngine::instance().openProject(PhFilePath::toUtf8(root)),
              nullptr);
    scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    assets = PhEngine::instance().findSubsystem<PhAssetServer>();
    scene = std::make_shared<PhScene3d>();
    ASSERT_TRUE(scenes->registerScene(pathOf("Stage.asset"), scene));
    ASSERT_TRUE(scenes->loadScene(scene->id()));

    write(root / "Figure.gltf", figure("Knob", "Metal"));
    const auto made =
        assets->importAsset(PhFilePath::toUtf8(root / "Figure.gltf"),
                            PhFilePath::toUtf8(root / "assets"));
    ASSERT_TRUE(made.succeeded);
    path = made.path;
    ASSERT_NE(assets->findByPath(path), nullptr);
    assets->openAsset(path);
    model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
        PhEngine::instance().getSubsystem<PhResourceServer>().findById(
            assets->findByPath(path)->id));
    ASSERT_NE(model, nullptr);
  }
  void TearDown() override {
    model.reset();
    scene.reset();
    scenes->closeAllScenes();
    PhEngine::instance().closeProject();
    fs::remove_all(root);
  }

  static void write(const fs::path &file, const std::string &text) {
    std::ofstream(file, std::ios::binary) << text;
  }
  // The file of the asset is another now, and it is read again.
  void change(const std::string &text) {
    write(PhFilePath::fromUtf8(
              PhAssetServer::resolveSource(*assets->findByPath(path))),
          text);
    ASSERT_TRUE(assets->reimport(path));
  }
  std::string pathOf(const std::string &name) const {
    return PhFilePath::toUtf8(root / "assets" / name);
  }
  bool waitFor(const std::function<bool()> &done) {
    const auto end = std::chrono::steady_clock::now() + 8s;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      PhEngine::instance().update();
      std::this_thread::sleep_for(3ms);
    }
    return true;
  }
  static std::unique_ptr<PhNode3d> dropped(const std::string &path) {
    PhDropPayload payload;
    payload.kind = PhDropPayload::Kind::Asset;
    payload.path = path;
    payload.typeName = "SceneContainer3dResource";
    return PhEngine::instance()
        .getSubsystem<PhDropServer>()
        .resolve(PhDropTarget::Scene3d, payload)
        .node3d;
  }
  PhNode3d *drop() {
    auto node = dropped(path);
    return node ? scene->rootNode()->addChild(std::move(node)) : nullptr;
  }
  // One whose parts a person sees.
  PhNode3d *shown() {
    PhNode3d *node = drop();
    partOf(node)->setShowParts(true);
    return node;
  }
  template <typename Component> static Component *put(PhNode3d &node) {
    auto component = std::make_shared<Component>();
    node.addComponent(component);
    return component.get();
  }
  static PhVector3f position(PhNode3d *node, const char *place) {
    PhNode3d *at = node->findByPath(place);
    return at ? at->transform().position() : PhVector3f(-1, -1, -1);
  }
  static PhModelComponent3d *partOf(PhNode3d *node) {
    return node ? node->getComponent<PhModelComponent3d>() : nullptr;
  }
  static bool has(PhNode3d *node, const char *place) {
    return node->findByPath(place) != nullptr;
  }
  static PhMeshRendererComponent3d *rendererAt(PhNode3d *node,
                                               const char *place) {
    PhNode3d *at = node->findByPath(place);
    return at ? at->getComponentInChildren<PhMeshRendererComponent3d>()
              : nullptr;
  }
  static std::shared_ptr<PhMaterial3dResource> wornAt(PhNode3d *node,
                                                      const char *place) {
    auto *renderer = rendererAt(node, place);
    return renderer ? renderer->getMaterialAt(0) : nullptr;
  }
  // A material the project knows by its id.
  static std::shared_ptr<PhPbrMaterial3dResource> madeMaterial() {
    return PhEngine::instance()
        .getSubsystem<PhResourceServer>()
        .create<PhPbrMaterial3dResource>("gold-of-a-test");
  }

  fs::path root;
  std::string path;
  PhSceneServer *scenes = nullptr;
  PhAssetServer *assets = nullptr;
  std::shared_ptr<PhScene3d> scene;
  std::shared_ptr<PhSceneContainer3dResource> model;
};

TEST_F(PhModelComponentTest, ADropIsOneNodeWithAllTheModelBelowIt) {
  PhNode3d *one = drop();
  ASSERT_TRUE(partOf(one));
  EXPECT_EQ(one->name(), "Figure");
  EXPECT_EQ(partOf(one)->model().get(), model.get());
  EXPECT_EQ(partOf(one)->status().severity, PhSeverity::Ok);
  EXPECT_TRUE(has(one, "Bone0/Bone1"));
  EXPECT_TRUE(has(one, "Base/Knob"));
  // Nobody sees or picks one of them, but the node they are of.
  EXPECT_TRUE(phIsListed(*one));
  for (PhNode3d *child : one->children())
    EXPECT_FALSE(phIsListed(*child));
  EXPECT_EQ(phPickedAs(one->findByPath("Base/Knob")), one);
  // The skin bends under the node itself, and what moves it is there to set.
  auto *skin = one->getComponentInChildren<PhSkinComponent3d>();
  ASSERT_TRUE(skin);
  EXPECT_EQ(skin->skeleton().get(), one);
  auto *animation = one->getComponent<PhAnimationComponent3d>();
  ASSERT_TRUE(animation);
  EXPECT_TRUE(phIsListed(*animation));
}

// A scene opens on a model that a loading thread has read by then, which has
// no asset server to ask what a person said of the model.
TEST_F(PhModelComponentTest, OneReadAheadOfItsSceneIsAsItsAssetSays) {
  const std::string stage = pathOf("Wood.asset");
  ASSERT_TRUE(assets->createAsset("Scene3d", stage));
  const auto open = [&] {
    const std::string id = scenes->openSceneAsset(stage);
    return dynamic_cast<PhScene3d *>(scenes->findScene(id));
  };
  PhScene3d *wood = open();
  ASSERT_TRUE(wood);
  model->setScale(3.0f);
  const auto metalOf = [](const PhSceneContainer3dResource &container) {
    return std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
        container.findMaterial("materials/1")); // Metal
  };
  ASSERT_TRUE(metalOf(*model));
  metalOf(*model)->setBaseMetalness(0.25f);
  assets->saveAssets();
  wood->rootNode()->addChild(dropped(path));
  ASSERT_TRUE(scenes->saveSceneAsset(stage));
  ASSERT_TRUE(scenes->unregisterScene(stage));

  // As in a project just opened: nothing of the model is there.
  auto &resources = PhEngine::instance().getSubsystem<PhResourceServer>();
  const std::string id = assets->findByPath(path)->id;
  const std::weak_ptr<PhSceneContainer3dResource> before = model;
  model.reset();
  for (const std::string &each : resources.createdIds())
    if (each.starts_with(id))
      resources.destroy(each);
  ASSERT_TRUE(before.expired());

  ASSERT_TRUE(scenes->preloadScenesAndWait({stage}, 8s));
  ASSERT_TRUE(resources.findById(id)) << "not read ahead";
  wood = open();
  ASSERT_TRUE(wood);
  auto *part = wood->rootNode()->getComponentInChildren<PhModelComponent3d>();
  ASSERT_TRUE(part);
  ASSERT_TRUE(part->model().get());
  EXPECT_FLOAT_EQ(part->model()->scale(), 3.0f);
  ASSERT_TRUE(metalOf(*part->model()));
  EXPECT_FLOAT_EQ(metalOf(*part->model())->baseMetalness(), 0.25f);
  EXPECT_FALSE(assets->isAssetModified(path)) << "nobody has edited it";
}

TEST_F(PhModelComponentTest, AFileThatIsNoAssetIsTheNodesInIt) {
  const auto loose = dropped(PhFilePath::toUtf8(root / "Figure.gltf"));
  ASSERT_TRUE(loose);
  EXPECT_FALSE(partOf(loose.get()));
  EXPECT_TRUE(phIsListed(*loose->findByPath("Base")));
}

TEST_F(PhModelComponentTest, TheSceneSavesTheUseAndNotWhatIsInIt) {
  PhNode3d *one = drop();
  one->createChild("Label"); // a person's own
  const PhArchive saved = PhScene3dArchive::saveNode(*one);
  const auto &children = saved.find("children")->elements();
  ASSERT_EQ(children.size(), 1u);
  EXPECT_EQ(children[0].value("name", std::string()), "Label");
  EXPECT_EQ(saved.find("components")->size(), 2u); // Model, Animation

  // Read back, it is whole again: once it is in a scene.
  const std::string knob = one->findByPath("Base/Knob")->id();
  scene->rootNode()->takeChild(one);
  PhNode3d *back =
      scene->rootNode()->addChild(PhScene3dArchive::createNode(saved));
  ASSERT_TRUE(has(back, "Base/Knob"));
  EXPECT_EQ(back->findByPath("Base/Knob")->id(), knob);
  EXPECT_TRUE(has(back, "Label"));
  EXPECT_EQ(back->getComponents<PhAnimationComponent3d>().size(), 1u);
  EXPECT_EQ(back->getComponentInChildren<PhSkinComponent3d>()->skeleton().get(),
            back);
}

TEST_F(PhModelComponentTest, EveryUseFollowsTheFile) {
  PhNode3d *one = drop();
  PhNode3d *other = drop();
  one->transform().setPosition({5.0f, 0.0f, 0.0f});
  one->createChild("Label");
  const std::string base = one->findByPath("Base")->id();
  const auto mesh =
      one->findByPath("Arm")->getComponentInChildren<PhMeshComponent3d>();
  const auto shown = mesh->mesh().shared();

  change(figure("Handle", "Metal"));
  ASSERT_TRUE(waitFor(
      [&] { return has(one, "Base/Handle") && has(other, "Base/Handle"); }));
  EXPECT_FALSE(has(one, "Base/Knob"));
  EXPECT_TRUE(has(one, "Label"));
  EXPECT_EQ(one->transform().position(), PhVector3f(5.0f, 0.0f, 0.0f));
  // What is still there is known by the same id, and shows the same mesh.
  EXPECT_EQ(one->findByPath("Base")->id(), base);
  EXPECT_NE(other->findByPath("Base")->id(), base);
  EXPECT_EQ(one->findByPath("Arm")
                ->getComponentInChildren<PhMeshComponent3d>()
                ->mesh()
                .shared(),
            shown);
  EXPECT_EQ(one->getComponents<PhAnimationComponent3d>().size(), 1u);
}

TEST_F(PhModelComponentTest, EveryUseIsAsLargeAsTheAssetSays) {
  PhNode3d *one = drop();
  one->transform().setScale(PhVector3f(2.0f, 2.0f, 2.0f)); // by hand
  model->setScale(0.5f);
  const auto size = [](PhNode3d *node) {
    return node->transform().scale().x();
  };
  ASSERT_TRUE(waitFor([&] { return std::abs(size(one) - 1.0f) < 1e-5f; }));
  EXPECT_TRUE(has(one, "Base/Knob"));
  // One that is dropped now is that large to begin with.
  EXPECT_FLOAT_EQ(size(drop()), 0.5f);

  // The asset is another while the scene is closed.
  const PhArchive saved = PhScene3dArchive::saveNode(*one);
  scene->rootNode()->takeChild(one);
  model->setScale(1.0f);
  PhNode3d *back =
      scene->rootNode()->addChild(PhScene3dArchive::createNode(saved));
  EXPECT_NEAR(size(back), 2.0f, 1e-5f);
  // Nothing more comes of it later.
  for (int i = 0; i < 5; ++i)
    PhEngine::instance().update();
  EXPECT_NEAR(size(back), 2.0f, 1e-5f);
}

TEST_F(PhModelComponentTest, AMaterialOfOnesOwnStaysWhenTheFileIsReadAgain) {
  PhNode3d *one = drop();
  PhNode3d *other = drop();
  const auto own = wornAt(one, "Base");
  ASSERT_TRUE(own);
  const auto slots =
      partOf(one)->materialSlots().getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(slots);
  ASSERT_EQ(slots->size(), 2u);
  for (const char *each : {"name", "label"}) // without one, it is made words
    EXPECT_EQ((*slots)[1].getAs<Members>()->at(each).toString(), "Metal");

  // As it is dropped on what is drawn.
  const auto gold = madeMaterial();
  auto &base = *rendererAt(one, "Base");
  ASSERT_EQ(PhModelComponent3d::madeBy(base), partOf(one));
  partOf(one)->setMaterials(partOf(one)->materialsWith(*gold, base, 0));
  EXPECT_EQ(partOf(one)->materials().getAs<Members>()->at("Metal").toString(),
            gold->id());
  EXPECT_EQ(wornAt(one, "Base"), gold);
  EXPECT_EQ(wornAt(one, "Base/Knob"), gold);
  EXPECT_NE(wornAt(one, "Arm"), gold);
  EXPECT_EQ(wornAt(other, "Base"), own);

  change(figure("Handle", "Metal"));
  ASSERT_TRUE(waitFor([&] { return has(one, "Base/Handle"); }));
  EXPECT_EQ(wornAt(one, "Base"), gold);
  EXPECT_EQ(wornAt(one, "Base/Handle"), gold);

  // Gone from the file, it says so, and is kept for when it is back.
  change(figure("Handle", "Steel"));
  ASSERT_TRUE(waitFor([&] { return wornAt(one, "Base") != gold; }));
  EXPECT_EQ(partOf(one)->status().severity, PhSeverity::Warning);
  change(figure("Handle", "Metal"));
  ASSERT_TRUE(waitFor([&] { return wornAt(one, "Base") == gold; }));
  EXPECT_EQ(partOf(one)->status().severity, PhSeverity::Ok);

  partOf(one)->setMaterials({});
  EXPECT_NE(wornAt(one, "Base"), gold);
  EXPECT_TRUE(wornAt(one, "Base"));
}

TEST_F(PhModelComponentTest, UnpackedItIsNodesAsAnyAndBackAgain) {
  PhNode3d *one = drop();
  PhCommandServer commands;
  auto unpack = std::make_unique<PhDetachPrefabCommand>(one);
  EXPECT_EQ(unpack->name(), "Unpack Model");
  commands.execute(std::move(unpack));
  EXPECT_FALSE(partOf(one));
  ASSERT_TRUE(has(one, "Base/Knob"));
  EXPECT_TRUE(phIsListed(*one->findByPath("Base/Knob")));
  EXPECT_EQ(PhScene3dArchive::saveNode(*one).find("children")->size(), 3u);
  // It stays as it is.
  change(figure("Handle", "Metal"));
  PhEngine::instance().update();
  EXPECT_TRUE(has(one, "Base/Knob"));

  commands.undo();
  ASSERT_TRUE(partOf(one));
  ASSERT_TRUE(waitFor([&] { return has(one, "Base/Handle"); }));
  EXPECT_FALSE(phIsListed(*one->findByPath("Base/Handle")));
  EXPECT_EQ(one->childCount(), 3u);
}

TEST_F(PhModelComponentTest, TakenOffItTakesWhatIsInItAlong) {
  PhNode3d *one = drop();
  one->createChild("Label");
  PhCommandServer commands;
  commands.execute(std::make_unique<PhRemoveComponentCommand>(
      one, one->getComponentIndex(partOf(one))));
  EXPECT_EQ(one->childCount(), 1u);
  commands.undo();
  EXPECT_EQ(one->childCount(), 4u);
  EXPECT_TRUE(has(one, "Base/Knob"));
}

TEST_F(PhModelComponentTest, WhatPlayingDidToItIsGoneOnceTheSceneStops) {
  PhNode3d *one = drop();
  const auto lean = [&] {
    PhNode3d *bone = one->findByPath("Bone0/Bone1");
    return bone ? std::abs(bone->transform().rotation().z()) : 0.0f;
  };
  ASSERT_TRUE(scenes->startScene(scene->id()));
  ASSERT_TRUE(waitFor([&] { return lean() > 0.05f; })); // it waves
  ASSERT_TRUE(scenes->stopScene(scene->id()));
  ASSERT_TRUE(waitFor([&] { return lean() < 1e-5f; }));
  EXPECT_EQ(one->childCount(), 3u);
  EXPECT_FALSE(phIsListed(*one->findByPath("Base")));
}

TEST_F(PhModelComponentTest, AModelOnOneNodeIsHiddenOnThatNode) {
  write(root / "Plate.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
  const auto made = assets->importAsset(PhFilePath::toUtf8(root / "Plate.obj"),
                                        PhFilePath::toUtf8(root / "assets"));
  ASSERT_TRUE(made.succeeded);
  auto node = dropped(made.path);
  ASSERT_TRUE(node);
  PhNode3d *one = scene->rootNode()->addChild(std::move(node));
  auto *mesh = one->getComponentInChildren<PhMeshComponent3d>();
  ASSERT_TRUE(mesh);
  if (mesh->node() == one) {
    EXPECT_FALSE(phIsListed(*mesh));
    EXPECT_EQ(PhScene3dArchive::saveNode(*one).find("components")->size(), 1u);
  }
  PhCommandServer commands;
  commands.execute(std::make_unique<PhDetachPrefabCommand>(one));
  EXPECT_TRUE(phIsListed(*mesh));
  EXPECT_TRUE(phIsListed(*mesh->node()));
  commands.undo();
  EXPECT_NE(phIsListed(*mesh), mesh->node() == one);
}

TEST_F(PhModelComponentTest, APrefabMayHaveOneInIt) {
  PhNode3d *one = drop();
  ASSERT_TRUE(PhSceneNodeArchive::savePrefab(*one, pathOf("Doll.prefab")));
  PhNode3d *use = scene->rootNode()->addChild(std::make_unique<PhNode3d>());
  ASSERT_TRUE(PhPrefabUse::place(*use, pathOf("Doll.prefab")));
  ASSERT_EQ(use->childCount(), 1u);
  PhNode3d *doll = use->children().front();
  ASSERT_TRUE(partOf(doll));
  ASSERT_TRUE(has(doll, "Base/Knob"));
  EXPECT_EQ(phPickedAs(doll->findByPath("Base/Knob")), use);
  change(figure("Handle", "Metal"));
  EXPECT_TRUE(waitFor([&] {
    return has(use->children().front(), "Base/Handle") &&
           has(one, "Base/Handle");
  }));
  // Detached from the prefab, the model is still one part.
  PhCommandServer commands;
  commands.execute(std::make_unique<PhDetachPrefabCommand>(use));
  doll = use->children().front();
  EXPECT_TRUE(phIsListed(*doll));
  EXPECT_FALSE(phIsListed(*doll->findByPath("Base")));
}

TEST_F(PhModelComponentTest, ACopyIsAUseOfItsOwn) {
  PhNode3d *one = drop();
  PhNode3d *copy = scene->rootNode()->addChild(
      PhScene3dArchive::instantiateNode(PhScene3dArchive::saveNode(*one)));
  ASSERT_TRUE(has(copy, "Base/Knob"));
  EXPECT_NE(copy->findByPath("Base")->id(), one->findByPath("Base")->id());
  EXPECT_EQ(copy->getComponentInChildren<PhSkinComponent3d>()->skeleton().get(),
            copy);
}

// --- Its parts, shown ------------------------------------------------------

TEST_F(PhModelComponentTest, ShownItsPartsAreNodesAPersonPicks) {
  PhNode3d *one = shown();
  PhNode3d *knob = one->findByPath("Base/Knob");
  EXPECT_TRUE(phIsListed(*knob));
  EXPECT_EQ(phPickedAs(knob), knob);
  EXPECT_EQ(PhModelComponent3d::of(*knob), partOf(one));
  EXPECT_EQ(PhModelComponent3d::of(*one), nullptr);
  // Looked at only, nothing of it is saved.
  EXPECT_FALSE(partOf(one)->isChanged());
  EXPECT_EQ(PhScene3dArchive::saveNode(*one).find("parts"), nullptr);
  EXPECT_EQ(PhScene3dArchive::saveNode(*one).find("children")->size(), 0u);

  partOf(one)->setShowParts(false);
  EXPECT_FALSE(phIsListed(*knob));
  EXPECT_EQ(phPickedAs(knob), one);
}

TEST_F(PhModelComponentTest, WhatIsAnotherOnAPartIsSavedAndNothingElse) {
  PhNode3d *one = shown();
  one->findByPath("Base/Knob")->transform().setPosition({7.0f, 0.0f, 0.0f});
  one->findByPath("Base")->setActive(false);
  rendererAt(one, "Arm")->setCastShadows(false);
  const auto gold = madeMaterial();
  rendererAt(one, "Base/Knob")->setMaterialAt(0, gold);
  EXPECT_TRUE(partOf(one)->isChanged());
  EXPECT_TRUE(partOf(one)->isChanged(one->findByPath("Base/Knob")));
  EXPECT_FALSE(partOf(one)->isChanged(one->findByPath("Bone0")));

  const PhArchive saved = PhScene3dArchive::saveNode(*one);
  const PhArchive *parts = saved.find("parts");
  ASSERT_TRUE(parts);
  EXPECT_EQ(parts->find("nodes"), nullptr);
  for (const PhArchive &each : parts->find("values")->elements())
    EXPECT_EQ(each.find("values")->size(), 1u) << each.value("at", "");
  EXPECT_EQ(parts->find("values")->size(), 4u);

  const auto expectIt = [&](PhNode3d *node) {
    ASSERT_TRUE(has(node, "Base/Knob"));
    EXPECT_FLOAT_EQ(position(node, "Base/Knob").x(), 7.0f);
    EXPECT_FALSE(node->findByPath("Base")->isActive());
    EXPECT_FALSE(rendererAt(node, "Arm")->castShadows());
    EXPECT_EQ(wornAt(node, "Base/Knob"), gold);
    EXPECT_NE(wornAt(node, "Base"), gold);
    EXPECT_EQ(position(node, "Bone0/Bone1"), PhVector3f(0, 1, 0));
  };
  // A copy has it too, and the prefab it is saved as.
  expectIt(
      scene->rootNode()->addChild(PhScene3dArchive::instantiateNode(saved)));
  ASSERT_TRUE(PhSceneNodeArchive::savePrefab(*one, pathOf("Doll.prefab")));
  PhNode3d *use = scene->rootNode()->addChild(std::make_unique<PhNode3d>());
  ASSERT_TRUE(PhPrefabUse::place(*use, pathOf("Doll.prefab")));
  expectIt(use->children().front());
  EXPECT_FALSE(phIsListed(*use->children().front()->findByPath("Base")));

  scene->rootNode()->takeChild(one);
  PhNode3d *back =
      scene->rootNode()->addChild(PhScene3dArchive::createNode(saved));
  expectIt(back);
  // Saved again it is the same.
  EXPECT_EQ(PhScene3dArchive::saveNode(*back), saved);
  // The file is another: what it did not touch stays.
  change(figure("Handle", "Metal"));
  ASSERT_TRUE(waitFor([&] { return has(back, "Base/Handle"); }));
  EXPECT_FALSE(back->findByPath("Base")->isActive());
  EXPECT_FALSE(rendererAt(back, "Arm")->castShadows());
}

TEST_F(PhModelComponentTest,
       WhatIsPutOnAPartFollowsItAndStaysThroughAReimport) {
  PhNode3d *one = shown();
  PhNode3d *hand = one->findByPath("Bone0/Bone1");
  PhNode3d *sword = hand->createChild("Sword");
  sword->transform().setPosition({0.0f, 0.5f, 0.0f});
  auto *light = put<PhLightComponent3d>(*hand);
  const PhRef<PhNode3d> held(hand);

  change(figure("Handle", "Metal"));
  ASSERT_TRUE(waitFor([&] { return has(one, "Base/Handle"); }));
  // The same things, on what is that bone now, which is known as before.
  EXPECT_EQ(one->findByPath("Bone0/Bone1/Sword"), sword);
  EXPECT_NE(held.get(), nullptr);
  EXPECT_EQ(held.get(), one->findByPath("Bone0/Bone1"));
  EXPECT_EQ(light->node(), held.get());
  EXPECT_FLOAT_EQ(sword->worldMatrix()(1, 3), 1.5f);

  const PhArchive saved = PhScene3dArchive::saveNode(*one);
  EXPECT_EQ(saved.find("children")->size(), 0u);
  EXPECT_EQ(saved.find("parts")->find("values"), nullptr);
  const std::string id = sword->id();
  scene->rootNode()->takeChild(one);
  PhNode3d *back =
      scene->rootNode()->addChild(PhScene3dArchive::createNode(saved));
  PhNode3d *again = back->findByPath("Bone0/Bone1/Sword");
  ASSERT_TRUE(again);
  EXPECT_EQ(again->id(), id);
  EXPECT_TRUE(
      back->findByPath("Bone0/Bone1")->getComponent<PhLightComponent3d>());
  // With its parts put away it is under the model itself.
  partOf(back)->setShowParts(false);
  EXPECT_TRUE(phIsListed(*again));
  EXPECT_EQ(describeSceneObject(*again).parentId, back->id());
  EXPECT_FALSE(phIsListed(*back->findByPath("Bone0")));
}

TEST_F(PhModelComponentTest, APartThatIsGoneIsToldOfAndWaitedFor) {
  PhNode3d *one = shown();
  PhNode3d *knob = one->findByPath("Base/Knob");
  knob->transform().setPosition({7.0f, 0.0f, 0.0f});
  PhNode3d *label = knob->createChild("Label");
  put<PhLightComponent3d>(*knob);

  change(figure("Handle", "Metal"));
  ASSERT_TRUE(waitFor([&] { return has(one, "Base/Handle"); }));
  const auto status = partOf(one)->status();
  EXPECT_EQ(status.severity, PhSeverity::Warning);
  EXPECT_NE(status.message.find("Base/Knob"), std::string::npos)
      << status.message;
  EXPECT_EQ(label->parent(), one); // there meanwhile
  EXPECT_FALSE(
      one->findByPath("Base/Handle")->getComponent<PhLightComponent3d>());

  // Also a scene saved meanwhile has it all.
  const PhArchive saved = PhScene3dArchive::saveNode(*one);
  EXPECT_EQ(saved.find("children")->size(), 0u);
  scene->rootNode()->takeChild(one);
  PhNode3d *back =
      scene->rootNode()->addChild(PhScene3dArchive::createNode(saved));
  EXPECT_EQ(partOf(back)->status().severity, PhSeverity::Warning);
  EXPECT_TRUE(has(back, "Label"));

  change(figure("Knob", "Metal"));
  ASSERT_TRUE(waitFor([&] { return has(back, "Base/Knob"); }));
  EXPECT_EQ(partOf(back)->status().severity, PhSeverity::Ok);
  EXPECT_FLOAT_EQ(position(back, "Base/Knob").x(), 7.0f);
  EXPECT_TRUE(has(back, "Base/Knob/Label"));
  EXPECT_FALSE(has(back, "Label"));
  EXPECT_TRUE(
      back->findByPath("Base/Knob")->getComponent<PhLightComponent3d>());
}

// What the panels read is described again only where something told that it is
// another.
TEST_F(PhModelComponentTest, ThePanelsSeeWhatItSaysOfItself) {
  PhNode3d *one = shown();
  one->findByPath("Base/Knob")->createChild("Label");
  PhModelComponent3d *part = partOf(one);
  PhSceneObjectDescriber describer;
  const auto shownOf = [&](const char *property) {
    const auto directory = describer.describe(*scene);
    const auto *entry = directory.findObject(part->id());
    if (!entry)
      return PhVariant();
    const auto value = entry->propertyValues.find(property);
    return value == entry->propertyValues.end() ? PhVariant() : value->second;
  };
  const auto severity = [&] {
    const auto said = shownOf("status").getAs<PhDiagnostic>();
    return said ? said->severity : PhSeverity::Error;
  };
  EXPECT_EQ(severity(), PhSeverity::Ok);

  change(figure("Handle", "Metal"));
  ASSERT_TRUE(waitFor([&] { return has(one, "Base/Handle"); }));
  EXPECT_EQ(severity(), PhSeverity::Warning);
  // What waited is deleted, which is told by the tree alone.
  one->takeChild(one->findByPath("Label"));
  scene->updateContent();
  EXPECT_EQ(severity(), PhSeverity::Ok);

  part->setModelScale(3.0f);
  EXPECT_EQ(shownOf("modelScale").toFloat(), 3.0f);
}

TEST_F(PhModelComponentTest, WhatPlayingDidToAPartIsNoEditOfIt) {
  PhNode3d *one = shown();
  one->findByPath("Base")->transform().setPosition({2.0f, 0.0f, 0.0f});
  const PhArchive before = PhScene3dArchive::saveNode(*one);
  const PhRef<PhNode3d> bone(one->findByPath("Bone0/Bone1"));
  const auto lean = [&] {
    return bone.get() ? std::abs(bone->transform().rotation().z()) : -1.0f;
  };
  ASSERT_TRUE(scenes->startScene(scene->id()));
  ASSERT_TRUE(waitFor([&] { return lean() > 0.05f; }));
  one->findByPath("Base")->transform().setPosition({9.0f, 0.0f, 0.0f});
  EXPECT_EQ(*PhScene3dArchive::saveNode(*one).find("parts"),
            *before.find("parts"));
  ASSERT_TRUE(scenes->stopScene(scene->id()));
  ASSERT_TRUE(waitFor([&] { return lean() >= 0.0f && lean() < 1e-5f; }));
  EXPECT_FLOAT_EQ(position(one, "Base").x(), 2.0f);
  EXPECT_EQ(PhScene3dArchive::saveNode(*one), before);
}

// Put away they are still there to a script and a remote tool.
TEST_F(PhModelComponentTest, WhatIsSetOnAPartThatIsPutAwayIsAnEditToo) {
  PhNode3d *one = drop();
  ASSERT_FALSE(partOf(one)->showParts());
  const PhArchive untouched = PhScene3dArchive::saveNode(*one);
  auto &commands = PhEngine::instance().getSubsystem<PhCommandServer>();
  const auto set = [&](PhObject *part, const char *property, PhVariant value,
                       PhCommandServer *server) {
    PhPropertyEditSession session;
    session.apply(server, part, property, std::move(value));
  };
  const auto at = [](float x) {
    return PhVariant(std::make_shared<PhVector3f>(x, 0.0f, 0.0f));
  };
  const auto playAndStop = [&] {
    ASSERT_TRUE(scenes->startScene(scene->id()));
    ASSERT_TRUE(waitFor([&] {
      return std::abs(
                 one->findByPath("Bone0/Bone1")->transform().rotation().z()) >
             0.05f;
    }));
    // This one is the play's.
    set(one->findByPath("Bone0"), "position", at(3.0f), &commands);
    ASSERT_TRUE(scenes->stopScene(scene->id()));
  };

  set(one->findByPath("Base/Knob"), "position", at(7.0f), &commands);
  EXPECT_TRUE(partOf(one)->isChanged(one->findByPath("Base/Knob")));
  const PhArchive saved = PhScene3dArchive::saveNode(*one);
  ASSERT_TRUE(saved.find("parts"));
  EXPECT_EQ(saved.find("parts")->find("values")->size(), 1u);
  playAndStop();
  EXPECT_FLOAT_EQ(position(one, "Base/Knob").x(), 7.0f);
  EXPECT_FLOAT_EQ(position(one, "Bone0").x(), 0.0f);
  EXPECT_FALSE(phIsListed(*one->findByPath("Base")));
  EXPECT_EQ(PhScene3dArchive::saveNode(*one), saved);

  // Taken back it is as the file has it, and made again it is an edit again.
  commands.undo(); // that of the play, which is gone
  commands.undo();
  EXPECT_FLOAT_EQ(position(one, "Base/Knob").x(), 3.0f);
  EXPECT_EQ(PhScene3dArchive::saveNode(*one), untouched);
  change(figure("Knob", "Metal"));
  commands.redo();
  EXPECT_EQ(PhScene3dArchive::saveNode(*one), saved);
  commands.undo();

  // In a gesture, and with nothing that remembers it.
  PhPropertyEditSession gesture;
  gesture.begin();
  gesture.apply(&commands, one->findByPath("Base"), "position", at(4.0f));
  gesture.apply(&commands, one->findByPath("Base"), "position", at(5.0f));
  gesture.end(&commands);
  PhNode3d *two = drop();
  set(rendererAt(two, "Arm"), "castShadows", PhVariant(false), nullptr);
  playAndStop();
  EXPECT_FLOAT_EQ(position(one, "Base").x(), 5.0f);
  EXPECT_FALSE(rendererAt(two, "Arm")->castShadows());

  PhNode3d *three = drop();
  commands.execute(std::make_unique<PhSetExpressionCommand>(
      three->findByPath("Base"), "position.x", "1 + 1"));
  EXPECT_TRUE(partOf(three)->isChanged(three->findByPath("Base")));
}

TEST_F(PhModelComponentTest, APartIsNeitherNamedNorMovedNorTakenAway) {
  PhNode3d *one = shown();
  PhNode3d *base = one->findByPath("Base");
  PhNode3d *knob = one->findByPath("Base/Knob");
  EXPECT_TRUE(base->isPropertyLocked("name"));
  EXPECT_FALSE(base->isPropertyLocked("active"));
  PhCommandServer commands;
  commands.execute(std::make_unique<PhDeleteNodeCommand>(knob));
  commands.execute(std::make_unique<PhMoveNodeCommand>(knob, one, 0));
  const std::vector<std::string> ids{knob->id()};
  EXPECT_EQ(phDeleteSceneObjects(*scene, &commands, ids), 0u);
  PhNode3d *drawn = rendererAt(one, "Base")->node();
  const size_t count = drawn->componentCount();
  for (size_t i = 0; i < count; ++i)
    commands.execute(std::make_unique<PhRemoveComponentCommand>(drawn, i));
  EXPECT_EQ(one->findByPath("Base/Knob"), knob);
  EXPECT_EQ(drawn->componentCount(), count);
  // What a person puts beside them comes after them.
  auto label = std::make_unique<PhNode3d>();
  label->setName("Bone0");
  scene->rootNode()->addChild(std::move(label));
  PhNode3d *mine = scene->rootNode()->children().back();
  commands.execute(std::make_unique<PhMoveNodeCommand>(mine, one, 0));
  EXPECT_EQ(one->children().back(), mine);
  EXPECT_NE(one->findByPath("Bone0"), mine);
}

TEST_F(PhModelComponentTest, ACopyOfAPartIsANodeAsAny) {
  PhNode3d *one = shown();
  PhCommandServer commands;
  const std::vector<std::string> ids{one->findByPath("Base")->id()};
  const std::string text = phCopySceneObjects(*scene, ids);
  const auto made = phPasteSceneObjects(*scene, &commands, text, {});
  ASSERT_EQ(made.size(), 1u);
  PhNode3d *copy = scene->rootNode()->children().back();
  ASSERT_EQ(copy->id(), made[0]);
  EXPECT_FALSE(copy->hasFlag(PhNodeFlag::OfModel));
  EXPECT_FALSE(copy->hasFlag(PhNodeFlag::NotSerializable));
  ASSERT_TRUE(has(copy, "Knob"));
  EXPECT_FALSE(copy->findByPath("Knob")->hasFlag(PhNodeFlag::OfModel));
  EXPECT_TRUE(copy->getComponentInChildren<PhMeshRendererComponent3d>());
  EXPECT_EQ(PhScene3dArchive::saveNode(*copy).find("children")->size(),
            one->findByPath("Base")->childCount());
}

TEST_F(PhModelComponentTest, ACopysReferencesAreToItsOwnParts) {
  PhNode3d *one = shown();
  // On the model's own skin's node: what the reference is to is remapped.
  PhNode3d *label = one->createChild("Label");
  auto *skin = put<PhSkinComponent3d>(*label);
  skin->setSkeleton(PhRef<PhNode3d>(one->findByPath("Bone0")));
  PhCommandServer commands;
  const std::vector<std::string> ids{one->id()};
  const auto made = phDuplicateSceneObjects(*scene, &commands, ids);
  ASSERT_EQ(made.size(), 1u);
  PhNode3d *copy = scene->rootNode()->children().back();
  ASSERT_TRUE(has(copy, "Label"));
  EXPECT_EQ(copy->findByPath("Label")
                ->getComponent<PhSkinComponent3d>()
                ->skeleton()
                .get(),
            copy->findByPath("Bone0"));
}

TEST_F(PhModelComponentTest, MadeAsTheFileHasItAndBack) {
  PhNode3d *one = shown();
  const auto x = [&](const char *part) { return position(one, part).x(); };
  one->findByPath("Base")->transform().setPosition({2.0f, 0.0f, 0.0f});
  one->findByPath("Base/Knob")->transform().setPosition({7.0f, 0.0f, 0.0f});
  one->findByPath("Base/Knob")->createChild("Label");
  PhCommandServer commands;
  commands.execute(
      std::make_unique<PhResetModelPartsCommand>(one->findByPath("Base/Knob")));
  EXPECT_FLOAT_EQ(x("Base/Knob"), 3.0f);
  EXPECT_FLOAT_EQ(x("Base"), 2.0f);
  EXPECT_TRUE(has(one, "Base/Knob/Label"));
  commands.execute(std::make_unique<PhResetModelPartsCommand>(one));
  EXPECT_FLOAT_EQ(x("Base"), 0.0f);
  EXPECT_FALSE(partOf(one)->isChanged());
  commands.undo();
  EXPECT_FLOAT_EQ(x("Base"), 2.0f);
  EXPECT_FLOAT_EQ(x("Base/Knob"), 3.0f);
  commands.undo();
  EXPECT_FLOAT_EQ(x("Base/Knob"), 7.0f);
  EXPECT_TRUE(has(one, "Base/Knob/Label"));
}

TEST_F(PhModelComponentTest, UndoStillKnowsAPartAfterAReimport) {
  PhNode3d *one = shown();
  PhCommandServer commands;
  commands.execute(std::make_unique<PhSetPropertyCommand>(
      one->findByPath("Base"), "active", PhVariant(false)));
  EXPECT_FALSE(one->findByPath("Base")->isActive());
  change(figure("Handle", "Metal"));
  ASSERT_TRUE(waitFor([&] { return has(one, "Base/Handle"); }));
  EXPECT_FALSE(one->findByPath("Base")->isActive());
  commands.undo();
  EXPECT_TRUE(one->findByPath("Base")->isActive());
  EXPECT_FALSE(partOf(one)->isChanged());
}

TEST_F(PhModelComponentTest, AMeshSetToNoneStaysNone) {
  PhNode3d *one = shown();
  const auto meshOf = [&] {
    return one->findByPath("Base")->getComponentInChildren<PhMeshComponent3d>();
  };
  ASSERT_TRUE(meshOf()->mesh().shared());
  meshOf()->setMesh({});
  change(figure("Handle", "Metal"));
  ASSERT_TRUE(waitFor([&] { return has(one, "Base/Handle"); }));
  EXPECT_FALSE(meshOf()->mesh().shared());
}

TEST_F(PhModelComponentTest, UnpackedItKeepsWhatWasMadeOfIt) {
  PhNode3d *one = shown();
  one->findByPath("Base")->transform().setPosition({2.0f, 0.0f, 0.0f});
  one->findByPath("Bone0/Bone1")->createChild("Sword");
  PhCommandServer commands;
  commands.execute(std::make_unique<PhDetachPrefabCommand>(one));
  EXPECT_FALSE(partOf(one));
  EXPECT_FLOAT_EQ(position(one, "Base").x(), 2.0f);
  const PhArchive saved = PhScene3dArchive::saveNode(*one);
  EXPECT_EQ(saved.find("parts"), nullptr);
  EXPECT_EQ(saved.find("children")->size(), 3u);
  commands.undo();
  ASSERT_TRUE(partOf(one));
  EXPECT_TRUE(phIsListed(*one->findByPath("Base")));
  EXPECT_FLOAT_EQ(position(one, "Base").x(), 2.0f);
  EXPECT_TRUE(partOf(one)->isChanged(one->findByPath("Base")));
  EXPECT_TRUE(has(one, "Bone0/Bone1/Sword"));
}

TEST_F(PhModelComponentTest, TakenOffAndPutBackItHasAllThatWasOnIt) {
  PhNode3d *one = shown();
  one->findByPath("Base")->transform().setPosition({2.0f, 0.0f, 0.0f});
  one->findByPath("Bone0/Bone1")->createChild("Sword");
  PhCommandServer commands;
  commands.execute(std::make_unique<PhRemoveComponentCommand>(
      one, one->getComponentIndex(partOf(one))));
  EXPECT_FALSE(has(one, "Base"));
  EXPECT_TRUE(has(one, "Sword")); // a person's own stays
  commands.undo();
  ASSERT_TRUE(has(one, "Base"));
  EXPECT_FLOAT_EQ(position(one, "Base").x(), 2.0f);
  EXPECT_TRUE(has(one, "Bone0/Bone1/Sword"));
}

} // namespace