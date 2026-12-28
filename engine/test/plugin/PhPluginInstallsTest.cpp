// Plugins from the release, asked for from any thread: fetched without holding
// up the engine, and installed on its thread. With a release made up here.

#include "plugin/PhPluginInstalls.hpp"

#include "PhEngine.hpp"
#include "ai/PhToolCatalog.hpp"
#include "core/PhCallerStop.hpp"
#include "core/PhVersion.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhHttpServer.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhWebhookSignature.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPluginManifest.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <stop_token>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

class PhPluginInstallsTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    web.get("/plugins.json", [this](const PhHttpServer::Request &,
                                    PhHttpServer::Reply &reply) {
      reply.set(200,
                std::format(R"({{"commit": "{}", "plugins": [{{"id": "Lamp",
                  "name": "Lamp", "platforms": ["{}"], "size": {},
                  "url": "http://127.0.0.1:{}/Lamp.phplugin",
                  "sha256": "{}"}}]}})",
                            PhVersion::commit(),
                            PhPluginManifest::platformTag(), kContent.size(),
                            web.port(), phHexEncode(phSha256(kContent))),
                "application/json");
    });
    web.get("/Lamp.phplugin",
            [this](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
              ++downloads;
              while (isHeld)
                std::this_thread::sleep_for(1ms);
              reply.set(200, kContent, "application/octet-stream");
            });
    ASSERT_TRUE(web.start(PhEndpoint(PhIpAddress::loopback(), 0)));
    installs = std::make_unique<PhPluginInstalls>(
        [this](const std::string &archive) {
          installedOn = std::this_thread::get_id();
          std::ifstream in(PhFilePath::fromUtf8(archive), std::ios::binary);
          content.assign(std::istreambuf_iterator<char>(in), {});
          file = archive;
          PhPluginInstall result;
          result.id = "Lamp";
          result.succeeded = true;
          return result;
        },
        std::format("http://127.0.0.1:{}/plugins.json", web.port()));
  }
  void TearDown() override {
    isHeld = false;
    installs.reset();
    web.stop();
  }

  // From another thread, while the engine steps on.
  PhPluginInstall ask(const std::string &id, int waitMs) {
    auto answer = std::async(std::launch::async,
                             [&] { return installs->install(id, waitMs); });
    while (answer.wait_for(1ms) != std::future_status::ready)
      PhEngine::instance().update();
    return answer.get();
  }

  const std::string kContent = std::string(5000, 'p');
  PhHttpServer web;
  std::atomic<int> downloads{0};
  std::atomic<bool> isHeld{false};
  std::unique_ptr<PhPluginInstalls> installs;
  std::thread::id installedOn;
  std::string content;
  std::string file;
};

} // namespace

TEST_F(PhPluginInstallsTest, IsFetchedElsewhereAndInstalledOnTheEnginesThread) {
  const PhPluginInstall done = ask("Lamp", 30000);
  EXPECT_TRUE(done.succeeded) << done.message;
  EXPECT_FALSE(done.downloading);
  EXPECT_EQ(done.received, 5000);
  EXPECT_EQ(done.total, 5000);
  EXPECT_EQ(installedOn, std::this_thread::get_id());
  EXPECT_EQ(content, kContent);
  EXPECT_FALSE(std::filesystem::exists(PhFilePath::fromUtf8(file)));
}

TEST_F(PhPluginInstallsTest, OnTheEnginesOwnThreadItIsDoneAtOnce) {
  const PhPluginInstall done = installs->install("Lamp", 0);
  EXPECT_TRUE(done.succeeded) << done.message;
  EXPECT_EQ(done.received, 5000);
  EXPECT_EQ(content, kContent);
}

TEST_F(PhPluginInstallsTest, IsFetchedOnceHoweverOftenItIsAskedFor) {
  isHeld = true;
  for (int i = 0; i < 3; ++i) {
    const PhPluginInstall waiting = ask("Lamp", 200);
    EXPECT_TRUE(waiting.downloading) << waiting.message;
    EXPECT_FALSE(waiting.succeeded);
  }
  isHeld = false;
  EXPECT_TRUE(ask("Lamp", 30000).succeeded);
  EXPECT_EQ(downloads, 1);
}

TEST_F(PhPluginInstallsTest, OneTheReleaseHasNotIsSaid) {
  const PhPluginInstall none = ask("Stove", 30000);
  EXPECT_FALSE(none.succeeded);
  EXPECT_FALSE(none.downloading);
  EXPECT_NE(none.message.find("offers no Stove"), std::string::npos)
      << none.message;
}

TEST_F(PhPluginInstallsTest, OneThatIsStoppedIsNotInstalled) {
  isHeld = true;
  EXPECT_TRUE(ask("Lamp", 200).downloading);
  auto letting = std::async(std::launch::async, [&] {
    std::this_thread::sleep_for(200ms);
    isHeld = false;
  });
  EXPECT_TRUE(installs->stop("Lamp"));
  letting.get();
  EXPECT_FALSE(installs->stop("Lamp"));
  for (int i = 0; i < 20; ++i)
    PhEngine::instance().update();
  EXPECT_TRUE(content.empty());
}

// The engine goes down, or whoever asked: neither steps the engine meanwhile.
TEST_F(PhPluginInstallsTest, NobodyIsLeftWaiting) {
  isHeld = true;
  std::stop_source gone;
  auto one = std::async(std::launch::async, [&] {
    const PhCallerStop called(gone.get_token());
    return installs->install("Lamp", 30000);
  });
  auto other = std::async(std::launch::async,
                          [&] { return installs->install("Lamp", 30000); });
  EXPECT_EQ(one.wait_for(200ms), std::future_status::timeout);
  gone.request_stop();
  ASSERT_EQ(one.wait_for(5s), std::future_status::ready);
  EXPECT_TRUE(one.get().downloading);

  EXPECT_EQ(other.wait_for(0ms), std::future_status::timeout);
  isHeld = false;
  installs->stopAll();
  ASSERT_EQ(other.wait_for(1s), std::future_status::ready);
  EXPECT_FALSE(other.get().succeeded);
}

TEST_F(PhPluginInstallsTest, AnAgentsCallDoesNotHoldUpTheEngine) {
  PhToolCatalog catalog;
  catalog.installReflectionTools();
  const auto isElsewhere = [&](const char *method) {
    return catalog.isForAnyThread(
        "object_call",
        PhArchive::object({{"subsystem", "PluginServer"}, {"method", method}}));
  };
  EXPECT_TRUE(isElsewhere("releasedPlugins"));
  EXPECT_TRUE(isElsewhere("installReleased"));
  EXPECT_FALSE(isElsewhere("install"));
}
