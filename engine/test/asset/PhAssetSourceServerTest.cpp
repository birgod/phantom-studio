// From an asset site into a project, with a site made up here.

#include "asset/PhAssetSourceServer.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetCredits.hpp"
#include "asset/PhAssetServer.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhHttpServer.hpp"
#include "os/PhFilePath.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "PhProject.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <utility>

#include <gtest/gtest.h>
#include <miniz.h>

namespace fs = std::filesystem;

namespace {

constexpr const char *kHello = "5d41402abc4b2a76b9719d911017c592"; // MD5

class Site : public PhAssetSource {
public:
  std::string name() const override { return "Site"; }
  std::string website() const override { return "https://example.com"; }
  std::vector<PhOnlineAssetKind> kinds() const override {
    return {PhOnlineAssetKind::Model};
  }
  PhHttpClient::Headers headers() const override {
    return {{"User-Agent", "Test"}};
  }
  bool search(const PhOnlineAssetQuery &, std::stop_token stop,
              PhOnlineAssetPage &page, std::string &error) override {
    isSearching = true;
    while (waits && !stop.stop_requested())
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (stop.stop_requested()) {
      error = "stopped";
      return false;
    }
    page.total = 1;
    page.assets.resize(1);
    return true;
  }
  bool variants(const PhOnlineAsset &, std::stop_token,
                std::vector<PhOnlineAssetVariant> &, std::string &) override {
    return true;
  }

  bool categories(std::optional<PhOnlineAssetKind> kind, std::stop_token,
                  std::vector<PhOnlineAssetCategory> &categories,
                  std::string &error) override {
    if (kind == PhOnlineAssetKind::Material) {
      error = "no answer";
      return false;
    }
    categories = {{"chairs", "Chairs"}};
    return true;
  }
  bool hasRealSizes() const override { return isMeasured; }

  void unpacked(PhOnlineAssetVariant &variant) const override {
    if (sorts)
      sorts(variant);
  }

  bool locate(PhOnlineAssetFile &file, std::stop_token,
              std::string &error) override {
    return !finds || finds(file, error);
  }

  std::function<void(PhOnlineAssetVariant &)> sorts;
  std::function<bool(PhOnlineAssetFile &, std::string &)> finds;
  bool isMeasured = true;
  std::atomic<bool> waits{false};
  std::atomic<bool> isSearching{false};
};

class PhAssetSourceServerTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    top = fs::temp_directory_path() /
          (std::string("PhAssetSourceServerTest_") +
           ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(top);
    fs::create_directories(top / "project" / "assets");
    ASSERT_TRUE(PhProject::create(text(top / "project"), "Show"));
    ASSERT_NE(PhEngine::instance().openProject(text(top / "project")), nullptr);

    web.get("/.+", [this](const PhHttpServer::Request &request,
                          PhHttpServer::Reply &reply) {
      ++asked;
      agent = request.header("User-Agent");
      std::ifstream in(top / "web" / request.path.substr(1), std::ios::binary);
      if (!in)
        return reply.set(404, "");
      const std::string content(std::istreambuf_iterator<char>(in), {});
      in.close();
      if (const auto happens = std::exchange(meanwhile, {}))
        happens();
      reply.set(200, content, "application/octet-stream");
    });
    ASSERT_TRUE(web.start(PhEndpoint(PhIpAddress::loopback(), 0)));
    fs::create_directories(top / "web");
    site = std::make_shared<Site>();
    server().addSource(site);
  }
  void TearDown() override {
    server().removeSource("Site");
    web.stop();
    PhEngine::instance().closeProject();
    fs::remove_all(top);
  }

  static PhAssetSourceServer &server() {
    return PhEngine::instance().getSubsystem<PhAssetSourceServer>();
  }
  static PhAssetServer &assets() {
    return PhEngine::instance().getSubsystem<PhAssetServer>();
  }
  static std::string text(const fs::path &path) {
    return PhFilePath::toUtf8(path);
  }
  static size_t downloadsLeft() {
    std::error_code none;
    const fs::path folder =
        PhFilePath::cacheRoot() / "online-assets" / "downloads";
    return static_cast<size_t>(std::distance(
        fs::directory_iterator(folder, none), fs::directory_iterator()));
  }

  // Has the site offer a file of this content.
  PhOnlineAssetFile offer(const std::string &path, const std::string &content) {
    std::ofstream(top / "web" / fs::path(path).filename(), std::ios::binary)
        << content;
    return {path, url(fs::path(path).filename().string()),
            static_cast<int64_t>(content.size()), ""};
  }
  PhOnlineAssetFile offerPicture(const std::string &path, const char *type) {
    const auto image = PhImage::createSolid(4, 4, PhColor(1.0f, 0.0f, 0.0f));
    const fs::path file = top / "web" / fs::path(path).filename();
    EXPECT_TRUE(PhWriteImage(text(file), *image)) << type;
    return {path, url(file.filename().string()),
            static_cast<int64_t>(fs::file_size(file)), ""};
  }
  static std::string bytesOf(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }
  std::string png(int width, const PhColor &color) {
    const fs::path file = top / "one.png";
    EXPECT_TRUE(
        PhWriteImage(text(file), *PhImage::createSolid(width, width, color)));
    return bytesOf(file);
  }
  PhOnlineAssetFile
  offerZip(const std::string &path,
           const std::vector<std::pair<std::string, std::string>> &files) {
    mz_zip_archive zip{};
    mz_zip_writer_init_heap(&zip, 0, 0);
    for (const auto &[name, content] : files)
      mz_zip_writer_add_mem(&zip, name.c_str(), content.data(), content.size(),
                            MZ_NO_COMPRESSION);
    void *made = nullptr;
    size_t size = 0;
    mz_zip_writer_finalize_heap_archive(&zip, &made, &size);
    PhOnlineAssetFile file =
        offer(path, std::string(static_cast<const char *>(made), size));
    file.isArchive = true;
    mz_free(made);
    mz_zip_writer_end(&zip);
    return file;
  }
  std::string url(const std::string &name) {
    return "http://127.0.0.1:" + std::to_string(web.port()) + "/" + name;
  }
  static PhOnlineAsset asset(PhOnlineAssetKind kind, const std::string &name) {
    PhOnlineAsset made;
    made.id = "the_id";
    made.name = name;
    made.kind = kind;
    made.origin = {"Site",       "the_id",  "", "https://example.com/the_id",
                   {"A. Maker"}, "CC0-1.0", ""};
    return made;
  }
  std::string add(const PhOnlineAsset &what,
                  const PhOnlineAssetVariant &variant) {
    std::string error;
    const auto download =
        server().download("Site", what, variant, {}, {}, error);
    EXPECT_NE(download, nullptr) << error;
    if (!download)
      return {};
    const std::string path = server().bring(*download, error);
    EXPECT_EQ(error, "");
    return path;
  }

  static std::vector<std::string> thingsBrought(PhOnlineAssetKind kind) {
    std::vector<std::string> paths;
    for (const PhBroughtAsset &each : server().brought())
      if (each.kind == kind)
        paths.push_back(PhFilePath::shorten(each.path));
    return paths;
  }

  fs::path top;
  PhHttpServer web;
  std::atomic<int> asked{0};
  std::function<void()> meanwhile; // as the next request is answered
  std::string agent;
  std::shared_ptr<Site> site;
};

TEST_F(PhAssetSourceServerTest, AnEnvironmentIsOneFileThatSaysWhereItIsFrom) {
  auto what = asset(PhOnlineAssetKind::Environment, "Sky");
  what.origin.isProtected = true;
  what.origin.isNonCommercial = true;
  const PhOnlineAssetVariant variant{
      "1k", {offerPicture("sky_1k.png", "png")}, "sky_1k.png", {}};
  EXPECT_EQ(server().findBrought(what, variant), "");
  const std::string path = add(what, variant);
  EXPECT_EQ(PhFilePath::shorten(path), "assets://Online Assets/sky_1k.asset");
  EXPECT_EQ(agent, "Test");

  // From its file, as the next run of the editor has it.
  const PhAsset saved = PhAsset::load(path);
  PhAssetOrigin origin = what.origin;
  origin.variant = "1k";
  origin.name = "Sky";
  EXPECT_EQ(saved.origin, origin);
  EXPECT_TRUE(saved.origin.isProtected);
  EXPECT_TRUE(saved.origin.isNonCommercial);
  EXPECT_EQ(PhFilePath::shorten(server().findBrought(what, variant)),
            PhFilePath::shorten(path));
  PhOnlineAssetVariant other = variant;
  other.name = "2k";
  EXPECT_EQ(server().findBrought(what, other), "");

  // It is still from there read again, and as a copy.
  ASSERT_TRUE(assets().reimport(path));
  EXPECT_EQ(PhAsset::load(path).origin, origin);
  const std::string copy = assets().copy(path, "assets://");
  EXPECT_EQ(PhAsset::load(copy).origin, origin);
  EXPECT_EQ(downloadsLeft(), 0u);
}

// Some sites say where a file is only when it is about to be fetched.
TEST_F(PhAssetSourceServerTest, AFileIsLocatedRightBeforeItIsFetched) {
  const auto what = asset(PhOnlineAssetKind::Environment, "Sky");
  PhOnlineAssetFile file = offerPicture("sky.png", "png");
  const std::string real = std::exchange(file.url, "later");
  const PhOnlineAssetVariant variant{"1k", {file}, "sky.png", {}};
  site->finds = [&](PhOnlineAssetFile &asked, std::string &) {
    EXPECT_EQ(asked.url, "later");
    asked.url = real;
    return true;
  };
  EXPECT_NE(add(what, variant), "");
  site->finds = [](PhOnlineAssetFile &, std::string &error) {
    error = "not for you";
    return false;
  };
  std::string error;
  EXPECT_EQ(server().download("Site", what, variant, {}, {}, error), nullptr);
  EXPECT_EQ(error, "not for you");
  EXPECT_EQ(downloadsLeft(), 0u);
}

TEST_F(PhAssetSourceServerTest, AModelBringsTheFilesItNames) {
  const std::string gltf = R"({"asset":{"version":"2.0"},
    "buffers":[{"uri":"Box.bin","byteLength":36}],
    "bufferViews":[{"buffer":0,"byteLength":36}],
    "accessors":[{"bufferView":0,"componentType":5126,"count":3,
                  "type":"VEC3","min":[0,0,0],"max":[1,1,0]}],
    "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
    "nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})";
  const auto what = asset(PhOnlineAssetKind::Model, "Box: 1/2");
  const PhOnlineAssetVariant variant{"1k",
                                     {offer("Box_1k.gltf", gltf),
                                      offer("Box.bin", std::string(36, '\0')),
                                      offerPicture("textures/box.png", "png")},
                                     "Box_1k.gltf",
                                     {}};
  const std::string path = add(what, variant);
  EXPECT_EQ(PhFilePath::shorten(path),
            "assets://Online Assets/Box_ 1_2/Box_ 1_2.asset");
  const fs::path folder = PhFilePath::resolve(path).parent_path();
  EXPECT_FALSE(fs::exists(folder / "Box_1k.asset"));
  EXPECT_TRUE(fs::exists(folder / "Box_ 1_2.gltf"));
  EXPECT_TRUE(fs::exists(folder / "Box.bin"));
  EXPECT_TRUE(fs::exists(folder / "textures" / "box.png"));
  EXPECT_EQ(PhFilePath::shorten(server().findBrought(what, variant)),
            PhFilePath::shorten(path));
  EXPECT_NE(assets().openAsset(path), nullptr);
  EXPECT_EQ(thingsBrought(PhOnlineAssetKind::Model),
            std::vector<std::string>{
                "assets://Online Assets/Box_ 1_2/Box_ 1_2.asset"});
}

// A triangle whose longest side is 400 of whatever its author had in mind, and
// one of 40.
TEST_F(PhAssetSourceServerTest, AModelOfUnknownSizeIsScaled) {
  const float corners[9] = {0, 0, 0, 200, 0, 0, 0, 100, 0};
  std::string gltf = R"({"asset":{"version":"2.0"},
    "buffers":[{"uri":"Box.bin","byteLength":36}],
    "bufferViews":[{"buffer":0,"byteLength":36}],
    "accessors":[{"bufferView":0,"componentType":5126,"count":3,
                  "type":"VEC3","min":[0,0,0],"max":[200,100,0]}],
    "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
    "nodes":[{"mesh":0,"scale":[2,2,2]}],"scenes":[{"nodes":[0]}],"scene":0})";
  PhOnlineAssetVariant variant{
      "1k",
      {offer("Box.gltf", gltf),
       offer("Box.bin", std::string(reinterpret_cast<const char *>(corners),
                                    sizeof(corners)))},
      "Box.gltf",
      {}};
  auto what = asset(PhOnlineAssetKind::Model, "Box");
  const auto bring = [&](std::optional<double> scale) {
    std::string error;
    const auto download =
        server().download("Site", what, variant, {}, {}, error);
    EXPECT_NE(download, nullptr) << error;
    if (!download)
      return std::pair(0.0f, std::string());
    return std::pair(download->longestSide(),
                     server().bring(*download, error, scale));
  };
  const auto scaleOf = [&](const std::string &path) {
    const auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
        assets().openAsset(path));
    EXPECT_NE(model, nullptr);
    if (!model)
      return 0.0f;
    EXPECT_TRUE(model->waitLoaded(std::chrono::seconds(30)));
    return model->scale();
  };

  // Not measured, from a site whose sizes are right.
  auto [side, path] = bring({});
  EXPECT_FLOAT_EQ(side, 0.0f);
  EXPECT_FLOAT_EQ(scaleOf(path), 1.0f);

  site->isMeasured = false;
  EXPECT_FALSE(server().sources().at(0).hasRealSizes);
  what.origin.id = "large";
  std::tie(side, path) = bring(0.005);
  EXPECT_FLOAT_EQ(side, 400.0f);
  // Of its .asset, along with where it is from.
  const PhAsset saved = PhAsset::load(path);
  EXPECT_EQ(saved.origin.id, "large");
  EXPECT_FLOAT_EQ(saved.overrides.value("scale", 0.0f), 0.005f);
  EXPECT_FLOAT_EQ(scaleOf(path), 0.005f);

  // One that is open has it at once.
  const auto open = assets().openAsset(path);
  EXPECT_TRUE(assets().setOverride(path, "scale", PhArchive(0.5)));
  EXPECT_FLOAT_EQ(scaleOf(path), 0.5f);
  EXPECT_FALSE(assets().setOverride("assets://none.asset", "scale", {}));
  ASSERT_TRUE(assets().reimport(path));
  EXPECT_FLOAT_EQ(PhAsset::load(path).overrides.value("scale", 0.0f), 0.5f);
  EXPECT_EQ(PhAsset::load(path).origin.id, "large");

  what.origin.id = "as it is";
  EXPECT_FLOAT_EQ(scaleOf(bring(1.0).second), 1.0f);
  EXPECT_FLOAT_EQ(PhAsset::load(server().findBrought(what, variant))
                      .overrides.value("scale", 0.0f),
                  0.0f)
      << "nothing was changed";

  // Not told, it goes by how large the thing would be.
  what.origin.id = "in centimetres";
  EXPECT_FLOAT_EQ(scaleOf(bring({}).second), 0.01f);
  what.origin.id = "in metres";
  gltf.replace(gltf.find("[2,2,2]"), 7, "[0.2,0.2,0.2]");
  variant.files[0] = offer("Box.gltf", gltf);
  std::tie(side, path) = bring({});
  EXPECT_FLOAT_EQ(side, 40.0f);
  EXPECT_FLOAT_EQ(scaleOf(path), 1.0f);
}

TEST_F(PhAssetSourceServerTest, ASiteSaysWhatItSortsItsThingsInto) {
  std::string error;
  const auto all =
      server().categories("Site", PhOnlineAssetKind::Model, {}, error);
  ASSERT_EQ(all.size(), 1u) << error;
  EXPECT_EQ(all[0].id, "chairs");
  EXPECT_EQ(all[0].name, "Chairs");
  EXPECT_TRUE(server()
                  .categories("Site", PhOnlineAssetKind::Material, {}, error)
                  .empty());
  EXPECT_EQ(error, "no answer");
  EXPECT_TRUE(server().categories("Other", {}, {}, error).empty());
  EXPECT_NE(error.find("Other is not here"), std::string::npos) << error;
}

TEST_F(PhAssetSourceServerTest, TheCreditsNameEachWorkOnce) {
  const fs::path project = top / "project";
  EXPECT_EQ(phAssetCredits(project), "");
  auto what = asset(PhOnlineAssetKind::Environment, "Sky");
  add(what, {"1k", {offerPicture("sky_1k.png", "png")}, "sky_1k.png", {}});
  add(what, {"2k", {offerPicture("sky_2k.png", "png")}, "sky_2k.png", {}});
  what = asset(PhOnlineAssetKind::Environment, "Dawn");
  what.origin.authors = {"Ann", "Ben"};
  what.origin.license = "CC-BY-NC-4.0";
  what.origin.licenseUrl = "https://example.com/by-nc";
  what.origin.isNonCommercial = true;
  add(what, {"1k", {offerPicture("dawn.png", "png")}, "dawn.png", {}});
  EXPECT_EQ(phAssetCredits(project),
            "Works by others that are used here.\n"
            "\nDawn, by Ann, Ben\n"
            "  From Site: https://example.com/the_id\n"
            "  Licence CC-BY-NC-4.0: https://example.com/by-nc\n"
            "  Not for commercial use\n"
            "\nSky, by A. Maker\n"
            "  From Site: https://example.com/the_id\n"
            "  Licence CC0-1.0\n");
}

TEST_F(PhAssetSourceServerTest, AMaterialIsMadeOfItsMaps) {
  const auto what = asset(PhOnlineAssetKind::Material, "Bricks");
  const PhOnlineAssetVariant variant{
      "1k",
      {offerPicture("bricks_diff.png", "png"),
       offerPicture("bricks_nor.png", "png"),
       offerPicture("bricks_arm.png", "png")},
      "",
      {{PhOnlineAssetMap::BaseColor, "bricks_diff.png"},
       {PhOnlineAssetMap::Normal, "bricks_nor.png"},
       {PhOnlineAssetMap::MetalnessRoughness, "bricks_arm.png"},
       {PhOnlineAssetMap::Occlusion, "bricks_arm.png"}}};
  const std::string path = add(what, variant);
  EXPECT_EQ(PhFilePath::shorten(path),
            "assets://Online Assets/Bricks/Bricks.asset");
  EXPECT_EQ(PhFilePath::shorten(server().findBrought(what, variant)),
            PhFilePath::shorten(path));
  EXPECT_EQ(
      thingsBrought(PhOnlineAssetKind::Material),
      std::vector<std::string>{"assets://Online Assets/Bricks/Bricks.asset"});

  // From its files.
  const std::string project = text(top / "project");
  PhEngine::instance().closeProject();
  ASSERT_NE(PhEngine::instance().openProject(project), nullptr);
  const auto material = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      assets().openAsset(path));
  ASSERT_NE(material, nullptr);
  EXPECT_TRUE(material->baseColorMap());
  EXPECT_TRUE(material->normalMap());
  EXPECT_TRUE(material->metalnessRoughnessMap());
  EXPECT_TRUE(material->geometryOcclusionMap());
  EXPECT_FALSE(material->emissionColorMap());
  EXPECT_FLOAT_EQ(material->baseMetalness(), 1.0f);
  EXPECT_FLOAT_EQ(material->specularRoughness(), 1.0f);

  // Another of the same name goes beside it.
  auto other = what;
  other.origin.id = "another";
  EXPECT_EQ(PhFilePath::shorten(add(other, variant)),
            "assets://Online Assets/Bricks 1/Bricks.asset");

  // Its maps alone are not the material.
  ASSERT_TRUE(assets().deleteAsset(path));
  EXPECT_EQ(server().findBrought(what, variant), "");
  EXPECT_NE(server().findBrought(other, variant), "");
}

TEST_F(PhAssetSourceServerTest, AFileThatIsNotWhatItShouldBeIsRefused) {
  const auto what = asset(PhOnlineAssetKind::Environment, "Sky");
  const PhOnlineAssetFile good = offer("a.png", "hello");
  const auto why = [&](PhOnlineAssetFile file) {
    std::string error;
    EXPECT_EQ(
        server().download("Site", what, {"1k", {file}, "", {}}, {}, {}, error),
        nullptr);
    EXPECT_EQ(downloadsLeft(), 0u);
    return error;
  };
  PhOnlineAssetFile file = good;
  file.md5 = std::string(32, '0');
  EXPECT_NE(why(file).find("MD5"), std::string::npos);
  for (const int64_t size : {4, 6}) {
    file = good;
    file.size = size;
    EXPECT_NE(why(file).find("as long as"), std::string::npos) << size;
  }
  file = good;
  file.url = url("missing.png");
  EXPECT_NE(why(file).find("404"), std::string::npos);
  file.url = "http://example.com/a.png";
  EXPECT_NE(why(file).find("https"), std::string::npos);

  const int before = asked;
  for (const char *path : {"../a.png", "/a.png", "C:/a.png", "x/../../a.png",
                           "..\\a.png", "x//a.png", ""}) {
    file = good;
    file.path = path;
    EXPECT_NE(why(file).find("cannot be written"), std::string::npos) << path;
  }
  EXPECT_EQ(asked, before);

  file = good;
  file.md5 = kHello;
  std::string error;
  int64_t received = 0;
  const auto download = server().download(
      "Site", what, {"1k", {file}, "", {}}, {},
      [&](int64_t now, int64_t total) {
        received = now;
        EXPECT_EQ(total, 5);
      },
      error);
  ASSERT_NE(download, nullptr) << error;
  EXPECT_EQ(received, 5);
  EXPECT_EQ(downloadsLeft(), 1u);
}

TEST_F(PhAssetSourceServerTest, AnArchiveGivesWhatIsWantedOfIt) {
  // As a site may have it: more than is wanted, maps one by one, and a path
  // that leads out of the folder.
  const auto what = asset(PhOnlineAssetKind::Material, "Fence");
  const PhOnlineAssetVariant variant{
      "1k",
      {offerZip("Fence.zip",
                {{"maps/", ""},
                 {"maps/F_Color.png", png(4, PhColor(1.0f, 0.0f, 0.0f))},
                 {"maps/F_Roughness.png", png(4, PhColor(0.4f, 0.4f, 0.4f))},
                 {"maps/F_Metalness.png", png(2, PhColor(0.8f, 0.8f, 0.8f))},
                 {"maps/F_Opacity.png", png(4, PhColor(0.2f, 0.2f, 0.2f))},
                 {"../evil.png", "evil"},
                 {"F.blend", "a scene"}})},
      "",
      {}};
  std::vector<std::string> seen;
  site->sorts = [&](PhOnlineAssetVariant &inside) {
    for (const PhOnlineAssetFile &file : inside.files)
      seen.push_back(file.path);
    std::erase_if(inside.files, [](const PhOnlineAssetFile &file) {
      return file.path == "F.blend";
    });
    inside.maps = {{PhOnlineAssetMap::BaseColor, "maps/F_Color.png"},
                   {PhOnlineAssetMap::Roughness, "maps/F_Roughness.png"},
                   {PhOnlineAssetMap::Metalness, "maps/F_Metalness.png"},
                   {PhOnlineAssetMap::Opacity, "maps/F_Opacity.png"}};
  };
  const std::string path = add(what, variant);
  EXPECT_EQ(seen, (std::vector<std::string>{"maps/F_Color.png",
                                            "maps/F_Roughness.png",
                                            "maps/F_Metalness.png",
                                            "maps/F_Opacity.png", "F.blend"}));
  EXPECT_EQ(downloadsLeft(), 0u);

  const fs::path folder = PhFilePath::resolve(path).parent_path();
  std::vector<std::string> pictures;
  for (const auto &entry : fs::recursive_directory_iterator(folder))
    if (entry.is_regular_file() && entry.path().extension() == ".png")
      pictures.push_back(entry.path().filename().string());
  std::ranges::sort(pictures);
  EXPECT_EQ(pictures, (std::vector<std::string>{"F_ColorOpacity.png",
                                                "F_MetalnessRoughness.png"}));
  PhImage image;
  ASSERT_TRUE(
      PhReadImage(text(folder / "maps" / "F_MetalnessRoughness.png"), image));
  EXPECT_EQ(image.width(), 4);
  EXPECT_NEAR(image.getPixel(3, 3).g, 0.4f, 0.01f);
  EXPECT_NEAR(image.getPixel(3, 3).b, 0.8f, 0.01f);
  ASSERT_TRUE(PhReadImage(text(folder / "maps" / "F_ColorOpacity.png"), image));
  EXPECT_NEAR(image.getPixel(0, 3).r, 1.0f, 0.01f);
  EXPECT_NEAR(image.getPixel(0, 3).a, 0.2f, 0.01f);
  const auto material = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      assets().openAsset(path));
  ASSERT_NE(material, nullptr);
  EXPECT_TRUE(material->baseColorMap());
  EXPECT_TRUE(material->metalnessRoughnessMap());
  EXPECT_FLOAT_EQ(material->alphaCutoff(), 0.5f);
}

TEST_F(PhAssetSourceServerTest, AnEnvironmentOutOfAnArchiveIsOneFile) {
  const auto what = asset(PhOnlineAssetKind::Environment, "Sky");
  const PhOnlineAssetVariant variant{
      "1k",
      {offerZip("Sky.zip",
                {{"readme.txt", "hello"},
                 {"Sky_HDR.png", png(4, PhColor(1.0f, 1.0f, 1.0f))}})},
      "Sky_HDR.png",
      {}};
  site->sorts = [](PhOnlineAssetVariant &inside) {
    inside.files.erase(inside.files.begin());
  };
  const std::string path = add(what, variant);
  EXPECT_EQ(PhFilePath::shorten(path), "assets://Online Assets/Sky_HDR.asset");
  EXPECT_EQ(PhFilePath::shorten(server().findBrought(what, variant)),
            PhFilePath::shorten(path));
}

TEST_F(PhAssetSourceServerTest, AnArchiveThatIsBrokenOrUselessIsRefused) {
  const auto what = asset(PhOnlineAssetKind::Material, "Fence");
  const auto why = [&](const PhOnlineAssetFile &file) {
    std::string error;
    EXPECT_EQ(
        server().download("Site", what, {"1k", {file}, "", {}}, {}, {}, error),
        nullptr);
    EXPECT_EQ(downloadsLeft(), 0u);
    return error;
  };
  PhOnlineAssetFile file = offer("none.zip", "hello");
  file.isArchive = true;
  EXPECT_NE(why(file).find("no archive"), std::string::npos);

  file = offerZip("wrong.zip", {{"a.png", "hello, this is all there is"}});
  std::string bytes = bytesOf(top / "web" / "wrong.zip");
  bytes[bytes.find("hello")] = 'j';
  file = offer("wrong.zip", bytes);
  file.isArchive = true;
  EXPECT_NE(why(file).find("cannot be unpacked"), std::string::npos);

  file = offerZip("useless.zip", {{"a.txt", "hello"}});
  site->sorts = [](PhOnlineAssetVariant &inside) { inside.files.clear(); };
  EXPECT_NE(why(file).find("nothing in it"), std::string::npos);

  file = offerZip("map.zip", {{"a.png", "hello"}});
  site->sorts = [](PhOnlineAssetVariant &inside) {
    inside.maps = {{PhOnlineAssetMap::Roughness, "a.png"}};
  };
  EXPECT_NE(why(file).find("no picture"), std::string::npos);
}

TEST_F(PhAssetSourceServerTest, APictureIsFetchedOnce) {
  auto what = asset(PhOnlineAssetKind::Model, "Box");
  EXPECT_EQ(server().picture("Site", what, {}), "");
  what.picture = offerPicture("box.png", "png").url;
  const std::string file = server().picture("Site", what, {});
  EXPECT_TRUE(fs::exists(PhFilePath::fromUtf8(file))) << file;
  EXPECT_EQ(server().picture("Site", what, {}), file);
  EXPECT_EQ(asked, 1);
  what.picture = url("missing.png");
  EXPECT_EQ(server().picture("Site", what, {}), "");
  // An address is asked for as it is written: some of Poly Haven's have this.
  offerPicture("16k+.png", "png");
  what.picture = url("16k%2B.png");
  EXPECT_NE(server().picture("Site", what, {}), "");
}

// Two that are fetched side by side may have the same one. The file of the
// first that comes is being read by then, and stays.
TEST_F(PhAssetSourceServerTest, APictureThatIsThereIsNotReplaced) {
  auto what = asset(PhOnlineAssetKind::Model, "Box");
  what.picture = offer("same.png", "the later").url;
  std::string there;
  meanwhile = [&] {
    offer("same.png", "the first");
    there = server().picture("Site", what, {});
  };
  const std::string file = server().picture("Site", what, {});
  EXPECT_EQ(asked, 2);
  EXPECT_NE(file, "");
  EXPECT_EQ(there, file);
  const fs::path kept = PhFilePath::fromUtf8(file);
  EXPECT_EQ(bytesOf(kept), "the first");
  for (const auto &entry : fs::directory_iterator(kept.parent_path()))
    EXPECT_NE(entry.path().extension(), ".part");
}

TEST_F(PhAssetSourceServerTest, ASourceThatGoesEndsWhatRunsInIt) {
  int changes = 0;
  const auto connection =
      server().changed().connect([&](const auto &) { ++changes; });
  ASSERT_EQ(server().sources().size(), 1u);
  EXPECT_EQ(server().sources()[0].website, "https://example.com");
  std::string error;
  EXPECT_EQ(server().search("Site", {}, {}, error).total, 1u);

  site->waits = true;
  site->isSearching = false;
  std::string stopped;
  std::jthread asking([&] { server().search("Site", {}, {}, stopped); });
  while (!site->isSearching)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  server().removeSource("Site");
  // Nobody holds it any more: its code may go.
  EXPECT_EQ(site.use_count(), 1);
  asking.join();
  EXPECT_EQ(stopped, "stopped");
  EXPECT_TRUE(server().sources().empty());
  EXPECT_EQ(server().search("Site", {}, {}, error).total, 0u);
  EXPECT_NE(error.find("Site is not here"), std::string::npos) << error;
  EXPECT_EQ(changes, 1);
  server().changed().disconnect(connection);
}

} // namespace
