#include <PhAssetServer.hpp>
#include <PhEngine.hpp>
#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <PhScene.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <filesystem>
#include <gtest/gtest.h>
#include <string>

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
    root = fs::temp_directory_path() / "PhSceneAssetTest";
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
