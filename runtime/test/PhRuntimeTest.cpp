#include <PhAssetServer.hpp>
#include <PhEngine.hpp>
#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <PhHttpClient.hpp>
#include <PhLaunchSettings.hpp>
#include <PhProcess.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhSettingsServer.hpp>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <random>
#include <string>
#include <thread>
#include <vector>

// The runtime as a process: it plays what the project opens at launch until it
// is told to stop, and says by its exit code why it did not.
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

std::string executable(const std::string &name) {
#ifdef _WIN32
  return PhFilePath::toUtf8(PhFilePath::exeRoot() / (name + ".exe"));
#else
  return PhFilePath::toUtf8(PhFilePath::exeRoot() / name);
#endif
}

class PhRuntimeTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    root = fs::temp_directory_path() /
           (std::string("PhRuntimeTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "project" / "assets");
  }
  void TearDown() override { fs::remove_all(root); }

  // A project with a graph scene saved playing; `launch` names it as what the
  // project runs at launch.
  void makeProject(bool launch) {
    auto &engine = PhEngine::getInstance();
    const std::string project =
        PhFilePath::toUtf8(root / "project" / "phantom.toml");
    ASSERT_TRUE(PhEngine::createProject(project, "Show"));
    ASSERT_TRUE(engine.load(project));
    auto *assets = engine.getSubsystem<PhAssetServer>();
    auto *scenes = engine.getSubsystem<PhSceneServer>();
    const std::string scene =
        PhFilePath::toUtf8(root / "project" / "assets" / "Show.asset");
    ASSERT_TRUE(assets->createAsset("GraphScene", scene));
    scenes->getRuntimeForSceneId(scenes->openSceneAsset(scene))->start();
    ASSERT_TRUE(scenes->saveSceneAsset(scene));
    scenes->unregisterScene(scene);
    auto *launchSettings = PhSettingsServer::section<PhLaunchSettings>();
    ASSERT_NE(launchSettings, nullptr);
    launchSettings->scenes.clear();
    if (launch)
      launchSettings->scenes = {"assets://Show.asset"};
    auto *settings = engine.getSubsystem<PhSettingsServer>();
    settings->saveScope(PhSettingsScope::Project);
  }

  bool start(PhProcess &process, std::vector<std::string> args,
             const std::string &program = "PhantomRuntime") {
    args.push_back("--user-dir");
    args.push_back(PhFilePath::toUtf8(root / "user"));
    return process.start(
        executable(program), args,
        {{"SDL_VIDEO_DRIVER", "offscreen"}, {"SDL_AUDIO_DRIVER", "dummy"}});
  }

  // Lines of its log until one holds `text`, or `timeout` passes.
  static bool waitForLine(PhProcess &process, const std::string &text,
                          std::chrono::milliseconds timeout,
                          std::string &seen) {
    const auto until = std::chrono::steady_clock::now() + timeout;
    std::string line;
    while (std::chrono::steady_clock::now() < until)
      if (process.readLineFor(line, 200ms)) {
        seen += line + "\n";
        if (line.find(text) != std::string::npos)
          return true;
      } else if (!process.isRunning())
        return false;
    return false;
  }

  static int exitCode(PhProcess &process) {
    int code = -1;
    if (!process.waitForFinished(60s, code)) {
      process.terminate();
      process.wait();
      return -2;
    }
    return code;
  }

  fs::path root;
};

} // namespace

TEST_F(PhRuntimeTest, RunsTheLaunchScenesUntilToldToStop) {
  makeProject(true);
  PhProcess process;
  ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project")}));
  std::string seen;
  ASSERT_TRUE(waitForLine(process, "PhantomRuntime: running", 120s, seen))
      << seen;
  EXPECT_NE(seen.find("(1 scene)"), std::string::npos) << seen;
  // Still running a moment later: nothing ends it but being asked.
  std::this_thread::sleep_for(500ms);
  EXPECT_TRUE(process.isRunning());
  process.terminate();
  EXPECT_TRUE(waitForLine(process, "PhantomRuntime: stopping", 60s, seen))
      << seen;
  EXPECT_EQ(exitCode(process), 0) << seen;
}

TEST_F(PhRuntimeTest, AProjectThatRunsNothingSaysSo) {
  makeProject(false);
  PhProcess process;
  ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project")}));
  std::string seen;
  waitForLine(process, "nothing to run", 120s, seen);
  EXPECT_EQ(exitCode(process), 2) << seen;
}

TEST_F(PhRuntimeTest, ASceneNamedOnTheCommandLineRunsInstead) {
  makeProject(false);
  PhProcess process;
  ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project"), "--scene",
                              "Show.asset"}));
  std::string seen;
  ASSERT_TRUE(waitForLine(process, "PhantomRuntime: running", 120s, seen))
      << seen;
  process.terminate();
  EXPECT_EQ(exitCode(process), 0) << seen;
}

TEST_F(PhRuntimeTest, NoProjectAndNoArgumentsAreRefused) {
  PhProcess missing;
  ASSERT_TRUE(start(missing, {PhFilePath::toUtf8(root / "nowhere")}));
  EXPECT_EQ(exitCode(missing), 1);
  PhProcess bare;
  ASSERT_TRUE(bare.start(executable("PhantomRuntime"), {}));
  EXPECT_EQ(exitCode(bare), 64);
}

// The editor's executable hands --run to the runtime before anything of Qt
// starts: no display is needed to be told the project is not there.
TEST_F(PhRuntimeTest, TheStudioHandsRunToTheRuntime) {
  if (!fs::exists(PhFilePath::fromUtf8(executable("PhantomStudio"))))
    GTEST_SKIP() << "no PhantomStudio beside the tests";
  PhProcess process;
  ASSERT_TRUE(start(process, {"--run", PhFilePath::toUtf8(root / "nowhere")},
                    "PhantomStudio"));
  std::string seen;
  waitForLine(process, "no project", 30s, seen);
  EXPECT_EQ(exitCode(process), 1) << seen;
}

// Managed from outside when this machine says so: the endpoint is up, the
// show's scenes can be looked at, and it cannot be edited (the runtime's
// default).
TEST_F(PhRuntimeTest, ItsEndpointLooksButDoesNotEdit) {
  makeProject(true);
  std::random_device random;
  const int port = 20000 + static_cast<int>(random() % 20000);
  fs::create_directories(root / "user");
  {
    PhFile file(PhFilePath::toUtf8(root / "user" / "settings.toml"));
    ASSERT_TRUE(file.open(PhFile::WriteOnly | PhFile::Text));
    file.write("[McpSettings]\ninRuntime = true\nport = " +
               std::to_string(port) + "\n");
  }
  PhProcess process;
  ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project")}));
  std::string seen;
  ASSERT_TRUE(waitForLine(process, "PhantomRuntime: running", 120s, seen))
      << seen;
  ASSERT_NE(seen.find("MCP server: http"), std::string::npos) << seen;

  using Json = nlohmann::json;
  PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
  const auto rpc = [&](const Json &message) {
    const auto reply = client.post("/mcp", message.dump(), "application/json");
    EXPECT_EQ(reply.status, 200) << reply.body;
    return reply.status == 200 ? Json::parse(reply.body) : Json();
  };
  const Json infos =
      rpc({{"jsonrpc", "2.0"},
           {"id", 1},
           {"method", "tools/call"},
           {"params",
            {{"name", "object_call"},
             {"arguments",
              {{"subsystem", "SceneServer"}, {"method", "getSceneInfos"}}}}}});
  EXPECT_NE(infos.dump().find("Show"), std::string::npos) << infos.dump();
  const Json edit = rpc({{"jsonrpc", "2.0"},
                         {"id", 2},
                         {"method", "tools/call"},
                         {"params",
                          {{"name", "command_execute"},
                           {"arguments", {{"type", "CreateNodeCommand"}}}}}});
  EXPECT_NE(edit.dump().find("not allowed"), std::string::npos) << edit.dump();

  process.terminate();
  EXPECT_EQ(exitCode(process), 0) << seen;
}
