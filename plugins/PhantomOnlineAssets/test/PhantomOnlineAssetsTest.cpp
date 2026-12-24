// Poly Haven's answers, cut short, from a server of this test.

#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetSourceServer.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpServer.hpp>
#include <os/PhEnvironment.hpp>
#include <os/PhFilePath.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include "PhPolyHaven.hpp"
#include <PhProject.hpp>

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {

constexpr const char *kAssets = R"({
  "old_chair": {"name": "Old Chair", "type": 2, "tags": ["seat"],
    "categories": ["furniture"], "authors": {"Ann": "All", "Ben": "Photos"},
    "download_count": 10, "description": "An old chair",
    "thumbnail_url": "https://cdn/x.png?width=256&format=webp&v=1"},
  "brick_wall": {"name": "Brick Wall", "type": 1, "tags": ["red", "chair rail"],
    "categories": ["wall"], "authors": {"Ann": "All"}, "download_count": 30},
  "bakery": {"name": "Bakery", "type": 0, "tags": ["indoor"],
    "categories": ["urban"], "authors": {"Ben": "All"}, "download_count": 20},
  "later": {"name": "Later", "type": 9}
})";

constexpr const char *kModel = R"({
  "blend": {"1k": {"blend": {"url": "https://dl/x.blend", "size": 9}}},
  "gltf": {
    "16k": {"gltf": {"url": "https://dl/a/old_chair_16k.gltf", "size": 1}},
    "2k": {"gltf": {"url": "https://dl/a/old_chair_2k.gltf", "size": 10,
      "md5": "aa", "include": {
        "textures/old_chair_diff_2k.jpg":
          {"url": "https://dl/b/old_chair_diff_2k.jpg", "size": 20, "md5": "bb"},
        "old_chair.bin":
          {"url": "https://dl/c/old_chair.bin", "size": 30, "md5": "cc"}}}}}
})";

constexpr const char *kTexture = R"({
  "Diffuse": {"1k": {"jpg": {"url": "https://dl/w_diff_1k.jpg", "size": 1},
                     "png": {"url": "https://dl/w_diff_1k.png", "size": 9}}},
  "nor_dx": {"1k": {"jpg": {"url": "https://dl/w_nor_dx_1k.jpg", "size": 1}}},
  "nor_gl": {"1k": {"jpg": {"url": "https://dl/w_nor_gl_1k.jpg", "size": 2}}},
  "arm": {"1k": {"jpg": {"url": "https://dl/w_arm_1k.jpg", "size": 4}}}
})";

constexpr const char *kHdri = R"({
  "backplates": {"10": {"raw": {"url": "https://dl/10.NEF", "size": 1}}},
  "hdri": {"2k": {"exr": {"url": "https://dl/bakery_2k.exr", "size": 5}},
           "1k": {"exr": {"url": "https://dl/bakery_1k.exr", "size": 3},
                  "hdr": {"url": "https://dl/16k%2B/bakery_1k.hdr", "size": 4}}}
})";

class PhantomOnlineAssetsTest : public ::testing::Test {
protected:
  void SetUp() override {
    web.get("/.+", [this](const PhHttpServer::Request &request,
                          PhHttpServer::Reply &reply) {
      ++asked;
      agent = request.header("User-Agent");
      const char *body = request.path == "/assets"             ? kAssets
                         : request.path == "/files/old_chair"  ? kModel
                         : request.path == "/files/brick_wall" ? kTexture
                         : request.path == "/files/bakery"     ? kHdri
                                                               : nullptr;
      reply.set(body ? 200 : 404, body ? body : "", "application/json");
    });
    ASSERT_TRUE(web.start(PhEndpoint(PhIpAddress::loopback(), 0)));
    site = std::make_unique<PhPolyHaven>("http://127.0.0.1:" +
                                         std::to_string(web.port()));
  }

  std::vector<std::string> found(const PhOnlineAssetQuery &query) {
    PhOnlineAssetPage page;
    std::string error;
    EXPECT_TRUE(site->search(query, {}, page, error)) << error;
    total = page.total;
    std::vector<std::string> ids;
    for (const PhOnlineAsset &asset : page.assets)
      ids.push_back(asset.id);
    return ids;
  }
  PhOnlineAsset asset(const std::string &words) {
    PhOnlineAssetPage page;
    std::string error;
    EXPECT_TRUE(site->search({.words = words}, {}, page, error)) << error;
    return page.assets.empty() ? PhOnlineAsset{} : page.assets.front();
  }
  std::vector<PhOnlineAssetVariant> variants(const std::string &words) {
    std::vector<PhOnlineAssetVariant> all;
    std::string error;
    EXPECT_TRUE(site->variants(asset(words), {}, all, error)) << error;
    return all;
  }

  PhHttpServer web;
  std::atomic<int> asked{0};
  std::string agent;
  std::unique_ptr<PhPolyHaven> site;
  size_t total = 0;
};

using Ids = std::vector<std::string>;

TEST_F(PhantomOnlineAssetsTest, TheListIsAskedForOnceAndSearchedHere) {
  EXPECT_EQ(found({}), (Ids{"brick_wall", "bakery", "old_chair"}));
  EXPECT_TRUE(agent.starts_with("PhantomStudio/")) << agent;
  // What is called so comes first, whatever is had more often.
  EXPECT_EQ(found({.words = "CHAIR"}), (Ids{"old_chair", "brick_wall"}));
  EXPECT_EQ(found({.words = "wall red"}), Ids{"brick_wall"});
  EXPECT_EQ(found({.words = "nothing"}), Ids{});
  EXPECT_EQ(found({.kind = PhOnlineAssetKind::Environment}), Ids{"bakery"});
  EXPECT_EQ(found({.offset = 1, .limit = 1}), Ids{"bakery"});
  EXPECT_EQ(total, 3u);
  EXPECT_EQ(found({.offset = 9}), Ids{});
  EXPECT_EQ(asked, 1);
}

TEST_F(PhantomOnlineAssetsTest, AnAssetSaysWhoseItIs) {
  const PhOnlineAsset chair = asset("old chair");
  EXPECT_EQ(chair.kind, PhOnlineAssetKind::Model);
  EXPECT_EQ(chair.picture, "https://cdn/x.png?width=256&format=png&v=1");
  EXPECT_EQ(chair.origin.provider, "Poly Haven");
  EXPECT_EQ(chair.origin.id, "old_chair");
  EXPECT_EQ(chair.origin.url, "https://polyhaven.com/a/old_chair");
  EXPECT_EQ(chair.origin.authors, (std::vector<std::string>{"Ann", "Ben"}));
  EXPECT_EQ(chair.origin.license, "CC0-1.0");
}

TEST_F(PhantomOnlineAssetsTest, AModelIsAGltfAndWhatItNames) {
  const auto all = variants("old chair");
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].name, "2k");
  EXPECT_EQ(all[1].name, "16k");
  EXPECT_EQ(all[0].main, "old_chair_2k.gltf");
  EXPECT_EQ(all[0].size(), 60);
  ASSERT_EQ(all[0].files.size(), 3u);
  EXPECT_EQ(all[0].files[0].path, "old_chair_2k.gltf");
  EXPECT_EQ(all[0].files[0].md5, "aa");
  EXPECT_EQ(all[0].files[1].path, "textures/old_chair_diff_2k.jpg");
  EXPECT_EQ(all[0].files[1].url, "https://dl/b/old_chair_diff_2k.jpg");
}

TEST_F(PhantomOnlineAssetsTest, AMaterialNamesItsMaps) {
  const auto all = variants("brick wall");
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].size(), 7);
  EXPECT_EQ(all[0].files.size(), 3u);
  const std::map<PhOnlineAssetMap, std::string> maps = {
      {PhOnlineAssetMap::BaseColor, "w_diff_1k.jpg"},
      {PhOnlineAssetMap::Normal, "w_nor_gl_1k.jpg"},
      {PhOnlineAssetMap::MetalnessRoughness, "w_arm_1k.jpg"},
      {PhOnlineAssetMap::Occlusion, "w_arm_1k.jpg"}};
  EXPECT_EQ(all[0].maps, maps);
}

TEST_F(PhantomOnlineAssetsTest, AnEnvironmentIsOnePanorama) {
  const auto all = variants("bakery");
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].name, "1k");
  EXPECT_EQ(all[0].main, "bakery_1k.hdr");
  EXPECT_EQ(all[1].main, "bakery_2k.exr");
  EXPECT_EQ(all[1].files.size(), 1u);
}

TEST_F(PhantomOnlineAssetsTest, NoAnswerSaysWhy) {
  std::vector<PhOnlineAssetVariant> all;
  std::string error;
  PhOnlineAsset unknown;
  unknown.id = "unknown";
  EXPECT_FALSE(site->variants(unknown, {}, all, error));
  EXPECT_NE(error.find("404"), std::string::npos) << error;
  web.stop();
  PhOnlineAssetPage page;
  std::stop_source stop;
  stop.request_stop();
  EXPECT_FALSE(site->search({}, stop.get_token(), page, error));
  EXPECT_EQ(error, "stopped");
}

TEST_F(PhantomOnlineAssetsTest, AnOldListIsBetterThanNone) {
  site = std::make_unique<PhPolyHaven>("http://127.0.0.1:" +
                                           std::to_string(web.port()),
                                       "Test", std::chrono::seconds(0));
  EXPECT_EQ(found({}).size(), 3u);
  EXPECT_EQ(agent, "Test");
  EXPECT_EQ(found({}).size(), 3u);
  EXPECT_EQ(asked, 2);
  web.stop();
  PhOnlineAssetPage page;
  std::string error;
  EXPECT_TRUE(site->search({}, {}, page, error));
  EXPECT_EQ(page.total, 3u);
  EXPECT_EQ(error, "");
}

// The real site, asked only when told to: PH_TEST_POLY_HAVEN is the program's
// name to give it. One of each kind, in the smallest size.
TEST(PhantomOnlineAssetsLiveTest, TheRealSiteGivesAssetsThatOpen) {
  const auto agent = PhEnvironment::get("PH_TEST_POLY_HAVEN");
  if (!agent || agent->empty())
    GTEST_SKIP() << "PH_TEST_POLY_HAVEN is not set";
  namespace fs = std::filesystem;
  PhEngineConfig config;
  config.gpu = PhEngineGpu::Off;
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(config));
  const fs::path top = fs::temp_directory_path() / "PhantomOnlineAssetsLive";
  fs::remove_all(top);
  fs::create_directories(top / "assets");
  const std::string root = PhFilePath::toUtf8(top);
  ASSERT_TRUE(PhProject::create(root, "Live"));
  ASSERT_NE(engine.openProject(root), nullptr);
  auto &server = engine.getSubsystem<PhAssetSourceServer>();
  server.addSource(
      std::make_shared<PhPolyHaven>("https://api.polyhaven.com", *agent));
  for (const auto kind : {PhOnlineAssetKind::Model, PhOnlineAssetKind::Material,
                          PhOnlineAssetKind::Environment}) {
    std::string error;
    const auto page = server.search(PhPolyHaven::kName,
                                    {.kind = kind, .limit = 1}, {}, error);
    ASSERT_EQ(page.assets.size(), 1u) << error;
    EXPECT_GT(page.total, 100u);
    const PhOnlineAsset &asset = page.assets.front();
    EXPECT_NE(server.picture(PhPolyHaven::kName, asset, {}), "");
    const auto all = server.variants(PhPolyHaven::kName, asset, {}, error);
    ASSERT_FALSE(all.empty()) << error;
    const auto download =
        server.download(PhPolyHaven::kName, asset, all.front(), {}, {}, error);
    ASSERT_NE(download, nullptr) << error;
    const std::string path = server.bring(*download, error);
    ASSERT_NE(path, "") << error;
    const auto resource = engine.getSubsystem<PhAssetServer>().openAsset(path);
    ASSERT_NE(resource, nullptr) << path;
    EXPECT_TRUE(resource->waitLoaded(std::chrono::seconds(30))) << path;
    if (kind == PhOnlineAssetKind::Material) {
      const auto material =
          std::dynamic_pointer_cast<PhPbrMaterial3dResource>(resource);
      ASSERT_NE(material, nullptr);
      EXPECT_TRUE(material->baseColorMap());
      EXPECT_TRUE(material->metalnessRoughnessMap());
    }
    RecordProperty(asset.id, path);
  }
  server.removeSource(PhPolyHaven::kName);
  engine.closeProject();
  engine.finalize();
  fs::remove_all(top);
}

} // namespace
