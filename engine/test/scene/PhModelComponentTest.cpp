// An imported model used as one part: what is in it is as its asset has it, and
// follows that.

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "command/PhCommandServer.hpp"
#include "command/component/PhDetachPrefabCommand.hpp"
#include "command/component/PhRemoveComponentCommand.hpp"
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
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhModelComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/PhDropServer.hpp"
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

} // namespace
