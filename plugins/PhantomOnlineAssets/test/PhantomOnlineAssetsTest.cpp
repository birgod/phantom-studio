// Poly Haven's answers, cut short, from a server of this test.

#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetSourceServer.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpServer.hpp>
#include <os/PhEnvironment.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include "PhAmbientCg.hpp"
#include "PhBlendKit.hpp"
#include "PhPolyHaven.hpp"
#include "PhSketchfab.hpp"
#include <PhProject.hpp>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include <gtest/gtest.h>

namespace {

constexpr const char *kAssets = R"({
  "old_chair": {"name": "Old Chair", "type": 2, "tags": ["seat"],
    "categories": ["furniture"], "authors": {"Ann": "All", "Ben": "Photos"},
    "download_count": 10, "date_published": 300, "description": "An old chair",
    "thumbnail_url": "https://cdn/x.png?width=256&format=webp&v=1"},
  "brick_wall": {"name": "Brick Wall", "type": 1, "tags": ["red", "chair rail"],
    "categories": ["wall", "collection: the_shed"], "authors": {"Ann": "All"},
    "download_count": 30, "date_published": 100},
  "bakery": {"name": "Bakery", "type": 0, "tags": ["indoor"],
    "categories": ["urban"], "authors": {"Ben": "All"}, "download_count": 20,
    "date_published": 200},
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

std::vector<std::string> namesOf(PhAssetSource &site,
                                 std::optional<PhOnlineAssetKind> kind,
                                 std::string &error) {
  std::vector<PhOnlineAssetCategory> all;
  EXPECT_TRUE(site.categories(kind, {}, all, error)) << error;
  std::vector<std::string> names;
  for (const PhOnlineAssetCategory &each : all)
    names.push_back(each.name);
  return names;
}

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

TEST_F(PhantomOnlineAssetsTest, TheListIsSortedAndInCategories) {
  using Sort = PhOnlineAssetSort;
  EXPECT_EQ(site->sorts().front(), Sort::Relevance);
  EXPECT_EQ(found({.sort = Sort::Newest}),
            (Ids{"old_chair", "bakery", "brick_wall"}));
  EXPECT_EQ(found({.sort = Sort::Name}),
            (Ids{"bakery", "brick_wall", "old_chair"}));
  EXPECT_EQ(found({.words = "chair", .sort = Sort::Popular}),
            (Ids{"brick_wall", "old_chair"}));

  std::string error;
  EXPECT_EQ(namesOf(*site, {}, error),
            (Ids{"Collection: The Shed", "Furniture", "Urban", "Wall"}))
      << error;
  EXPECT_EQ(namesOf(*site, PhOnlineAssetKind::Model, error), Ids{"Furniture"});
  EXPECT_EQ(found({.category = "collection: the_shed"}), Ids{"brick_wall"});
  EXPECT_EQ(found({.kind = PhOnlineAssetKind::Model, .category = "wall"}),
            Ids{});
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

constexpr const char *kCgList = R"({"totalResults": 2550, "assets": [
  {"id": "Bricks01", "type": "material", "title": "Bricks 01",
   "url": "https://ambientcg.com/a/Bricks01", "tags": ["red"],
   "thumbnails": {"256-JPG-242424": "https://cdn/Bricks01.jpg"}},
  {"id": "Brush01", "type": "brush", "title": "Brush 01"},
  {"id": "Sky01", "type": "hdri"}]})";

constexpr const char *kCgBricks = R"({"assets": [{"id": "Bricks01",
  "downloads": [
    {"attributes": "2K-JPG", "extension": "zip", "url": "https://dl/2j", "size": 2},
    {"attributes": "16K-JPG", "extension": "zip", "url": "https://dl/16j", "size": 9},
    {"attributes": "2K-PNG", "extension": "zip", "url": "https://dl/2p", "size": 3},
    {"attributes": "2K-PNG-ANIMATED", "extension": "zip", "url": "https://dl/a"},
    {"attributes": "2K", "extension": "exr", "url": "https://dl/e"}]}]})";

constexpr const char *kCgApple = R"({"assets": [{"id": "Apple",
  "downloads": [
    {"attributes": "LQ-1K-JPG", "extension": "zip", "url": "https://dl/l"},
    {"attributes": "LQ-1K-PNG", "extension": "zip", "url": "https://dl/p"},
    {"attributes": "HQ-1K-JPG", "extension": "zip", "url": "https://dl/h"}]}]})";

class PhantomAmbientCgTest : public ::testing::Test {
protected:
  void SetUp() override {
    web.get("/api/v3/assets", [this](const PhHttpServer::Request &request,
                                     PhHttpServer::Reply &reply) {
      asked = request;
      const std::string id = request.param("id");
      reply.set(200,
                id == "Bricks01"  ? kCgBricks
                : id == "Apple"   ? kCgApple
                : id == "Unknown" ? R"({"assets": []})"
                                  : kCgList,
                "application/json");
    });
    web.get("/api/v3/categories",
            [](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
              reply.set(200, R"([
        {"id": "wood", "title": "Wood", "type": "material"},
        {"id": "bricks", "title": "Bricks", "type": "material"},
        {"id": "outdoor-hdri", "title": "Outdoor", "type": "hdri"},
        {"id": "leaking", "title": "Leaking", "type": "decal"}])",
                        "application/json");
            });
    ASSERT_TRUE(web.start(PhEndpoint(PhIpAddress::loopback(), 0)));
    site = std::make_unique<PhAmbientCg>("http://127.0.0.1:" +
                                         std::to_string(web.port()));
  }

  std::vector<PhOnlineAssetVariant> variants(const std::string &id,
                                             PhOnlineAssetKind kind) {
    PhOnlineAsset asset;
    asset.id = id;
    asset.kind = kind;
    std::vector<PhOnlineAssetVariant> all;
    error.clear();
    const bool isThere = site->variants(asset, {}, all, error);
    EXPECT_EQ(isThere, error.empty()) << error;
    return all;
  }
  // What is left of an archive with these files.
  std::vector<std::string> left(PhOnlineAssetVariant &variant,
                                const std::vector<std::string> &inside) {
    variant.files.clear();
    for (const std::string &path : inside) {
      PhOnlineAssetFile file;
      file.path = path;
      variant.files.push_back(file);
    }
    site->unpacked(variant);
    std::vector<std::string> paths;
    for (const PhOnlineAssetFile &file : variant.files)
      paths.push_back(file.path);
    return paths;
  }

  PhHttpServer web;
  PhHttpServer::Request asked;
  std::unique_ptr<PhAmbientCg> site;
  std::string error;
};

using Names = std::vector<std::string>;

TEST_F(PhantomAmbientCgTest, TheSiteSearches) {
  PhOnlineAssetPage page;
  ASSERT_TRUE(site->search({.words = "red bricks & more", .offset = 60}, {},
                           page, error))
      << error;
  EXPECT_EQ(asked.param("q"), "red bricks & more");
  EXPECT_EQ(asked.param("type"), "3d-model,material,hdri");
  EXPECT_EQ(asked.param("limit"), "60");
  EXPECT_EQ(asked.param("offset"), "60");
  EXPECT_TRUE(asked.header("User-Agent").starts_with("PhantomStudio/"));
  EXPECT_EQ(page.total, 2550u);
  ASSERT_EQ(page.assets.size(), 2u);
  const PhOnlineAsset &bricks = page.assets[0];
  EXPECT_EQ(bricks.name, "Bricks 01");
  EXPECT_EQ(bricks.kind, PhOnlineAssetKind::Material);
  EXPECT_EQ(bricks.picture, "https://cdn/Bricks01.jpg");
  EXPECT_EQ(bricks.origin.provider, "ambientCG");
  EXPECT_EQ(bricks.origin.id, "Bricks01");
  EXPECT_EQ(bricks.origin.url, "https://ambientcg.com/a/Bricks01");
  EXPECT_EQ(bricks.origin.license, "CC0-1.0");
  EXPECT_EQ(page.assets[1].name, "Sky01");
  EXPECT_EQ(page.assets[1].origin.url, "https://ambientcg.com/a/Sky01");

  ASSERT_TRUE(
      site->search({.kind = PhOnlineAssetKind::Environment}, {}, page, error));
  EXPECT_EQ(asked.param("type"), "hdri");
}

TEST_F(PhantomAmbientCgTest, TheSiteSortsAndHasCategories) {
  PhOnlineAssetPage page;
  ASSERT_TRUE(site->search({}, {}, page, error)) << error;
  EXPECT_EQ(asked.param("sort"), "popular");
  EXPECT_FALSE(asked.params.contains("category"));
  ASSERT_TRUE(site->search(
      {.category = "a&b", .sort = PhOnlineAssetSort::Newest}, {}, page, error));
  EXPECT_EQ(asked.param("sort"), "latest");
  EXPECT_EQ(asked.param("category"), "a&b");
  ASSERT_TRUE(site->search({.sort = PhOnlineAssetSort::Name}, {}, page, error));
  EXPECT_EQ(asked.param("sort"), "alphabet");
  EXPECT_EQ(namesOf(*site, {}, error), (Names{"Bricks", "Outdoor", "Wood"}));
  EXPECT_EQ(namesOf(*site, PhOnlineAssetKind::Environment, error),
            Names{"Outdoor"});
}

TEST_F(PhantomAmbientCgTest, ASizeIsAnArchive) {
  auto all = variants("Bricks01", PhOnlineAssetKind::Material);
  ASSERT_EQ(all.size(), 3u);
  EXPECT_EQ(all[0].name, "2k");
  EXPECT_EQ(all[1].name, "2k PNG");
  EXPECT_EQ(all[2].name, "16k");
  ASSERT_EQ(all[0].files.size(), 1u);
  EXPECT_TRUE(all[0].files[0].isArchive);
  EXPECT_EQ(all[0].files[0].url, "https://dl/2j");
  EXPECT_EQ(all[0].size(), 2);
  EXPECT_EQ(all[0].main, "");

  all = variants("Apple", PhOnlineAssetKind::Model);
  ASSERT_EQ(all.size(), 2u);
  EXPECT_EQ(all[0].name, "1k LQ");
  EXPECT_EQ(all[1].name, "1k HQ");
  EXPECT_EQ(all[1].main, "Apple_HQ-1K-JPG.obj");

  EXPECT_TRUE(variants("Unknown", PhOnlineAssetKind::Model).empty());
  EXPECT_NE(error.find("no files"), std::string::npos);
}

TEST_F(PhantomAmbientCgTest, OnlyWhatIsUsedIsUnpacked) {
  PhOnlineAssetVariant material;
  EXPECT_EQ(
      left(material, {"B_1K-JPG.usdc", "B_1K-JPG_AmbientOcclusion.jpg",
                      "B_1K-JPG_Color.jpg", "B_1K-JPG_Displacement.jpg",
                      "B_1K-JPG_NormalDX.jpg", "B_1K-JPG_NormalGL.jpg",
                      "B_1K-JPG_Roughness.jpg", "B_1K-JPG.blend", "B.png"}),
      (Names{"B_1K-JPG_AmbientOcclusion.jpg", "B_1K-JPG_Color.jpg",
             "B_1K-JPG_NormalGL.jpg", "B_1K-JPG_Roughness.jpg"}));
  const std::map<PhOnlineAssetMap, std::string> maps = {
      {PhOnlineAssetMap::BaseColor, "B_1K-JPG_Color.jpg"},
      {PhOnlineAssetMap::Normal, "B_1K-JPG_NormalGL.jpg"},
      {PhOnlineAssetMap::Occlusion, "B_1K-JPG_AmbientOcclusion.jpg"},
      {PhOnlineAssetMap::Roughness, "B_1K-JPG_Roughness.jpg"}};
  EXPECT_EQ(material.maps, maps);

  PhOnlineAssetVariant sky;
  sky.main = "S_1K_HDR.exr";
  EXPECT_EQ(left(sky, {"S_1K.usdc", "S_1K_HDR.exr", "S_1K_TONEMAPPED.jpg"}),
            Names{"S_1K_HDR.exr"});

  PhOnlineAssetVariant apple;
  apple.main = "A_1K.obj";
  EXPECT_EQ(left(apple, {"A_1K_AmbientOcclusion.jpg", "A_1K_Color.jpg",
                         "A_1K_NormalDX.jpg", "A_1K_NormalGL.jpg",
                         "A_1K_Roughness.jpg", "A_1K.mtl", "Another.obj"}),
            (Names{"A_1K_Color.jpg", "A_1K_NormalGL.jpg", "A_1K.mtl",
                   "Another.obj"}));
  EXPECT_EQ(apple.main, "Another.obj");
  EXPECT_TRUE(apple.maps.empty());
  apple.main = "A_1K.obj";
  EXPECT_EQ(left(apple, {"A_1K_Color.jpg", "A_1K.mtl"}), Names{});
}

constexpr const char *kBkList = R"({"count": 107, "next": null, "results": [
  {"id": "v1", "assetBaseId": "chair", "name": "Chair", "displayName": null,
   "license": "cc_zero", "isFree": true, "description": null,
   "author": {"fullName": "Ann"}, "tags": ["old"],
   "thumbnailSmallUrl": "https://cdn/chair.jpg",
   "files": [
     {"fileType": "blend", "downloadUrl": "https://site/b/", "fileUploadSize": 9},
     {"fileType": "gltf", "downloadUrl": "https://site/d/", "fileUploadSize": 1},
     {"fileType": "gltf_godot", "downloadUrl": "https://site/api/v1/downloads/g/",
      "fileUploadSize": 5}]},
  {"assetBaseId": "raw", "name": "Only Blender's", "license": "cc_zero",
   "isFree": true, "files": [{"fileType": "blend"}]},
  {"assetBaseId": "paid", "license": "cc_zero", "isFree": false,
   "files": [{"fileType": "gltf_godot"}]},
  {"assetBaseId": "royal", "license": "royalty_free", "isFree": true,
   "files": [{"fileType": "gltf_godot"}]}]})";

class PhantomBlendKitTest : public ::testing::Test {
protected:
  void SetUp() override {
    web.get("/api/v1/.+", [this](const PhHttpServer::Request &request,
                                 PhHttpServer::Reply &reply) {
      asked = request;
      const std::string query = request.param("query");
      if (request.path == "/api/v1/downloads/g/")
        reply.set(200, R"({"filePath": "https://cdn/chair.glb?signed"})",
                  "application/json");
      else if (request.path == "/api/v1/categories/")
        reply.set(200, R"({"results": [
          {"slug": "material", "children": [{"slug": "wood", "name": "Wood"}]},
          {"slug": "model", "children": [
            {"slug": "vehicle", "name": "Vehicles", "active": true},
            {"slug": "animals", "name": "Animals", "active": true},
            {"slug": "old", "name": "Old", "active": false}]}]})",
                  "application/json");
      else if (request.path == "/api/v1/search/")
        reply.set(
            200, query == "asset_base_id:gone" ? R"({"results": []})" : kBkList,
            "application/json");
      else
        reply.set(403, "");
    });
    ASSERT_TRUE(web.start(PhEndpoint(PhIpAddress::loopback(), 0)));
    site = std::make_unique<PhBlendKit>("http://127.0.0.1:" +
                                        std::to_string(web.port()));
  }

  PhHttpServer web;
  PhHttpServer::Request asked;
  std::unique_ptr<PhBlendKit> site;
  std::string error;
};

TEST_F(PhantomBlendKitTest, OnlyFreeCc0ModelsWithAGltfAreFound) {
  PhOnlineAssetPage page;
  ASSERT_TRUE(
      site->search({.words = " old+chair license:royalty_free", .offset = 60},
                   {}, page, error))
      << error;
  const std::string query = asked.param("query");
  EXPECT_TRUE(query.starts_with("old chair license royalty_free asset_type:"))
      << query;
  EXPECT_NE(query.find(" license:cc_zero is_free:true "), std::string::npos);
  EXPECT_EQ(asked.param("page_size"), "60");
  EXPECT_EQ(asked.param("page"), "2");
  EXPECT_TRUE(asked.header("User-Agent").starts_with("PhantomStudio/"));

  EXPECT_EQ(page.total, 107u);
  EXPECT_EQ(page.next, 64u);
  ASSERT_EQ(page.assets.size(), 1u);
  const PhOnlineAsset &chair = page.assets[0];
  EXPECT_EQ(chair.id, "chair");
  EXPECT_EQ(chair.name, "Chair");
  EXPECT_EQ(chair.description, "");
  EXPECT_EQ(chair.picture, "https://cdn/chair.jpg");
  EXPECT_EQ(chair.origin.provider, "BlendKit");
  EXPECT_EQ(chair.origin.authors, Names{"Ann"});
  EXPECT_EQ(chair.origin.license, "CC0-1.0");
  EXPECT_FALSE(chair.origin.isProtected);
  EXPECT_EQ(chair.origin.url,
            "https://www.blendkit.com/asset-gallery-detail/chair/");
}

TEST_F(PhantomBlendKitTest, WhoAgreedToItFindsRoyaltyFreeModelsToo) {
  PhOnlineAssetPage page;
  ASSERT_TRUE(
      site->search({.words = "chair", .withRestricted = true}, {}, page, error))
      << error;
  EXPECT_EQ(asked.param("query"),
            "chair asset_type:model is_free:true "
            "verification_status:validated sexualizedContent:false");
  ASSERT_EQ(page.assets.size(), 2u);
  EXPECT_FALSE(page.assets[0].origin.isProtected);
  EXPECT_EQ(page.assets[1].id, "royal");
  EXPECT_TRUE(page.assets[1].origin.isProtected);
  const PhRestrictedLicense license = site->restrictedLicense();
  EXPECT_EQ(page.assets[1].origin.license, license.name);
  EXPECT_FALSE(license.version.empty());
  EXPECT_FALSE(license.terms.empty());
  EXPECT_TRUE(license.isProtected);
}

TEST_F(PhantomBlendKitTest, ItsModelsAreSortedAndFiltered) {
  const auto queryOf = [this](const PhOnlineAssetQuery &query) {
    PhOnlineAssetPage page;
    EXPECT_TRUE(site->search(query, {}, page, error)) << error;
    return asked.param("query");
  };
  EXPECT_TRUE(queryOf({.category = "vehicle",
                       .sort = PhOnlineAssetSort::Popular,
                       .withRestricted = true})
                  .ends_with("sexualizedContent:false "
                             "category_subtree:vehicle order:-downloads"));
  EXPECT_TRUE(queryOf({.sort = PhOnlineAssetSort::Newest})
                  .ends_with(" order:-created"));
  const auto licenses = site->licenses();
  ASSERT_EQ(licenses.size(), 2u);
  EXPECT_FALSE(licenses[0].isRestricted);
  EXPECT_TRUE(licenses[1].isRestricted);
  EXPECT_NE(queryOf({.license = licenses[0].id, .withRestricted = true})
                .find(" license:cc_zero "),
            std::string::npos);
  EXPECT_NE(queryOf({.license = licenses[1].id, .withRestricted = true})
                .find(" license:royalty_free "),
            std::string::npos);
  EXPECT_EQ(namesOf(*site, {}, error), (Names{"Animals", "Vehicles"}));
}

TEST_F(PhantomBlendKitTest, AModelIsLocatedWhenItIsWanted) {
  PhOnlineAsset chair;
  chair.id = "chair";
  chair.name = "Chair 1/2";
  std::vector<PhOnlineAssetVariant> all;
  ASSERT_TRUE(site->variants(chair, {}, all, error)) << error;
  EXPECT_EQ(asked.param("query"), "asset_base_id:chair");
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].main, "Chair 1_2.glb");
  EXPECT_EQ(all[0].size(), 5);

  // Of its address only the path counts: it is asked of the site.
  PhOnlineAssetFile file = all[0].files.at(0);
  ASSERT_TRUE(site->locate(file, {}, error)) << error;
  EXPECT_EQ(file.url, "https://cdn/chair.glb?signed");
  const std::string scene = asked.param("scene_uuid");
  ASSERT_EQ(scene.size(), 36u) << scene;
  EXPECT_EQ(scene[14], '4');
  EXPECT_NE(std::string("89ab").find(scene[19]), std::string::npos) << scene;

  file.url = "https://site/api/v1/downloads/other/";
  EXPECT_FALSE(site->locate(file, {}, error));
  EXPECT_NE(error.find("403"), std::string::npos) << error;

  chair.id = "gone";
  all.clear();
  EXPECT_FALSE(site->variants(chair, {}, all, error));
  EXPECT_NE(error.find("no files"), std::string::npos) << error;
}

constexpr const char *kSfList = R"({"cursors": {"next": "24"}, "results": [
  {"uid": "chair", "name": "Chair", "description": null,
   "viewerUrl": "https://sketchfab.com/3d-models/chair",
   "license": {"label": "CC Attribution"}, "isAgeRestricted": false,
   "archives": {"gltf": {"size": 5}}, "tags": [{"name": "old"}],
   "user": {"username": "ann1", "displayName": "Ann"},
   "thumbnails": {"images": [
     {"width": 64, "url": "https://cdn/64"},
     {"width": 256, "url": "https://cdn/256"},
     {"width": 1024, "url": "https://cdn/1024"}]}},
  {"uid": "nc", "license": {"label": "CC Attribution-NonCommercial"},
   "archives": {"gltf": {"size": 5}}},
  {"uid": "ncsa",
   "license": {"label": "CC Attribution-NonCommercial-ShareAlike"},
   "archives": {"gltf": {"size": 5}}},
  {"uid": "ncnd",
   "license": {"label": "CC Attribution-NonCommercial-NoDerivs"},
   "archives": {"gltf": {"size": 5}}},
  {"uid": "own", "license": {"label": "Free Standard"},
   "archives": {"gltf": {"size": 5}}},
  {"uid": "none", "license": null, "archives": null},
  {"uid": "adult", "license": {"label": "CC Attribution"},
   "isAgeRestricted": true, "archives": {"gltf": {"size": 5}}}]})";

constexpr const char *kSfRest = R"({"cursors": {"next": null}, "results": [
  {"uid": "stool", "name": "Stool", "license": {"label": "CC0 Public Domain"},
   "archives": {"gltf": {"size": 6}}, "user": {"username": "ben"}}]})";

class PhantomSketchfabTest : public ::testing::Test {
protected:
  void SetUp() override {
    web.get("/v3/.+", [this](const PhHttpServer::Request &request,
                             PhHttpServer::Reply &reply) {
      ++answers;
      asked = request;
      if (request.path == "/v3/search")
        reply.set(200, request.param("cursor").empty() ? kSfList : kSfRest,
                  "application/json");
      else if (request.path == "/v3/categories")
        reply.set(200, R"({"results": [
          {"slug": "weapons-military", "name": "Weapons & Military"},
          {"slug": "architecture", "name": "Architecture"}]})",
                  "application/json");
      else if (request.header("Authorization") != "Token mine")
        reply.set(401, "{}", "application/json");
      else if (request.path == "/v3/models/chair/download")
        reply.set(200,
                  R"({"gltf": {"url": "https://s3/chair?signed", "size": 7}})",
                  "application/json");
      else
        reply.set(200, R"({"usdz": {"url": "https://s3/x"}})",
                  "application/json");
    });
    ASSERT_TRUE(web.start(PhEndpoint(PhIpAddress::loopback(), 0)));
    signIn("mine");
  }
  void signIn(const std::string &token) {
    site = std::make_unique<PhSketchfab>(
        "http://127.0.0.1:" + std::to_string(web.port()), "", token);
  }

  PhHttpServer web;
  std::atomic<int> answers{0};
  PhHttpServer::Request asked;
  std::unique_ptr<PhSketchfab> site;
  std::string error;
};

TEST_F(PhantomSketchfabTest, OnlyWhatAnyWorkMayUseIsFound) {
  PhOnlineAssetPage page;
  ASSERT_TRUE(site->search({.words = "old & new", .limit = 1}, {}, page, error))
      << error;
  EXPECT_EQ(asked.param("q"), "old & new");
  EXPECT_EQ(asked.param("downloadable"), "true");
  EXPECT_EQ(asked.header("Authorization"), "") << "a search is anybody's";
  EXPECT_EQ(page.total, 0u) << "the site does not say";
  EXPECT_EQ(page.next, 24u);
  ASSERT_EQ(page.assets.size(), 1u);
  const PhOnlineAsset &chair = page.assets[0];
  EXPECT_EQ(chair.id, "chair");
  EXPECT_EQ(chair.tags, Names{"old"});
  EXPECT_EQ(chair.picture, "https://cdn/256");
  EXPECT_EQ(chair.origin.provider, "Sketchfab");
  EXPECT_EQ(chair.origin.authors, Names{"Ann"});
  EXPECT_EQ(chair.origin.license, "CC-BY-4.0");
  EXPECT_EQ(chair.origin.licenseUrl,
            "https://creativecommons.org/licenses/by/4.0/");
  EXPECT_EQ(chair.origin.url, "https://sketchfab.com/3d-models/chair");

  // A page is filled from as many answers as it takes.
  page = {};
  answers = 0;
  ASSERT_TRUE(site->search({}, {}, page, error)) << error;
  EXPECT_EQ(answers, 2);
  EXPECT_EQ(asked.param("sort_by"), "-likeCount");
  EXPECT_EQ(asked.param("cursor"), "24");
  EXPECT_EQ(page.next, 0u);
  ASSERT_EQ(page.assets.size(), 2u);
  EXPECT_EQ(page.assets[1].origin.authors, Names{"ben"});
  EXPECT_EQ(page.assets[1].origin.license, "CC0-1.0");
}

TEST_F(PhantomSketchfabTest, WhoAgreedToItFindsNonCommercialModelsToo) {
  PhOnlineAssetPage page;
  ASSERT_TRUE(
      site->search({.limit = 1, .withRestricted = true}, {}, page, error))
      << error;
  ASSERT_EQ(page.assets.size(), 3u);
  EXPECT_EQ(page.assets[0].id, "chair");
  EXPECT_FALSE(page.assets[0].origin.isNonCommercial);
  EXPECT_EQ(page.assets[1].id, "nc");
  EXPECT_EQ(page.assets[1].origin.license, "CC-BY-NC-4.0");
  EXPECT_EQ(page.assets[2].id, "ncsa");
  EXPECT_EQ(page.assets[2].origin.license, "CC-BY-NC-SA-4.0");
  for (const size_t i : {1, 2}) {
    EXPECT_TRUE(page.assets[i].origin.isNonCommercial);
    EXPECT_FALSE(page.assets[i].origin.isProtected);
  }
  const PhRestrictedLicense license = site->restrictedLicense();
  EXPECT_FALSE(license.name.empty());
  EXPECT_FALSE(license.version.empty());
  EXPECT_FALSE(license.terms.empty());
  EXPECT_TRUE(license.isNonCommercial);
  EXPECT_FALSE(license.isProtected);
}

TEST_F(PhantomSketchfabTest, ItsModelsAreSortedAndFiltered) {
  PhOnlineAssetPage page;
  ASSERT_TRUE(site->search({.words = "chair",
                            .category = "architecture",
                            .license = "CC-BY-SA-4.0",
                            .sort = PhOnlineAssetSort::Newest},
                           {}, page, error))
      << error;
  EXPECT_EQ(asked.param("categories"), "architecture");
  EXPECT_EQ(asked.param("license"), "by-sa");
  EXPECT_EQ(asked.param("sort_by"), "-publishedAt");
  ASSERT_TRUE(
      site->search({.words = "chair", .sort = PhOnlineAssetSort::Relevance}, {},
                   page, error));
  EXPECT_FALSE(asked.params.contains("sort_by"));
  EXPECT_FALSE(asked.params.contains("license"));
  EXPECT_EQ(namesOf(*site, {}, error),
            (Names{"Architecture", "Weapons & Military"}));

  const auto licenses = site->licenses();
  ASSERT_EQ(licenses.size(), 5u);
  EXPECT_EQ(std::ranges::count_if(licenses,
                                  [](const PhOnlineAssetLicense &each) {
                                    return each.isRestricted;
                                  }),
            2);
  EXPECT_FALSE(site->hasRealSizes());
  EXPECT_NE(PhTypeRegistry::findType(site->settingsSection()), nullptr);
}

TEST_F(PhantomSketchfabTest, AModelIsGivenToWhoHasAnAccount) {
  PhOnlineAssetPage page;
  ASSERT_TRUE(site->search({}, {}, page, error)) << error;
  std::vector<PhOnlineAssetVariant> all;
  ASSERT_TRUE(site->variants(page.assets.at(0), {}, all, error)) << error;
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].size(), 5);
  ASSERT_EQ(all[0].files.size(), 1u);
  EXPECT_TRUE(all[0].files[0].isArchive);

  const PhOnlineAssetFile unlocated = all[0].files[0];
  PhOnlineAssetFile file = unlocated;
  ASSERT_TRUE(site->locate(file, {}, error)) << error;
  EXPECT_EQ(file.url, "https://s3/chair?signed");
  EXPECT_EQ(file.size, 7);
  // The files are at another host, which is not to learn the token.
  for (const auto &[name, value] : site->headers())
    EXPECT_EQ(value.find("mine"), std::string::npos) << name;

  file.url = "https://site/v3/models/other/download";
  EXPECT_FALSE(site->locate(file, {}, error));
  EXPECT_NE(error.find("no glTF"), std::string::npos) << error;

  signIn("wrong");
  file = unlocated;
  EXPECT_FALSE(site->locate(file, {}, error));
  EXPECT_NE(error.find("does not know the API token"), std::string::npos)
      << error;
  EXPECT_EQ(error.find("wrong"), std::string::npos) << error;

  answers = 0;
  signIn("");
  EXPECT_FALSE(site->locate(file, {}, error));
  EXPECT_NE(error.find("Settings > Online Assets"), std::string::npos) << error;
  EXPECT_EQ(answers, 0);
}

TEST_F(PhantomSketchfabTest, TheSceneIsUnpackedWithoutItsLicence) {
  PhOnlineAssetVariant variant;
  variant.main = "scene.gltf";
  for (const char *path :
       {"license.txt", "scene.bin", "scene.gltf", "textures/a.png"}) {
    PhOnlineAssetFile file;
    file.path = path;
    variant.files.push_back(file);
  }
  site->unpacked(variant);
  EXPECT_EQ(variant.files.size(), 3u);
  EXPECT_EQ(variant.main, "scene.gltf");
  variant.files.resize(1);
  site->unpacked(variant);
  EXPECT_TRUE(variant.files.empty());
}

// The real sites, asked only when told to: PH_TEST_ASSET_SITES is the program's
// name to give them. One of each kind, in the smallest size.
class PhantomOnlineAssetsLiveTest : public ::testing::Test {
protected:
  void SetUp() override {
    const auto named = PhEnvironment::get("PH_TEST_ASSET_SITES");
    if (!named || named->empty())
      GTEST_SKIP() << "PH_TEST_ASSET_SITES is not set";
    agent = *named;
    namespace fs = std::filesystem;
    PhEngineConfig config;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(engine().initialize(config));
    top = fs::temp_directory_path() /
          (std::string("PhantomOnlineAssetsLive_") +
           ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(top);
    fs::create_directories(top / "assets");
    const std::string root = PhFilePath::toUtf8(top);
    ASSERT_TRUE(PhProject::create(root, "Live"));
    ASSERT_NE(engine().openProject(root), nullptr);
  }
  void TearDown() override {
    if (top.empty())
      return;
    engine().closeProject();
    engine().finalize();
    std::filesystem::remove_all(top);
  }

  static PhEngine &engine() { return PhEngine::instance(); }
  static PhAssetSourceServer &server() {
    return engine().getSubsystem<PhAssetSourceServer>();
  }
  std::shared_ptr<PhResource> add(const std::string &site,
                                  const PhOnlineAssetQuery &query) {
    std::string error;
    const auto page = server().search(site, query, {}, error);
    EXPECT_FALSE(page.assets.empty()) << error;
    if (page.assets.empty())
      return nullptr;
    const PhOnlineAsset &asset = page.assets.front();
    EXPECT_NE(server().picture(site, asset, {}), "") << asset.picture;
    const auto all = server().variants(site, asset, {}, error);
    EXPECT_FALSE(all.empty()) << error;
    if (all.empty())
      return nullptr;
    const auto download =
        server().download(site, asset, all.front(), {}, {}, error);
    EXPECT_NE(download, nullptr) << error;
    if (!download)
      return nullptr;
    const std::string path = server().bring(*download, error);
    EXPECT_NE(path, "") << error;
    EXPECT_EQ(server().findBrought(asset, all.front()), path);
    const auto resource =
        engine().getSubsystem<PhAssetServer>().openAsset(path);
    EXPECT_NE(resource, nullptr) << path;
    if (resource)
      EXPECT_TRUE(resource->waitLoaded(std::chrono::seconds(30))) << path;
    return resource;
  }
  // Every order and the first category of each kind have something.
  void expectFilters(const std::string &site) {
    const PhAssetSourceInfo info = server().sources().at(0);
    std::string error;
    for (const PhOnlineAssetSort sort : info.sorts)
      EXPECT_FALSE(server()
                       .search(site, {.sort = sort, .limit = 1}, {}, error)
                       .assets.empty())
          << static_cast<int>(sort) << ": " << error;
    for (const PhOnlineAssetKind kind : info.kinds) {
      const auto all = server().categories(site, kind, {}, error);
      ASSERT_FALSE(all.empty()) << error;
      EXPECT_FALSE(
          server()
              .search(site, {.kind = kind, .category = all[0].id}, {}, error)
              .assets.empty())
          << all[0].id << ": " << error;
    }
    for (const PhOnlineAssetLicense &license : info.licenses) {
      const auto page = server().search(
          site, {.license = license.id, .withRestricted = true}, {}, error);
      EXPECT_FALSE(page.assets.empty()) << license.id << ": " << error;
      for (const PhOnlineAsset &asset : page.assets)
        EXPECT_EQ(asset.origin.license, license.id);
    }
  }
  void addOneOfEach(const std::string &site) {
    EXPECT_NE(add(site, {.kind = PhOnlineAssetKind::Model, .limit = 1}),
              nullptr);
    EXPECT_NE(add(site, {.kind = PhOnlineAssetKind::Environment, .limit = 1}),
              nullptr);
    const auto material = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
        add(site, {.kind = PhOnlineAssetKind::Material, .limit = 1}));
    ASSERT_NE(material, nullptr);
    EXPECT_TRUE(material->baseColorMap());
    EXPECT_TRUE(material->normalMap());
    EXPECT_TRUE(material->metalnessRoughnessMap());
  }

  std::string agent;
  std::filesystem::path top;
};

TEST_F(PhantomOnlineAssetsLiveTest, PolyHavenGivesAssetsThatOpen) {
  server().addSource(
      std::make_shared<PhPolyHaven>("https://api.polyhaven.com", agent));
  addOneOfEach(PhPolyHaven::kName);
  expectFilters(PhPolyHaven::kName);
  server().removeSource(PhPolyHaven::kName);
}

TEST_F(PhantomOnlineAssetsLiveTest, AmbientCgGivesAssetsThatOpen) {
  server().addSource(
      std::make_shared<PhAmbientCg>("https://ambientcg.com", agent));
  addOneOfEach(PhAmbientCg::kName);
  expectFilters(PhAmbientCg::kName);
  const auto fence = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      add(PhAmbientCg::kName,
          {.words = "metal walkway", .kind = PhOnlineAssetKind::Material}));
  ASSERT_NE(fence, nullptr);
  EXPECT_FLOAT_EQ(fence->alphaCutoff(), 0.5f);
  server().removeSource(PhAmbientCg::kName);
}

TEST_F(PhantomOnlineAssetsLiveTest, BlendKitGivesModelsThatOpen) {
  server().addSource(
      std::make_shared<PhBlendKit>("https://www.blendkit.com", agent));
  const auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      add(PhBlendKit::kName, {.words = "modular fort"}));
  ASSERT_NE(model, nullptr);
  EXPECT_FALSE(model->meshes().empty());
  EXPECT_FALSE(model->textures().empty());
  std::string error;
  const auto both = server().search(
      PhBlendKit::kName, {.words = "chair", .withRestricted = true}, {}, error);
  const auto isProtected = [](const PhOnlineAsset &asset) {
    return asset.origin.isProtected;
  };
  EXPECT_TRUE(std::ranges::any_of(both.assets, isProtected)) << error;
  EXPECT_FALSE(std::ranges::all_of(both.assets, isProtected));
  expectFilters(PhBlendKit::kName);
  server().removeSource(PhBlendKit::kName);
}

// A model only with PH_TEST_SKETCHFAB_TOKEN, the API token of an account.
TEST_F(PhantomOnlineAssetsLiveTest, SketchfabGivesModelsThatOpen) {
  const std::string token =
      PhEnvironment::get("PH_TEST_SKETCHFAB_TOKEN").value_or("");
  server().addSource(
      std::make_shared<PhSketchfab>("https://api.sketchfab.com", agent, token));
  std::string error;
  const auto page =
      server().search(PhSketchfab::kName, {.words = "chair"}, {}, error);
  EXPECT_GT(page.assets.size(), 24u) << error;
  EXPECT_GT(page.next, 24u);
  if (!page.assets.empty())
    EXPECT_NE(server().picture(PhSketchfab::kName, page.assets[0], {}), "");
  const auto isNonCommercial = [](const PhOnlineAsset &asset) {
    return asset.origin.isNonCommercial;
  };
  EXPECT_TRUE(std::ranges::none_of(page.assets, isNonCommercial));
  const auto both =
      server().search(PhSketchfab::kName,
                      {.words = "chair", .withRestricted = true}, {}, error);
  EXPECT_TRUE(std::ranges::any_of(both.assets, isNonCommercial)) << error;
  EXPECT_FALSE(std::ranges::all_of(both.assets, isNonCommercial));
  if (!token.empty()) {
    const auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
        add(PhSketchfab::kName, {.words = "chair"}));
    ASSERT_NE(model, nullptr);
    EXPECT_FALSE(model->meshes().empty());
  }
  expectFilters(PhSketchfab::kName);
  server().removeSource(PhSketchfab::kName);
}

} // namespace
