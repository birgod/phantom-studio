#include <PhAsset.hpp>
#include <PhColor.hpp>
#include <PhEngine.hpp>
#include <PhFilePath.hpp>
#include <PhImage.hpp>
#include <PhMaterial3dPreview.hpp>
#include <PhPbrMaterial3dResource.hpp>
#include <PhThumbnailProvider.hpp>
#include <PhThumbnailServer.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

class PhThumbnailTest : public ::testing::Test {
protected:
  fs::path _dir;
  PhThumbnailServer _server;

  void SetUp() override {
    _dir = fs::temp_directory_path() / "ph_thumbnail_test";
    fs::remove_all(_dir);
    fs::create_directories(_dir);
    PhFilePath::setCacheRoot(_dir / "cache");
    ASSERT_TRUE(_server.initialize());
  }

  void TearDown() override {
    _server.finalize();
    fs::remove_all(_dir);
  }

  PhAsset makeImageAsset(int width, int height) {
    const fs::path source = _dir / "source.png";
    auto image = PhImage::createSolid(width, height, PhColor(1.0f, 0.0f, 0.0f));
    EXPECT_TRUE(image->save(PhFilePath::toUtf8(source).c_str()));
    PhAsset asset;
    asset.id = "thumbnail-test-asset";
    asset.typeName = "PhImageTextureResource";
    asset.mode = "copy";
    asset.source = PhFilePath::toUtf8(source);
    return asset;
  }

  std::string generate(const PhAsset &asset, int size) {
    std::promise<std::string> promise;
    auto future = promise.get_future();
    EXPECT_TRUE(_server
                    .requestThumbnail(asset, size,
                                      [&](const std::string &path) {
                                        promise.set_value(path);
                                      })
                    .empty());
    return future.get();
  }
};

} // namespace

TEST_F(PhThumbnailTest, GeneratesAspectFitImageThumbnail) {
  const PhAsset asset = makeImageAsset(300, 200);
  EXPECT_TRUE(_server.supportsType(asset.typeName));
  EXPECT_TRUE(_server.cachedPath(asset, 128).empty());

  const std::string written = generate(asset, 128);
  ASSERT_FALSE(written.empty());

  PhImage thumbnail(written.c_str());
  ASSERT_TRUE(thumbnail.isValid());
  EXPECT_EQ(thumbnail.width(), 128);
  EXPECT_EQ(thumbnail.height(), 200 * 128 / 300);
  EXPECT_NEAR(thumbnail.getPixel(64, 40).r, 1.0f, 0.02f);
  EXPECT_NEAR(thumbnail.getPixel(64, 40).g, 0.0f, 0.02f);
}

TEST_F(PhThumbnailTest, CachesUntilSourceChanges) {
  const PhAsset asset = makeImageAsset(300, 200);
  const std::string written = generate(asset, 128);
  ASSERT_FALSE(written.empty());

  EXPECT_EQ(_server.cachedPath(asset, 128), written);
  EXPECT_EQ(_server.requestThumbnail(asset, 128), written);

  // Touch the source into the future: the cache is stale again.
  fs::last_write_time(PhFilePath::fromUtf8(asset.source),
                      fs::file_time_type::clock::now() +
                          std::chrono::seconds(5));
  EXPECT_TRUE(_server.cachedPath(asset, 128).empty());

  _server.invalidate(asset.id);
  EXPECT_FALSE(fs::exists(PhFilePath::fromUtf8(written)));
}

TEST_F(PhThumbnailTest, RejectsUnsupportedTypes) {
  PhAsset asset = makeImageAsset(32, 32);
  asset.typeName = "PhScene3d";
  EXPECT_FALSE(_server.supportsType(asset.typeName));
  EXPECT_TRUE(_server.requestThumbnail(asset, 128).empty());
  EXPECT_TRUE(_server.cachedPath(asset, 128).empty());
}

namespace {

// Main-thread routing probe: canHandle by name, generate a solid frame.
class TestMainThreadProvider : public PhThumbnailProvider {
public:
  bool canHandle(const std::string &typeName) const override {
    return typeName == "TestMainThreadType";
  }
  bool needsMainThread() const override { return true; }
  std::shared_ptr<PhImage> generate(const PhAsset &, const std::string &,
                                    int size) override {
    return PhImage::createSolid(size, size, PhColor(0.0f, 1.0f, 0.0f));
  }
};

} // namespace

TEST_F(PhThumbnailTest, MainThreadJobsDrainInUpdate) {
  PhAsset asset = makeImageAsset(32, 32);
  asset.typeName = "TestMainThreadType";
  EXPECT_FALSE(_server.supportsType(asset.typeName));
  _server.registerProvider(std::make_unique<TestMainThreadProvider>());
  EXPECT_TRUE(_server.supportsType(asset.typeName));

  std::string written;
  EXPECT_TRUE(
      _server
          .requestThumbnail(asset, 64,
                            [&](const std::string &path) { written = path; })
          .empty());
  // The job waits for the engine-loop pump, not the worker.
  EXPECT_TRUE(written.empty());
  _server.update();
  ASSERT_FALSE(written.empty());
  PhImage thumbnail(written.c_str());
  EXPECT_TRUE(thumbnail.isValid());
  EXPECT_EQ(_server.cachedPath(asset, 64), written);
}

// GPU smoke test: renders a unit cube .obj offscreen through the scene3d
// provider. Skips when no GPU/display (engine init or the render fails).
TEST(PhThumbnailScene3d, RendersObjCube) {
  if (!PhEngine::getInstance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  const auto dir = fs::temp_directory_path() / "ph_thumbnail_3d_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  PhFilePath::setCacheRoot(dir / "cache");

  const fs::path objPath = dir / "cube.obj";
  {
    std::ofstream obj(objPath);
    obj << "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
           "v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
           "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\n"
           "f 1 5 6\nf 1 6 2\nf 2 6 7\nf 2 7 3\n"
           "f 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n";
  }

  PhAsset asset;
  asset.id = "thumbnail-3d-test-asset";
  asset.typeName = "PhSceneContainer3dResource";
  asset.mode = "copy";
  asset.source = PhFilePath::toUtf8(objPath);

  auto *server = PhEngine::getInstance().getSubsystem<PhThumbnailServer>();
  ASSERT_NE(server, nullptr);
  ASSERT_TRUE(server->supportsType(asset.typeName));

  std::promise<std::string> promise;
  auto future = promise.get_future();
  server->requestThumbnail(
      asset, 128, [&](const std::string &path) { promise.set_value(path); });
  const std::string written = future.get();
  if (written.empty()) {
    fs::remove_all(dir);
    PhEngine::getInstance().finalize();
    GTEST_SKIP() << "offscreen render unavailable";
  }

  PhImage thumbnail(written.c_str());
  EXPECT_TRUE(thumbnail.isValid());
  EXPECT_EQ(thumbnail.width(), 128);
  // The cube must cover the image center with opaque pixels.
  EXPECT_GT(thumbnail.getPixel(64, 64).a, 0.5f);

  fs::remove_all(dir);
  PhEngine::getInstance().finalize();
}

// GPU smoke test: renders a red PBR material on the preview sphere. Skips
// when no GPU/display.
TEST(PhThumbnailMaterial, RendersMaterialBall) {
  if (!PhEngine::getInstance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 0.0f, 0.0f));

  PhMaterial3dPreview preview;
  auto frame = preview.render(material, 128);
  if (!frame) {
    PhEngine::getInstance().finalize();
    GTEST_SKIP() << "offscreen render unavailable";
  }

  EXPECT_EQ(frame->width(), 128);
  // The sphere must cover the image center with opaque, reddish pixels.
  const PhColor center = frame->getPixel(64, 64);
  EXPECT_GT(center.a, 0.5f);
  EXPECT_GT(center.r, center.b);

  PhEngine::getInstance().finalize();
}
