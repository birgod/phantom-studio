#include <PhAsset.hpp>
#include <PhColor.hpp>
#include <PhFilePath.hpp>
#include <PhImage.hpp>
#include <PhThumbnailServer.hpp>
#include <chrono>
#include <filesystem>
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
