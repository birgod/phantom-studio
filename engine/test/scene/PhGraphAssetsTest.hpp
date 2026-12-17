#pragma once

#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/graph/PhGraphReferenceNode.hpp>
#include <graph/run/PhGraphRunServer.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

// Counts the pulses it was given: what a clean-up leaves behind.
class PhPulseCountNode : public PhGraphNode {
public:
  PhPulseCountNode() {
    setName("Count");
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
    addExecInput("in");
    addOutput("count", "number");
  }
  void process() override {
    findOutput("count")->setValue(PhVariant(++_count));
  }

private:
  double _count = 0.0;
};

PH_REGISTRATION {
  PhType<PhPulseCountNode>("TestPulseCountNode")
      .constructor<>()
      .base_class<PhGraphNode>();
}

template <typename T> T *add(PhGraphScene &scene) {
  return static_cast<T *>(scene.graph().addNode(std::make_shared<T>()));
}

inline void wire(PhGraphScene &scene, PhGraphNode *from, const char *output,
                 PhGraphNode *to, const char *input) {
  ASSERT_NE(scene.graph().connectByPortNames(from, output, to, input), nullptr)
      << from->getName() << "." << output << " -> " << to->getName() << "."
      << input;
}

inline PhGraphReferenceNode *addPart(PhGraphScene &scene,
                                     const std::string &path) {
  auto *part = add<PhGraphReferenceNode>(scene);
  part->setAsset(path);
  return part;
}

// One spliced into the graph it is in, its values flowing through as a
// group's do.
inline PhGraphReferenceNode *addAlwaysPart(PhGraphScene &scene,
                                           const std::string &path) {
  auto *part = add<PhGraphReferenceNode>(scene);
  part->setMode(PhGraphPartMode::Always);
  part->setAsset(path);
  return part;
}

// The engine with a project of its own, whose assets are graphs.
class PhGraphAssetsTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    oldAssetsRoot = PhFilePath::assetsRoot();
    const auto *test = ::testing::UnitTest::GetInstance()->current_test_info();
    root = std::filesystem::temp_directory_path() /
           (std::string(test->test_suite_name()) + "_" + test->name());
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "assets");
    PhFilePath::setAssetsRoot(root / "assets");
  }
  void TearDown() override {
    workflows().clear();
    PhFilePath::setAssetsRoot(oldAssetsRoot);
    std::filesystem::remove_all(root);
  }

  static PhGraphRunServer &workflows() {
    return PhEngine::getInstance().getSubsystem<PhGraphRunServer>();
  }

  // Saves the graph as a Graph asset and returns its path.
  std::string save(const std::string &name, const PhGraphScene &scene) {
    auto &assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
    const std::string path = "assets://" + name + ".asset";
    if (!assets.getByPath(path)) {
      EXPECT_TRUE(assets.createAsset("GraphResource", path));
    }
    EXPECT_TRUE(scene.saveToFile(
        PhAssetServer::resolveSource(assets.assetByPath(path))));
    return path;
  }

  // Steps the engine until `done`, as its loop would.
  static bool eventually(const std::function<bool()> &done,
                         std::chrono::seconds most = std::chrono::seconds(20)) {
    const auto end = std::chrono::steady_clock::now() + most;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      PhEngine::getInstance().update();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
  }

  std::filesystem::path root;
  std::filesystem::path oldAssetsRoot;
};
