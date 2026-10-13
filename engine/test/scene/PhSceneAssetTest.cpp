#include <PhArchiveFile.hpp>
#include <PhAssetServer.hpp>
#include <PhEngine.hpp>
#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <PhScene.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <filesystem>
#include <gtest/gtest.h>
#include <string>
#include <utility>

// A scene saved in an asset is opened, named and saved by the engine. Its name
// is its file's, so it lives in one place and a rename cannot leave a stale
// copy behind.
namespace {

namespace fs = std::filesystem;

class PhSceneAssetTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
    scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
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
    scenes->getRuntimeForSceneId(sceneId)->runTaskSync(
        [&](PhScene &scene) { name = scene.getName(); });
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
  ASSERT_TRUE(scenes->renameScene(path, renamed));
  EXPECT_EQ(scenes->getSceneId(renamed), sceneId);
  EXPECT_EQ(sceneName(sceneId), "Show");

  // Opened again from the renamed file, it is still called what the file is.
  ASSERT_TRUE(scenes->unregisterScene(renamed));
  const std::string reopened = scenes->openSceneAsset(renamed);
  ASSERT_FALSE(reopened.empty());
  EXPECT_EQ(sceneName(reopened), "Show");
  scenes->unregisterScene(renamed);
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
  auto &engine = PhEngine::getInstance();
  const std::string project = PhFilePath::toUtf8(root / "phantom.toml");
  ASSERT_TRUE(PhEngine::createProject(project, "Smoke"));
  ASSERT_TRUE(engine.load(project));
  EXPECT_EQ(engine.getProjectName(), "Smoke");

  // Whatever the format (a graph scene is TOML, the others YAML).
  const auto versioned = [](const fs::path &path) {
    return read(path).find(PhArchiveFile::VersionKey) != std::string::npos;
  };

  for (const auto &[type, kind] :
       {std::pair{"Scene3d", PhScene::SceneType::Scene3D},
        std::pair{"Scene2d", PhScene::SceneType::Scene2D},
        std::pair{"GraphScene", PhScene::SceneType::SceneGraph}}) {
    const fs::path asset = root / "assets" / (std::string(type) + ".asset");
    const std::string path = PhFilePath::toUtf8(asset);
    ASSERT_TRUE(assets->createAsset(type, path)) << type;
    // The new file is its type's own, readable before anything has saved it.
    auto fresh = std::static_pointer_cast<PhScene>(
        PhTypeRegistry::getTypeByName(type)->create().getObjectRef());
    EXPECT_TRUE(fresh->loadFromFile(
        PhFilePath::toUtf8(fs::path(asset).replace_extension(".scene"))))
        << type;

    const std::string opened = scenes->openSceneAsset(path);
    ASSERT_FALSE(opened.empty()) << type;
    EXPECT_EQ(scenes->getSceneTypeForId(opened), kind) << type;
    ASSERT_TRUE(scenes->saveSceneAsset(path)) << type;
    ASSERT_TRUE(scenes->unregisterScene(path)) << type;

    const std::string reopened = scenes->openSceneAsset(path);
    ASSERT_FALSE(reopened.empty()) << type;
    EXPECT_EQ(scenes->getSceneTypeForId(reopened), kind) << type;
    EXPECT_EQ(sceneName(reopened), type);
    scenes->unregisterScene(path);

    EXPECT_TRUE(versioned(asset)) << type;
    EXPECT_TRUE(versioned(fs::path(asset).replace_extension(".scene"))) << type;
  }

  ASSERT_TRUE(engine.save(project));
  EXPECT_TRUE(versioned(root / "phantom.toml"));
  ASSERT_TRUE(engine.load(project));
  EXPECT_EQ(engine.getProjectName(), "Smoke");
}
