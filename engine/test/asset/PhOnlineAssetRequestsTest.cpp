// Assets of an asset site for who names things, a script or an agent, by the
// tool that calls any method. With a site made up here.

#include "PhEngine.hpp"
#include "ai/PhMcpServer.hpp"
#include "ai/PhToolCatalog.hpp"
#include "asset/PhAssetSourceServer.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhCallerStop.hpp"
#include "core/PhImage.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhHttpServer.hpp"
#include "os/PhFilePath.hpp"
#include "PhProject.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

using Json = PhArchive;

class Site : public PhAssetSource {
public:
  std::string name() const override { return "Site"; }
  std::string website() const override { return "https://example.com"; }
  std::vector<PhOnlineAssetKind> kinds() const override {
    return {PhOnlineAssetKind::Environment, PhOnlineAssetKind::Material};
  }
  std::vector<PhOnlineAssetSort> sorts() const override {
    return {PhOnlineAssetSort::Newest, PhOnlineAssetSort::Name};
  }
  PhRestrictedLicense restrictedLicense() const override {
    return {"No Sale", "1", "https://example.com/terms", "", false, true};
  }
  std::vector<PhOnlineAssetLicense> licenses() const override {
    return {{"CC0-1.0", "CC0"}, {"NoSale", "No Sale", true}};
  }
  bool categories(std::optional<PhOnlineAssetKind>, std::stop_token,
                  std::vector<PhOnlineAssetCategory> &found,
                  std::string &) override {
    found = {{"skies", "Skies"}};
    return true;
  }
  bool search(const PhOnlineAssetQuery &query, std::stop_token,
              PhOnlineAssetPage &page, std::string &error) override {
    asked = query;
    if (query.words == "broken") {
      error = "no answer";
      return false;
    }
    PhOnlineAsset sky;
    sky.id = "sky";
    sky.name = "Sky";
    sky.kind = PhOnlineAssetKind::Environment;
    // A cut after 300 bytes is inside a character.
    sky.description = std::string(299, 'a') + "\u3042\u3044";
    sky.origin = {"Site",       "sky",     "", "https://example.com/sky",
                  {"A. Maker"}, "CC0-1.0", ""};
    PhOnlineAsset other = sky;
    other.id = "other";
    other.origin.isNonCommercial = true; // a site that does not listen
    page.assets = {sky, other};
    page.total = 5;
    return true;
  }
  bool variants(const PhOnlineAsset &, std::stop_token,
                std::vector<PhOnlineAssetVariant> &found,
                std::string &) override {
    found = sizes;
    return true;
  }

  std::vector<PhOnlineAssetVariant> sizes;
  PhOnlineAssetQuery asked;
};

class PhOnlineAssetRequestsTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    top = fs::temp_directory_path() /
          (std::string("PhOnlineAssetRequests_") +
           ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(top);
    fs::create_directories(top / "project" / "assets");
    ASSERT_TRUE(PhProject::create(text(top / "project"), "Show"));
    ASSERT_NE(PhEngine::instance().openProject(text(top / "project")), nullptr);

    ASSERT_TRUE(
        PhWriteImage(text(top / "sky.png"),
                     *PhImage::createSolid(4, 4, PhColor(1.0f, 0.0f, 0.0f))));
    std::ifstream in(top / "sky.png", std::ios::binary);
    const std::string content(std::istreambuf_iterator<char>(in), {});
    web.get("/.+", [this, content](const PhHttpServer::Request &,
                                   PhHttpServer::Reply &reply) {
      ++requests;
      while (isHeld)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      reply.set(200, content, "application/octet-stream");
    });
    ASSERT_TRUE(web.start(PhEndpoint(PhIpAddress::loopback(), 0)));

    site = std::make_shared<Site>();
    const std::string address =
        "http://127.0.0.1:" + std::to_string(web.port()) + "/sky.png";
    for (const char *size : {"1k", "2k"}) {
      const std::string file = std::string("sky_") + size + ".png";
      site->sizes.push_back(
          {size,
           {{file, address, static_cast<int64_t>(content.size()), ""}},
           file,
           {}});
    }
    sources().addSource(site);
    catalog.installReflectionTools();
  }
  void TearDown() override {
    isHeld = false;
    sources().removeSource("Site");
    web.stop();
    PhEngine::instance().closeProject();
    fs::remove_all(top);
  }

  static std::string text(const fs::path &path) {
    return PhFilePath::toUtf8(path);
  }
  static PhAssetSourceServer &sources() {
    return PhEngine::instance().getSubsystem<PhAssetSourceServer>();
  }

  // As an agent does it: from a thread that is not the engine's, which goes on
  // stepping meanwhile.
  Json call(const std::string &method, const Json &kwargs = Json::object()) {
    const Json args = Json::object({{"subsystem", "AssetSourceServer"},
                                    {"method", method},
                                    {"kwargs", kwargs}});
    auto answer = std::async(std::launch::async,
                             [&] { return catalog.call("object_call", args); });
    while (answer.wait_for(std::chrono::milliseconds(1)) !=
           std::future_status::ready)
      PhEngine::instance().update();
    return answer.get();
  }
  std::string errorOf(const std::string &method, const Json &kwargs) {
    try {
      const Json answer = call(method, kwargs);
      ADD_FAILURE() << answer.toJson();
    } catch (const std::exception &e) {
      return e.what();
    }
    return {};
  }
  static Json sky() {
    return Json::object({{"source", "Site"}, {"id", "sky"}});
  }
  void findSky() { call("find", Json::object({{"source", "Site"}})); }

  fs::path top;
  PhHttpServer web;
  std::atomic<int> requests{0};
  std::atomic<bool> isHeld{false};
  std::shared_ptr<Site> site;
  PhToolCatalog catalog;
};

} // namespace

TEST_F(PhOnlineAssetRequestsTest, WhatWaitsIsNotForTheEnginesThread) {
  const auto args = [](const char *method) {
    return Json::object(
        {{"subsystem", "AssetSourceServer"}, {"method", method}});
  };
  for (const char *method : {"find", "categoriesOf", "sizesOf", "add"})
    EXPECT_TRUE(catalog.isForAnyThread("object_call", args(method))) << method;
  EXPECT_FALSE(catalog.isForAnyThread("object_call", args("sources")));
  EXPECT_FALSE(catalog.isForAnyThread(
      "object_call",
      Json::object({{"subsystem", "AssetServer"}, {"method", "saveAssets"}})));
  EXPECT_TRUE(catalog.isReadOnly("object_call", args("find")));
  EXPECT_FALSE(catalog.isReadOnly("object_call", args("add")));
}

TEST_F(PhOnlineAssetRequestsTest, ASiteSaysWhatThereIsToChooseFrom) {
  const Json sources = call("sources");
  ASSERT_EQ(sources.size(), 1u) << sources.toJson();
  EXPECT_EQ(sources[0]["name"], "Site");
  EXPECT_EQ(sources[0]["kinds"].toJson(), R"(["Environment","Material"])");
  EXPECT_EQ(sources[0]["sorts"].toJson(), R"(["Newest","Name"])");
  ASSERT_EQ(sources[0]["licenses"].size(), 2u);
  EXPECT_EQ(sources[0]["licenses"][0]["id"], "CC0-1.0");
  EXPECT_EQ(sources[0]["licenses"][1]["isRestricted"], true);
  const Json categories =
      call("categoriesOf", Json::object({{"source", "Site"}}));
  ASSERT_EQ(categories.size(), 1u);
  EXPECT_EQ(categories[0]["id"], "skies");
}

TEST_F(PhOnlineAssetRequestsTest, WhatIsFoundAnyoneMayUse) {
  const Json page = call("find", Json::object({{"source", "Site"},
                                               {"words", "blue sky"},
                                               {"kind", "Environment"},
                                               {"category", "skies"},
                                               {"sort", "Name"},
                                               {"offset", 1},
                                               {"limit", 500}}));
  EXPECT_EQ(site->asked.words, "blue sky");
  EXPECT_EQ(site->asked.kind, PhOnlineAssetKind::Environment);
  EXPECT_EQ(site->asked.category, "skies");
  EXPECT_EQ(site->asked.sort, PhOnlineAssetSort::Name);
  EXPECT_EQ(site->asked.offset, 1u);
  EXPECT_EQ(site->asked.limit, 60u);
  EXPECT_FALSE(site->asked.withRestricted);
  ASSERT_EQ(page["assets"].size(), 1u) << page.toJson();
  const Json &asset = page["assets"][0];
  EXPECT_EQ(asset["id"], "sky");
  EXPECT_EQ(asset["kind"], "Environment");
  EXPECT_EQ(asset["origin"]["license"], "CC0-1.0");
  EXPECT_EQ(asset["origin"]["authors"][0], "A. Maker");
  EXPECT_EQ(asset["description"].asString(), std::string(299, 'a') + "...");
  EXPECT_EQ(page["total"], 5);
  EXPECT_EQ(page["next"], 3);
}

TEST_F(PhOnlineAssetRequestsTest, WhatCannotBeIsSaid) {
  const auto says = [](const std::string &error, const char *what) {
    EXPECT_NE(error.find(what), std::string::npos) << error;
  };
  const auto finding = [&](const char *key, const char *value) {
    Json args = Json::object({{"source", "Site"}});
    args[key] = value;
    return errorOf("find", args);
  };
  says(finding("license", "NoSale"), "by a person");
  says(finding("kind", "Chair"),
       "there is no 'Chair': there are Model, Material, Environment");
  says(finding("source", "Shop"), "there is no site 'Shop': there are Site");
  says(finding("words", "broken"), "no answer");

  findSky();
  Json args = sky();
  args["id"] = "other";
  says(errorOf("add", args), "'other' is not known: find() finds it first");
  args = sky();
  args["size"] = "8k";
  says(errorOf("add", args), "Sky is not there in '8k': there is 1k, 2k");
  PhEngine::instance().closeProject();
  says(errorOf("add", sky()), "no project is open");
  EXPECT_EQ(requests, 0);

  sources().removeSource("Site");
  says(finding("words", "sky"), "Settings > Plugins");
}

TEST_F(PhOnlineAssetRequestsTest, WhatIsAddedIsTheProjects) {
  findSky();
  const Json sizes = call("sizesOf", sky());
  ASSERT_EQ(sizes.size(), 2u) << sizes.toJson();
  EXPECT_EQ(sizes[0]["name"], "1k");
  EXPECT_GT(sizes[0]["bytes"].asInt(), 0);

  const Json added = call("add", sky());
  EXPECT_EQ(added["state"], "Added") << added.toJson();
  EXPECT_EQ(added["origin"]["variant"], "2k");
  EXPECT_EQ(added["path"], "assets://Online Assets/sky_2k.asset");
  const PhAsset saved =
      PhAsset::load(text(PhFilePath::resolve(added["path"].asString())));
  EXPECT_FALSE(saved.id.empty());
  EXPECT_EQ(added["assetId"].asString(), saved.id);
  EXPECT_EQ(added["typeName"].asString(), saved.typeName);
  EXPECT_EQ(saved.origin.provider, "Site");
  EXPECT_EQ(saved.origin.variant, "2k");
  EXPECT_EQ(requests, 1);

  // Not fetched again.
  const Json again = call("add", sky());
  EXPECT_EQ(again["state"], "AlreadyThere");
  EXPECT_EQ(again["path"], added["path"]);
  EXPECT_EQ(requests, 1);
}

TEST_F(PhOnlineAssetRequestsTest, ALongDownloadIsWaitedForInParts) {
  findSky();
  isHeld = true;
  Json args = sky();
  args["waitMs"] = 200;
  EXPECT_EQ(call("add", args)["state"], "Downloading");
  EXPECT_EQ(call("add", args)["state"], "Downloading");
  EXPECT_LE(requests, 1) << "the same one goes on";
  isHeld = false;
  args["waitMs"] = 30000;
  EXPECT_EQ(call("add", args)["state"], "Added");
  EXPECT_EQ(requests, 1);
}

TEST_F(PhOnlineAssetRequestsTest, ADownloadCanBeStopped) {
  findSky();
  isHeld = true;
  Json args = sky();
  args["waitMs"] = 200;
  EXPECT_EQ(call("add", args)["state"], "Downloading");
  auto letting = std::async(std::launch::async, [&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    isHeld = false;
  });
  EXPECT_EQ(call("stopAdding", sky()), true);
  letting.get();
  EXPECT_EQ(call("stopAdding", sky()), false);
  for (int i = 0; i < 20; ++i)
    PhEngine::instance().update();
  EXPECT_TRUE(sources().brought().empty());
}

// The person stops the agent that waits, or quits.
TEST_F(PhOnlineAssetRequestsTest, WhoHasGoneIsNotWaitedWith) {
  findSky();
  isHeld = true;
  std::stop_source gone;
  auto answer = std::async(std::launch::async, [&] {
    const PhCallerStop called(gone.get_token());
    return sources().add("Site", "sky", "", 0.0, 30000);
  });
  EXPECT_EQ(answer.wait_for(std::chrono::milliseconds(200)),
            std::future_status::timeout);
  gone.request_stop();
  // The engine does not step: its thread may be the one that waits for the
  // caller to end.
  EXPECT_EQ(answer.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_EQ(answer.get().state, PhOnlineAssetArrivalState::Downloading);
  EXPECT_FALSE(PhCallerStop::token().stop_possible());
  isHeld = false;
}

TEST_F(PhOnlineAssetRequestsTest, AProjectThatClosesStopsWhatIsOnItsWayToIt) {
  findSky();
  isHeld = true;
  Json args = sky();
  args["waitMs"] = 200;
  EXPECT_EQ(call("add", args)["state"], "Downloading");
  auto letting = std::async(std::launch::async, [&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    isHeld = false;
  });
  PhEngine::instance().closeProject();
  letting.get();
  EXPECT_EQ(call("stopAdding", sky()), false);
}

// A client that asks over HTTP is answered while the engine steps on.
TEST_F(PhOnlineAssetRequestsTest, AnMcpCallThatWaitsDoesNotStopTheEngine) {
  PhMcpServer mcp;
  ASSERT_TRUE(mcp.initialize());
  std::atomic<int> dispatched{0};
  mcp.setDispatcher([&](const std::function<void()> &task) {
    ++dispatched;
    task();
  });
  ASSERT_TRUE(mcp.serveHttp(0));
  const auto post = [&](const char *method) {
    PhHttpClient client("http://127.0.0.1:" + std::to_string(mcp.httpPort()));
    const Json arguments =
        Json::object({{"subsystem", "AssetSourceServer"},
                      {"method", method},
                      {"kwargs", std::string(method) == "find"
                                     ? Json::object({{"source", "Site"}})
                                     : Json::object()}});
    const Json message = Json::object(
        {{"jsonrpc", "2.0"},
         {"id", 1},
         {"method", "tools/call"},
         {"params",
          Json::object({{"name", "object_call"}, {"arguments", arguments}})}});
    const auto reply =
        client.post("/mcp", message.toJson(), "application/json");
    return Json::fromJson(reply.body)["result"];
  };
  const Json found = post("find");
  EXPECT_EQ(found["isError"], false) << found.toJson();
  EXPECT_NE(found["content"][0]["text"].asString().find("\"sky\""),
            std::string::npos);
  EXPECT_EQ(dispatched, 0);
  EXPECT_EQ(post("sources")["isError"], false);
  EXPECT_EQ(dispatched, 1);
  mcp.finalize();
}
