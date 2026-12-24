// Setting a show up where it runs: what the page may change, that the next
// start has it, that the show itself does not, and that nothing else can be
// reached.

#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhObjectRegistry.hpp>
#include <network/PhHttpClient.hpp>
#include <os/PhFilePath.hpp>
#include <output/PhOutputBindings.hpp>
#include <output/PhSiteSetup.hpp>
#include <resource/output/PhWindowOutputResource.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhEdgeBlendLayerComponent.hpp>
#include <scene/composite/components/PhOutputLayerComponent.hpp>
#include <scene/composite/components/PhWarpLayerComponent.hpp>
#include <serialization/PhArchive.hpp>
#include <settings/PhSettingsServer.hpp>
#include <PhProject.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

#include "../PhTestDirectories.hpp"
#include <gtest/gtest.h>

namespace {
namespace fs = std::filesystem;

class PhSiteSetupTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::instance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  // A show with a screen, and on its canvas a warp and an edge blend.
  void SetUp() override {
    root = phTestFile("project");
    ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Show"));
    auto &engine = PhEngine::instance();
    ASSERT_NE(engine.openProject(PhFilePath::toUtf8(root)), nullptr);
    auto &assets = engine.getSubsystem<PhAssetServer>();
    const std::string screen =
        PhFilePath::toUtf8(root / "assets" / "Screen.asset");
    scenePath = PhFilePath::toUtf8(root / "assets" / "Main.asset");
    ASSERT_TRUE(assets.createAsset("WindowOutputResource", screen));
    ASSERT_TRUE(assets.createAsset("SceneComposite", scenePath));
    const auto device = std::dynamic_pointer_cast<PhWindowOutputResource>(
        assets.openAsset(screen));
    ASSERT_NE(device, nullptr);
    deviceId = device->id();
    ASSERT_FALSE(scenes().openSceneAsset(scenePath).empty());
    inScene([&](PhSceneComposite &scene) {
      auto *canvas = scene.rootLayer()->addChild(
          std::make_unique<PhLayer>("Projector Left"));
      canvas->setSize({1920.0f, 1080.0f});
      canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
      auto output = std::make_shared<PhOutputLayerComponent>();
      output->setTarget(device);
      canvas->addComponent(output);
      auto *wall = canvas->addChild(std::make_unique<PhLayer>("Wall"));
      wall->setSize({1600.0f, 900.0f});
      auto warp = std::make_shared<PhWarpLayerComponent>();
      warpId = warp->id();
      wall->addComponent(warp);
      auto *edge = canvas->addChild(std::make_unique<PhLayer>("Overlap"));
      auto blend = std::make_shared<PhEdgeBlendLayerComponent>();
      blend->setWidthLeft(0.1f);
      blendId = blend->id();
      edge->addComponent(blend);
    });
    ASSERT_TRUE(scenes().saveSceneAsset(scenePath));
    PhSettingsServer::section<PhSiteSettings>()->changes.clear();
  }
  void TearDown() override {
    PhEngine::instance().closeProject(PhUnsavedChanges::Discard);
    PhSettingsServer::section<PhSiteSettings>()->changes.clear();
    PhSettingsServer::section<PhOutputBindings>()->bindings.clear();
  }

  static PhSceneServer &scenes() {
    return PhEngine::instance().getSubsystem<PhSceneServer>();
  }
  template <typename Work> void inScene(Work &&work) {
    const auto runtime =
        scenes().findRuntimeForSceneId(scenes().openSceneAsset(scenePath));
    ASSERT_NE(runtime, nullptr);
    ASSERT_TRUE(runtime->runTaskSync(
        [&](PhScene &scene) { work(static_cast<PhSceneComposite &>(scene)); }));
  }
  // The project closed and opened, as by starting again.
  void startAgain() {
    auto &engine = PhEngine::instance();
    engine.closeProject(PhUnsavedChanges::Discard);
    ASSERT_NE(engine.openProject(PhFilePath::toUtf8(root)), nullptr);
  }
  template <typename T> static T *found(const std::string &id) {
    return dynamic_cast<T *>(PhObjectRegistry::find(id).get());
  }
  std::string fileOf(const std::string &name) const {
    std::ifstream in(root / "assets" / name, std::ios::binary);
    return {std::istreambuf_iterator<char>(in),
            std::istreambuf_iterator<char>()};
  }

  // `warp` as described, with its first point elsewhere.
  static PhArchive moved(PhArchive warp, double x, double y) {
    PhArchive &point = warp["controlPoints"].elements()[0];
    point["x"] = x;
    point["y"] = y;
    return warp;
  }

  fs::path root;
  std::string scenePath, deviceId, warpId, blendId;
};
} // namespace

TEST_F(PhSiteSetupTest, ListsWhatThereIsToSetUp) {
  inScene([](PhSceneComposite &) {});
  const PhSiteSetup setup;
  PhArchive all = setup.describe();
  ASSERT_EQ(all["outputs"].size(), 1u);
  PhArchive &output = all["outputs"].elements()[0];
  EXPECT_EQ(output["id"].asString(), deviceId);
  EXPECT_EQ(output["name"].asString(), "Screen");
  EXPECT_EQ(output["screen"].asString(), "Primary display");
  EXPECT_GE(output["options"].size(), 1u);
  EXPECT_FALSE(output["isChanged"].asBool());
  ASSERT_EQ(all["shapes"].size(), 1u);
  PhArchive &shape = all["shapes"].elements()[0];
  EXPECT_EQ(shape["id"].asString(), warpId);
  EXPECT_EQ(shape["name"].asString(), "Wall");
  EXPECT_EQ(shape["size"]["x"].asDouble(), 1600.0);
  EXPECT_EQ(shape["warp"]["controlPoints"].size(), 4u);
  EXPECT_EQ(shape["warp"]["grid"]["x"].asInt(), 2);
  ASSERT_EQ(all["blends"].size(), 1u);
  EXPECT_NEAR(all["blends"].elements()[0]["widthLeft"].asDouble(), 0.1, 1e-6);
  EXPECT_TRUE(all["sound"]["devices"].isArray());
}

TEST_F(PhSiteSetupTest, TheNextStartHasItAndTheShowDoesNot) {
  const std::string scene = fileOf("Main.scene"), screen = fileOf("Screen.res");
  std::string why;
  {
    PhSiteSetup setup;
    const PhArchive warp = setup.describe()["shapes"].elements()[0]["warp"];
    // Dragged there, and then let go of.
    EXPECT_TRUE(setup.set(warpId, "warp", moved(warp, 0.3, 0.3), false, why));
    EXPECT_TRUE(PhSettingsServer::section<PhSiteSettings>()->changes.empty());
    EXPECT_TRUE(setup.set(warpId, "warp", moved(warp, 0.2, 0.1), true, why))
        << why;
    EXPECT_TRUE(setup.set(blendId, "widthRight", 0.25, true, why)) << why;
    EXPECT_TRUE(setup.set(deviceId, "screen", "Projector 7", true, why)) << why;
    EXPECT_TRUE(setup.set(deviceId, "windowSize",
                          PhArchive::object({{"x", 640}, {"y", 360}}), true,
                          why))
        << why;
    EXPECT_NEAR(
        found<PhWarpLayerComponent>(warpId)->warp().controlPoint(0, 0).x(),
        0.2f, 1e-6f);
    EXPECT_TRUE(setup.describe()["shapes"].elements()[0]["isChanged"].asBool());
  }
  startAgain();
  EXPECT_EQ(fileOf("Main.scene"), scene);
  EXPECT_EQ(fileOf("Screen.res"), screen);

  // Without it the show is as it came.
  ASSERT_FALSE(scenes().openSceneAsset(scenePath).empty());
  EXPECT_EQ(found<PhWarpLayerComponent>(warpId)->warp().controlPoint(0, 0).x(),
            0.0f);
  startAgain();

  PhSiteSetup setup;
  ASSERT_FALSE(scenes().openSceneAsset(scenePath).empty());
  auto *warp = found<PhWarpLayerComponent>(warpId);
  ASSERT_NE(warp, nullptr);
  EXPECT_NEAR(warp->warp().controlPoint(0, 0).x(), 0.2f, 1e-6f);
  EXPECT_NEAR(warp->warp().controlPoint(0, 0).y(), 0.1f, 1e-6f);
  EXPECT_NEAR(found<PhEdgeBlendLayerComponent>(blendId)->widthRight(), 0.25f,
              1e-6f);
  auto *device = found<PhWindowOutputResource>(deviceId);
  ASSERT_NE(device, nullptr);
  EXPECT_EQ(device->screenName(), "Projector 7");
  EXPECT_EQ(device->windowSize(), PhVector2i(640, 360));

  setup.reset(warpId);
  setup.reset(deviceId);
  EXPECT_NEAR(warp->warp().controlPoint(0, 0).x(), 0.0f, 1e-6f);
  EXPECT_EQ(device->screenName(), "");
  EXPECT_EQ(device->windowSize(), PhVector2i(1920, 1080));
  ASSERT_EQ(PhSettingsServer::section<PhSiteSettings>()->changes.size(), 1u);
  EXPECT_EQ(PhSettingsServer::section<PhSiteSettings>()->changes[0].target,
            blendId);
}

TEST_F(PhSiteSetupTest, NothingElseIsReachedThroughIt) {
  PhSiteSetup setup;
  std::string why;
  std::string canvasId;
  inScene([&](PhSceneComposite &scene) {
    canvasId = scene.rootLayer()->children()[0]->id();
  });
  EXPECT_FALSE(setup.set(canvasId, "opacity", 0.0, true, why));
  EXPECT_NE(why, "");
  EXPECT_FALSE(setup.set(warpId, "enabled", false, true, why));
  EXPECT_FALSE(setup.set(deviceId, "name", "Mine", true, why));
  EXPECT_FALSE(setup.set(canvasId, "deviceId", "card", true, why));
  EXPECT_FALSE(setup.set(canvasId, "screen", "Projector", true, why));
  EXPECT_FALSE(setup.set("sound", "sampleRate", 8000, true, why));
  EXPECT_FALSE(setup.set("none", "warp", 1, true, why));
  // A value that is none.
  EXPECT_FALSE(setup.set(deviceId, "windowSize", "large", true, why));
  EXPECT_TRUE(PhSettingsServer::section<PhSiteSettings>()->changes.empty());
  // Nor by a settings file.
  PhSettingsServer::section<PhSiteSettings>()->changes = {
      {warpId, "enabled", "false"}, {warpId, "warp", "{"}};
  const PhSiteSetup another;
  EXPECT_TRUE(found<PhWarpLayerComponent>(warpId)->isEnabled());
}

TEST_F(PhSiteSetupTest, ThePageIsForThisMachineAlone) {
  inScene([](PhSceneComposite &) {});
  PhSiteSetup setup;
  std::string why;
  const std::string address = setup.serve(why);
  ASSERT_FALSE(address.empty()) << why;
  EXPECT_EQ(setup.serve(why), address);
  const auto [server, path] = phSplitUrl(address);

  // From another thread, as a browser is, while the engine's goes on.
  const auto ask = [&](auto &&work) {
    PhHttpClient::Response response;
    std::atomic<bool> done = false;
    std::thread browser([&] {
      PhHttpClient client(server);
      response = work(client);
      done = true;
    });
    while (!done)
      PhEngine::instance().update();
    browser.join();
    return response;
  };
  const auto page = ask([&](PhHttpClient &c) { return c.get(path); });
  EXPECT_EQ(page.status, 200);
  EXPECT_NE(page.body.find("<html"), std::string::npos);
  EXPECT_EQ(ask([&](PhHttpClient &c) { return c.get("/"); }).status, 404);
  EXPECT_EQ(ask([&](PhHttpClient &c) {
              return c.post(path, "{}", "application/json",
                            {{"Origin", "http://example.com"}});
            }).status,
            403);

  const auto set = ask([&](PhHttpClient &c) {
    return c.post(path, "{\"set\":{\"target\":\"" + blendId +
                            "\",\"property\":\"widthTop\",\"value\":0.2,"
                            "\"keep\":true}}");
  });
  ASSERT_EQ(set.status, 200);
  PhArchive said = PhArchive::fromJson(set.body);
  EXPECT_FALSE(said.has("error")) << set.body;
  EXPECT_NEAR(said["state"]["blends"].elements()[0]["widthTop"].asDouble(), 0.2,
              1e-6);
  const auto refused = ask([&](PhHttpClient &c) {
    return c.post(path, "{\"set\":{\"target\":\"" + blendId +
                            "\",\"property\":\"name\",\"value\":\"x\"}}");
  });
  EXPECT_TRUE(PhArchive::fromJson(refused.body).has("error"));
}
