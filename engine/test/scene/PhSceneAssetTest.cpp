#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhActivity.hpp>
#include <core/PhFrameRate.hpp>
#include <core/PhImage.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhRegistrationBlock.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/3d/PhPhysicsMaterialResource.hpp>
#include <resource/3d/PhPhysicsSettingsResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/PhLaunchSettings.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <serialization/PhAbsentValues.hpp>
#include <serialization/PhArchiveFile.hpp>
#include <settings/PhSettingsServer.hpp>
#include <PhProject.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// A scene saved in an asset is opened, named and saved by the engine. Its name
// is its file's, so it lives in one place and a rename cannot leave a stale
// copy behind.
namespace {

namespace fs = std::filesystem;

class PhSceneAssetTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::instance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    assets = PhEngine::instance().findSubsystem<PhAssetServer>();
    scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    ASSERT_NE(assets, nullptr);
    ASSERT_NE(scenes, nullptr);
    oldAssetsRoot = PhFilePath::assetsRoot();
    // One per test: ctest runs each in a process of its own, side by side.
    root = fs::temp_directory_path() /
           (std::string("PhSceneAssetTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    PhFilePath::setAssetsRoot(root / "assets");
  }

  void TearDown() override {
    PhFilePath::setAssetsRoot(oldAssetsRoot);
    fs::remove_all(root);
  }

  std::string sceneName(const std::string &sceneId) const {
    std::string name;
    scenes->findRuntimeForSceneId(sceneId)->runTaskSync(
        [&](PhScene &scene) { name = scene.name(); });
    return name;
  }

  static std::string read(const fs::path &path) {
    PhFile file(PhFilePath::toUtf8(path));
    return file.open(PhFile::ReadOnly | PhFile::Text) ? file.readAll()
                                                      : std::string{};
  }

  PhAssetServer *assets = nullptr;
  PhSceneServer *scenes = nullptr;
  fs::path root;
  fs::path oldAssetsRoot;
};

} // namespace

namespace {

class AbsentPluginSettings : public PhPhysicsSettingsResource {
public:
  int iterations = 0;
  double margin = 0.5; // not in the file
};

} // namespace

// An open asset gets what it has of a plugin turned on back, as an open scene
// does, and does not need saving for it.
TEST_F(PhSceneAssetTest, APluginTurnedOnGivesOpenAssetsTheirValuesBack) {
  auto &resources = PhEngine::instance().getSubsystem<PhResourceServer>();
  std::vector<std::shared_ptr<PhPhysicsMaterialResource>> materials;
  std::vector<std::string> paths;
  for (const char *name : {"Ice", "Rubber"}) {
    const std::string path = std::string("assets://") + name + ".asset";
    ASSERT_TRUE(assets->createAsset("PhysicsMaterialResource", path));
    const PhAsset asset = assets->assetByPath(path);
    const std::string file = PhAssetServer::resolveSource(asset);
    PhArchive saved = PhReflectionArchive::save(
        std::make_unique<PhPhysicsMaterialResource>().get(),
        PhTypeRegistry::getType<PhPhysicsMaterialResource>());
    saved["settings"] = PhArchive::object(
        {{"__type", "PhAbsentPluginSettings"}, {"iterations", 42}});
    ASSERT_TRUE(PhArchiveFile::write(file, saved, PhArchive::Format::TOML));
    resources.destroy(asset.id);
    materials.push_back(std::dynamic_pointer_cast<PhPhysicsMaterialResource>(
        assets->openAsset(path)));
    ASSERT_NE(materials.back(), nullptr);
    ASSERT_NE(PhAbsentValues::find(*materials.back(), "settings"), nullptr);
    ASSERT_FALSE(assets->isAssetModified(path));
    paths.push_back(path);
  }
  materials[1]->setFriction(0.9f);
  ASSERT_TRUE(assets->isAssetModified(paths[1]));

  {
    PhRegistrationBlock::Scope scope("AbsentPlugin");
    const PhRegistrationBlock registration([] {
      PhType<AbsentPluginSettings>("PhAbsentPluginSettings")
          .constructor<>()
          .base<PhPhysicsSettingsResource>()
          .property("iterations", &AbsentPluginSettings::iterations)
          .property("margin", &AbsentPluginSettings::margin);
    });
    ASSERT_EQ(PhRegistrationBlock::run("AbsentPlugin"), "");
  }
  PhPluginsChangedEvent event;
  event.started = {"AbsentPlugin"};
  PhEngine::instance().getSubsystem<PhPluginServer>().changed().notify(event);

  for (const auto &material : materials) {
    const auto *settings =
        dynamic_cast<AbsentPluginSettings *>(material->settings().get());
    ASSERT_NE(settings, nullptr);
    EXPECT_EQ(settings->iterations, 42);
  }
  EXPECT_FALSE(assets->isAssetModified(paths[0])) << "nobody edited it";
  EXPECT_TRUE(assets->isAssetModified(paths[1])) << "its friction was";

  // Its objects go before the type they are made of.
  materials.clear();
  for (const auto &path : paths) {
    resources.destroy(assets->assetByPath(path).id);
    assets->unloadAsset(path);
  }
  PhRegistrationBlock::withdraw("AbsentPlugin");
}

TEST_F(PhSceneAssetTest, ASceneIsNamedByItsFileAndDoesNotStoreTheName) {
  const fs::path assetPath = root / "assets" / "Stage.asset";
  const std::string path = PhFilePath::toUtf8(assetPath);
  ASSERT_TRUE(assets->createAsset("Scene3d", path));

  const std::string sceneId = scenes->openSceneAsset(path);
  ASSERT_FALSE(sceneId.empty());
  EXPECT_EQ(scenes->openSceneAsset(path), sceneId) << "opened twice";
  EXPECT_EQ(sceneName(sceneId), "Stage");

  ASSERT_TRUE(scenes->saveSceneAsset(path));
  const std::string saved = read(root / "assets" / "Stage.scene");
  ASSERT_FALSE(saved.empty());
  EXPECT_EQ(saved.find("Stage"), std::string::npos)
      << "the file repeats the name it is named by:\n"
      << saved;

  ASSERT_TRUE(assets->renameAsset(path, "Show"));
  const std::string renamed =
      PhFilePath::toUtf8(root / "assets" / "Show.asset");
  EXPECT_EQ(scenes->getSceneId(renamed), sceneId);
  EXPECT_EQ(sceneName(sceneId), "Show");

  // Opened again from the renamed file, it is still called what the file is.
  ASSERT_TRUE(scenes->unregisterScene(renamed));
  const std::string reopened = scenes->openSceneAsset(renamed);
  ASSERT_FALSE(reopened.empty());
  EXPECT_EQ(sceneName(reopened), "Show");
  scenes->unregisterScene(renamed);
}

// However the asset moved -- a script or a remote tool, not only the asset
// browser -- the open scene goes with it, and the old path is free: a new
// asset made there is a scene of its own.
TEST_F(PhSceneAssetTest, AnOpenSceneFollowsItsAssetAndFreesTheOldPath) {
  const std::string main = PhFilePath::toUtf8(root / "assets" / "Main.asset");
  ASSERT_TRUE(assets->createAsset("Scene3d", main));
  const std::string stageId = scenes->openSceneAsset(main);
  ASSERT_FALSE(stageId.empty());

  ASSERT_TRUE(assets->renameAsset("assets://Main.asset", "Stage"));
  const std::string stage = PhFilePath::toUtf8(root / "assets" / "Stage.asset");
  EXPECT_EQ(scenes->getSceneId(stage), stageId);
  EXPECT_EQ(sceneName(stageId), "Stage");
  EXPECT_TRUE(scenes->getSceneId(main).empty()) << "still answers there";

  ASSERT_TRUE(assets->createAsset("SceneComposite", main));
  const std::string compositeId = scenes->openSceneAsset(main);
  ASSERT_FALSE(compositeId.empty());
  EXPECT_NE(compositeId, stageId) << "the new asset opened as the old scene";

  // A folder takes the scenes in it along, renamed and moved.
  ASSERT_TRUE(
      assets->createFolder(PhFilePath::toUtf8(root / "assets"), "Show"));
  ASSERT_FALSE(assets->move(stage, PhFilePath::toUtf8(root / "assets" / "Show"))
                   .empty());
  const std::string moved =
      PhFilePath::toUtf8(root / "assets" / "Show" / "Stage.asset");
  EXPECT_EQ(scenes->getSceneId(moved), stageId);
  ASSERT_TRUE(assets->renameFolder(PhFilePath::toUtf8(root / "assets" / "Show"),
                                   "Night"));
  EXPECT_EQ(scenes->getSceneId(
                PhFilePath::toUtf8(root / "assets" / "Night" / "Stage.asset")),
            stageId);
  EXPECT_TRUE(scenes->getSceneId(moved).empty());

  scenes->unregisterScene(main);
  scenes->unregisterScene(
      PhFilePath::toUtf8(root / "assets" / "Night" / "Stage.asset"));
}

// The editor opens a scene by its absolute path; a remote tool names it
// assets://. Both are the same scene, as they are the same asset.
TEST_F(PhSceneAssetTest, AnyPathToTheAssetFindsItsOpenScene) {
  const std::string path = PhFilePath::toUtf8(root / "assets" / "Stage.asset");
  ASSERT_TRUE(assets->createAsset("Scene3d", path));
  const size_t before = scenes->sceneCount();
  const std::string sceneId = scenes->openSceneAsset(path);
  ASSERT_FALSE(sceneId.empty());

  const std::string virtualPath = "assets://Stage.asset";
  const std::string untidyPath =
      PhFilePath::toUtf8(root / "assets" / "." / "Stage.asset");
  for (const std::string &other : {virtualPath, untidyPath}) {
    EXPECT_EQ(scenes->getSceneId(other), sceneId) << other;
    EXPECT_EQ(scenes->openSceneAsset(other), sceneId)
        << other << " opened a second copy";
    EXPECT_TRUE(scenes->saveSceneAsset(other)) << other;
  }
  EXPECT_EQ(scenes->sceneCount(), before + 1);
  EXPECT_FALSE(read(root / "assets" / "Stage.scene").empty());

  EXPECT_TRUE(scenes->getSceneId("assets://Other.asset").empty());
  EXPECT_FALSE(scenes->saveSceneAsset("assets://Other.asset"));
  EXPECT_TRUE(scenes->unregisterScene(virtualPath));
  EXPECT_TRUE(scenes->getSceneId(path).empty());
}

TEST_F(PhSceneAssetTest, AnAssetThatIsNotASceneOpensNothing) {
  const fs::path assetPath = root / "assets" / "Notes.asset";
  const std::string path = PhFilePath::toUtf8(assetPath);
  ASSERT_TRUE(assets->createAsset("TextResource", path, ".txt"));
  EXPECT_TRUE(scenes->openSceneAsset(path).empty());
}

// The round trip each platform makes before a release: a project is created and
// opened, a scene of every kind is made, saved, closed and opened again, and
// the project is saved -- every file saying which format it was written in.
TEST_F(PhSceneAssetTest, AProjectAndEveryKindOfSceneRoundTrip) {
  auto &engine = PhEngine::instance();
  const std::string project = PhFilePath::toUtf8(root / "phantom.toml");
  ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Smoke"));
  ASSERT_NE(engine.openProject(project), nullptr);
  EXPECT_EQ(engine.project()->name(), "Smoke");

  // Whatever the format (a graph scene is TOML, the others YAML).
  const auto versioned = [](const fs::path &path) {
    return read(path).find(PhArchiveFile::VersionKey) != std::string::npos;
  };

  for (const auto &[type, kind] :
       {std::pair{"Scene3d", PhScene::SceneType::Scene3D},
        std::pair{"SceneComposite", PhScene::SceneType::SceneComposite},
        std::pair{"Scene2d", PhScene::SceneType::Scene2D},
        std::pair{"GraphScene", PhScene::SceneType::SceneGraph}}) {
    const fs::path asset = root / "assets" / (std::string(type) + ".asset");
    const std::string path = PhFilePath::toUtf8(asset);
    ASSERT_TRUE(assets->createAsset(type, path)) << type;
    // The new file is its type's own, readable before anything has saved it.
    auto fresh = std::static_pointer_cast<PhScene>(
        PhTypeRegistry::findType(type)->create().objectRef());
    EXPECT_TRUE(fresh->loadFromFile(
        PhFilePath::toUtf8(fs::path(asset).replace_extension(".scene"))))
        << type;

    const std::string opened = scenes->openSceneAsset(path);
    ASSERT_FALSE(opened.empty()) << type;
    EXPECT_EQ(scenes->findSceneTypeForId(opened), kind) << type;
    // A new scene opens stopped: nobody pressed play.
    EXPECT_FALSE(fresh->autoStart()) << type;
    EXPECT_FALSE(
        scenes->findRuntimeForSceneId(opened)->lifecycleSnapshot().autoStart)
        << type;
    ASSERT_TRUE(scenes->saveSceneAsset(path)) << type;
    ASSERT_TRUE(scenes->unregisterScene(path)) << type;

    const std::string reopened = scenes->openSceneAsset(path);
    ASSERT_FALSE(reopened.empty()) << type;
    EXPECT_EQ(scenes->findSceneTypeForId(reopened), kind) << type;
    EXPECT_EQ(sceneName(reopened), type);
    scenes->unregisterScene(path);

    EXPECT_TRUE(versioned(asset)) << type;
    EXPECT_TRUE(versioned(fs::path(asset).replace_extension(".scene"))) << type;
  }

  ASSERT_TRUE(engine.project()->save());
  EXPECT_TRUE(versioned(root / "phantom.toml"));
  ASSERT_NE(engine.openProject(project), nullptr);
  EXPECT_EQ(engine.project()->name(), "Smoke");
}

// Whether a scene is unsaved is asked of the scene -- would saving it write
// anything else? -- not of what was done to it. Opening one is not an edit,
// whatever its type settles on as it loads; an edit put back is no edit.
TEST_F(PhSceneAssetTest, ASceneIsUnsavedOnlyWhileItHoldsWhatItsFileDoesNot) {
  for (const char *type : {"Scene3d", "SceneComposite", "GraphScene"}) {
    const std::string path =
        PhFilePath::toUtf8(root / "assets" / (std::string(type) + ".asset"));
    ASSERT_TRUE(assets->createAsset(type, path)) << type;
    const std::string sceneId = scenes->openSceneAsset(path);
    ASSERT_FALSE(sceneId.empty()) << type;
    auto runtime = scenes->findRuntimeForSceneId(sceneId);
    EXPECT_FALSE(scenes->isSceneModified(path)) << type << ": just opened";

    const auto setFrameRate = [&](PhFrameRate rate) {
      runtime->runTaskSync(
          [rate](PhScene &scene) { scene.setFrameRate(rate); });
    };
    PhFrameRate original = PhFrameRate::Fps_60;
    runtime->runTaskSync([&](PhScene &scene) { original = scene.frameRate(); });
    ASSERT_NE(original, PhFrameRate::Fps_30) << type;
    setFrameRate(PhFrameRate::Fps_30);
    EXPECT_TRUE(scenes->isSceneModified(path)) << type;
    EXPECT_EQ(scenes->modifiedScenes(), std::vector<std::string>{path}) << type;
    EXPECT_TRUE(scenes->sceneInfos().front().modified) << type;

    setFrameRate(original);
    EXPECT_FALSE(scenes->isSceneModified(path)) << type << ": put back";

    setFrameRate(PhFrameRate::Fps_30);
    ASSERT_TRUE(scenes->saveSceneAsset(path)) << type;
    EXPECT_FALSE(scenes->isSceneModified(path)) << type << ": saved";

    // Read back, it is what was written.
    ASSERT_TRUE(scenes->unregisterScene(path)) << type;
    ASSERT_FALSE(scenes->openSceneAsset(path).empty()) << type;
    EXPECT_FALSE(scenes->isSceneModified(path)) << type << ": reopened";
    scenes->unregisterScene(path);
  }
}

// A node made and deleted again leaves the scene as its file has it.
TEST_F(PhSceneAssetTest, ANodeAddedAndRemovedLeavesTheSceneSaved) {
  const std::string path = PhFilePath::toUtf8(root / "assets" / "Stage.asset");
  ASSERT_TRUE(assets->createAsset("Scene3d", path));
  const std::string sceneId = scenes->openSceneAsset(path);
  auto runtime = scenes->findRuntimeForSceneId(sceneId);
  ASSERT_NE(runtime, nullptr);

  PhNode3d *node = nullptr;
  runtime->runTaskSync([&](PhScene &scene) {
    node = static_cast<PhScene3d &>(scene).createNode("Prop");
  });
  EXPECT_TRUE(scenes->isSceneModified(path));
  runtime->runTaskSync([&](PhScene &scene) {
    auto *root3d = static_cast<PhScene3d &>(scene).rootNode();
    root3d->takeChild(node);
  });
  EXPECT_FALSE(scenes->isSceneModified(path));
  scenes->unregisterScene(path);
}

// Whoever shows it is told, without asking: the runtime looks again after a
// step that may have changed the scene.
TEST_F(PhSceneAssetTest, WhoeverListensIsToldWhenASceneComesToNeedSaving) {
  const std::string path = PhFilePath::toUtf8(root / "assets" / "Stage.asset");
  ASSERT_TRUE(assets->createAsset("Scene3d", path));
  const std::string sceneId = scenes->openSceneAsset(path);
  auto runtime = scenes->findRuntimeForSceneId(sceneId);
  ASSERT_NE(runtime, nullptr);

  std::mutex mutex;
  std::vector<std::pair<std::string, bool>> told;
  const auto listener =
      scenes->modifiedChanged().connect([&](const PhSceneModifiedEvent &event) {
        std::lock_guard lock(mutex);
        told.emplace_back(event.assetPath, event.modified);
      });
  const auto waitFor = [&](size_t count) {
    const auto until =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < until) {
      runtime->update();
      {
        std::lock_guard lock(mutex);
        if (told.size() >= count)
          return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
  };

  PhFrameRate original = PhFrameRate::Fps_60;
  runtime->runTaskSync([&](PhScene &scene) {
    original = scene.frameRate();
    scene.setFrameRate(original == PhFrameRate::Fps_30 ? PhFrameRate::Fps_24
                                                       : PhFrameRate::Fps_30);
  });
  ASSERT_TRUE(waitFor(1));
  runtime->runTaskSync([&](PhScene &scene) { scene.setFrameRate(original); });
  ASSERT_TRUE(waitFor(2));
  scenes->modifiedChanged().disconnect(listener);
  EXPECT_EQ(told, (std::vector<std::pair<std::string, bool>>{{path, true},
                                                             {path, false}}));
  scenes->unregisterScene(path);
}

// Says how often it was written to be compared with its file.
class WrittenScene : public PhScene3d {
public:
  PhArchive saveArchive() const override {
    ++written;
    return PhScene3d::saveArchive();
  }
  std::shared_ptr<PhResource> editedResource() const override { return edited; }

  std::shared_ptr<PhResource> edited;
  mutable std::atomic<int> written{0};
};

class PhSceneWrittenTest : public PhSceneAssetTest {
protected:
  void SetUp() override {
    PhSceneAssetTest::SetUp();
    scene = std::make_shared<WrittenScene>();
    ASSERT_TRUE(scenes->registerScene("Stage", scene));
    runtime = scenes->findRuntimeForSceneId(scenes->getSceneId("Stage"));
    ASSERT_NE(runtime, nullptr);
    runtime->runTaskSync([&](PhScene &) {
      node = scene->createNode("Prop");
      runtime->markSaved();
    });
    listen();
    step(std::chrono::milliseconds(400));
    scene->written = 0;
  }

  void TearDown() override {
    scenes->modifiedChanged().disconnect(listener);
    scenes->unregisterScene("Stage");
    runtime.reset();
    scene.reset();
    PhSceneAssetTest::TearDown();
  }

  void listen() {
    listener = scenes->modifiedChanged().connect(
        [this](const PhSceneModifiedEvent &event) {
          told.push_back(event.modified);
        });
  }

  void turnTo(float angle) {
    runtime->runTaskSync([&](PhScene &) {
      node->setEulerAngles(PhVector3f(angle, 0.0f, 0.0f));
    });
  }

  void step(std::chrono::milliseconds length,
            const std::function<void()> &before = {}) {
    const auto until = std::chrono::steady_clock::now() + length;
    while (std::chrono::steady_clock::now() < until) {
      if (before)
        before();
      runtime->update();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  std::shared_ptr<WrittenScene> scene;
  std::shared_ptr<PhSceneRuntime> runtime;
  PhNode3d *node = nullptr;
  uint64_t listener = 0;
  std::vector<bool> told; // on this thread, which steps the scene
};

// Writing a whole big scene takes longer than a picture may: it waits for the
// hand that drags something, or looks around, to rest, and is done once then.
TEST_F(PhSceneWrittenTest, ASceneIsWrittenOnceTheHandRests) {
  float angle = 0.0f;
  step(std::chrono::milliseconds(500), [&] { turnTo(angle += 1.0f); });
  EXPECT_EQ(scene->written, 0);
  EXPECT_TRUE(told.empty());
  step(std::chrono::milliseconds(800));
  EXPECT_EQ(scene->written, 1);
  EXPECT_EQ(told, std::vector<bool>{true});
}

// What never rests is looked at now and then: a tool that sends a value in
// every frame does not keep the mark away.
TEST_F(PhSceneWrittenTest, ASceneThatNeverRestsIsWrittenNowAndThen) {
  float angle = 0.0f;
  step(std::chrono::milliseconds(2500), [&] { turnTo(angle += 1.0f); });
  EXPECT_GE(scene->written, 1);
  EXPECT_LE(scene->written, 3);
  EXPECT_EQ(told, std::vector<bool>{true});
}

// Stopping puts back what a play changed, so the play is no time to ask.
TEST_F(PhSceneWrittenTest, APlayIsLookedAtOnceItHasStopped) {
  runtime->start();
  float angle = 0.0f;
  step(std::chrono::milliseconds(700), [&] { turnTo(angle += 1.0f); });
  step(std::chrono::milliseconds(700));
  EXPECT_EQ(scene->written, 0);
  runtime->stop();
  step(std::chrono::milliseconds(800));
  EXPECT_EQ(scene->written, 1);
  EXPECT_TRUE(told.empty()) << "put back";
}

// Nobody shows it where a show runs. Whoever asks is answered.
TEST_F(PhSceneWrittenTest, ASceneIsNotWrittenForNobody) {
  scenes->modifiedChanged().disconnect(listener);
  turnTo(1.0f);
  step(std::chrono::milliseconds(700));
  EXPECT_EQ(scene->written, 0);
  EXPECT_TRUE(scenes->isSceneModified("Stage"));

  // One who comes to listen is told of what was done before.
  turnTo(0.0f);
  listen();
  step(std::chrono::milliseconds(700));
  EXPECT_EQ(told, std::vector<bool>{false});
}

// One open on an asset hands it what it holds as it is edited: what uses the
// asset follows, whoever listens, and not only once the hand rests.
TEST_F(PhSceneWrittenTest, WhatIsEditedAsASceneFollowsAsItIsEdited) {
  scenes->modifiedChanged().disconnect(listener);
  scene->edited = std::make_shared<PhPhysicsMaterialResource>();
  float angle = 0.0f;
  step(std::chrono::milliseconds(900), [&] { turnTo(angle += 1.0f); });
  EXPECT_GE(scene->written, 2);
}

// What the project opens at launch is run as a show runs: on a thread of its
// own, and playing if it was saved playing. A scene that does not open is
// left out, not fatal.
TEST_F(PhSceneAssetTest, TheLaunchScenesRunAsTheyWereSaved) {
  auto &engine = PhEngine::instance();
  const std::string project = PhFilePath::toUtf8(root / "phantom.toml");
  ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Show"));
  ASSERT_NE(engine.openProject(project), nullptr);

  const auto make = [&](const std::string &name, bool playing) {
    const std::string path =
        PhFilePath::toUtf8(root / "assets" / (name + ".asset"));
    EXPECT_TRUE(assets->createAsset("GraphScene", path));
    const std::string id = scenes->openSceneAsset(path);
    if (playing)
      scenes->findRuntimeForSceneId(id)->start();
    EXPECT_TRUE(scenes->saveSceneAsset(path));
    EXPECT_TRUE(scenes->unregisterScene(path));
    return path;
  };
  const std::string show = make("Show", true);
  const std::string spare = make("Spare", false);

  auto *launch = PhSettingsServer::section<PhLaunchSettings>();
  ASSERT_NE(launch, nullptr);
  EXPECT_EQ(launch->sceneOptions(),
            "assets://Show.asset\tShow\nassets://Spare.asset\tSpare");
  launch->scenes = {"assets://Show.asset", "assets://Spare.asset",
                    "assets://Missing.asset"};
  EXPECT_EQ(scenes->runLaunchScenes(), 2u);

  const auto running = scenes->findRuntimeForSceneId(scenes->getSceneId(show));
  ASSERT_TRUE(running);
  EXPECT_EQ(running->isThreaded(), scenes->threadsScenes());
  EXPECT_EQ(running->lifecycleSnapshot().sceneState,
            PhScene::SceneState::Running);
  const auto stopped = scenes->findRuntimeForSceneId(scenes->getSceneId(spare));
  ASSERT_TRUE(stopped);
  EXPECT_EQ(stopped->lifecycleSnapshot().sceneState,
            PhScene::SceneState::Stopped);

  launch->scenes.clear();
  scenes->unregisterScene(show);
  scenes->unregisterScene(spare);
}

// What a scene draws on is read on loading threads before the scene opens: a
// picture its file names is in the resource cache, read, once the read-ahead
// is over -- so opening the scene on the engine's thread parses nothing.
TEST_F(PhSceneAssetTest, WhatASceneNamesIsReadAheadOfOpeningIt) {
  const fs::path png = root / "picture.png";
  auto picture = PhImage::createSolid(4, 4, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  ASSERT_TRUE(picture && PhWriteImage(PhFilePath::toUtf8(png), *picture));
  const PhImportResult imported = assets->importAsset(
      PhFilePath::toUtf8(png), PhFilePath::toUtf8(root / "assets"));
  ASSERT_TRUE(imported.succeeded);
  const std::string pictureId = imported.mainAssetId;
  ASSERT_FALSE(pictureId.empty());

  const std::string path = PhFilePath::toUtf8(root / "assets" / "Ahead.asset");
  ASSERT_TRUE(assets->createAsset("Scene3d", path));
  {
    // As a reference would sit in the file; a comment keeps it a valid one.
    std::ofstream(PhAssetServer::resolveSource(*assets->findByPath(path)),
                  std::ios::app)
        << "\n# " << pictureId << "\n";
  }

  auto &resources = PhEngine::instance().getSubsystem<PhResourceServer>();
  resources.destroy(pictureId);
  scenes->preloadScenes({path}).wait();
  auto read = resources.findById(pictureId);
  ASSERT_NE(read, nullptr) << "the picture was not read ahead";
  EXPECT_TRUE(read->waitLoaded(std::chrono::seconds(5)));

  // And opened without holding the thread that asked: told by `opened`.
  std::atomic<bool> heard{false};
  const uint64_t listening =
      scenes->opened().connect([&](const PhSceneOpenedEvent &event) {
        if (event.assetPath == path)
          heard = true;
      });
  scenes->openSceneAssetInBackground(path);
  EXPECT_TRUE(scenes->getSceneId(path).empty()) << "opened on the spot";
  // Whoever waits can be told what for.
  const auto isOpening = [] {
    return std::ranges::any_of(PhActivity::current(), [](const auto &activity) {
      return activity.title == "Opening Ahead";
    });
  };
  EXPECT_TRUE(isOpening());
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!heard && std::chrono::steady_clock::now() < deadline) {
    PhEngine::instance().update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  scenes->opened().disconnect(listening);
  EXPECT_TRUE(heard);
  EXPECT_FALSE(isOpening());
  EXPECT_FALSE(scenes->getSceneId(path).empty());
}
