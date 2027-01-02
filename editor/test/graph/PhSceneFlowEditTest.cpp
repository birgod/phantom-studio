// A Scene Flow on the canvas: the nodes it is made of are offered there and in
// no other graph, what is wrong with them shows on them, and a state's button
// has it on.

#include "PhEditor.hpp"
#include "graph/PhGraphModel.hpp"
#include "property/PhReflectedProperties.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/PhCommandServer.hpp>
#include <os/PhFilePath.hpp>
#include <scene/PhSceneDirector.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/states/PhSceneFlowNodes.hpp>

#include <QElapsedTimer>
#include <QGuiApplication>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

class PhSceneFlowEditTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    projectBefore = PhFilePath::projectRoot();
    assetsBefore = PhFilePath::assetsRoot();
    root = fs::temp_directory_path() / "PhSceneFlowEditTest";
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    PhFilePath::setProjectRoot(root);
    PhFilePath::setAssetsRoot(root / "assets");
    for (const char *name : {"Attract", "Game"})
      ASSERT_TRUE(assets.createAsset("Scene3d", path(name)));
    ASSERT_TRUE(assets.createAsset("SceneFlow", path("Flow")));
    flowId = scenes.openSceneAsset(path("Flow"));
    ASSERT_FALSE(flowId.empty());
    // As the editor opens one.
    scenes.findRuntimeForSceneId(flowId)->setThreaded(true);
    commands = core.findSubsystem<PhCommandServer>();
    model.setCommandServer(commands);
    model.setSceneId(flowId);
    ASSERT_TRUE(eventually([&] { return model.nodes().size() == 2; }));
  }
  void TearDown() override {
    model.setSceneId({});
    commands->clear();
    scenes.unregisterScene(path("Flow"));
    eventually(
        [&] { return core.getSubsystem<PhSceneDirector>().flows().empty(); });
    settle();
    PhFilePath::setProjectRoot(projectBefore);
    PhFilePath::setAssetsRoot(assetsBefore);
    std::error_code error;
    fs::remove_all(root, error);
  }

  std::string path(const std::string &name) const {
    return PhFilePath::toUtf8(root / "assets" / (name + ".asset"));
  }
  QString scene(const std::string &name) const {
    return QString::fromStdString(assets.assetByPath(path(name)).id);
  }
  void put(const QString &state, const std::vector<std::string> &names) {
    std::vector<std::string> ids;
    for (const std::string &name : names)
      ids.push_back(scene(name).toStdString());
    scenes.findRuntimeForSceneId(flowId)->runTaskSync([&](PhScene &flow) {
      dynamic_cast<PhSceneStateNode &>(
          *dynamic_cast<PhGraphScene &>(flow).graph().findNodeRecursive(
              state.toStdString()))
          .setScenes(ids);
    });
  }

  static bool eventually(const std::function<bool()> &done) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
      if (timer.elapsed() > 8000)
        return false;
      PhEngine::instance().update();
      QCoreApplication::processEvents();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
  }
  static void settle() {
    for (int i = 0; i < 20; ++i) {
      PhEngine::instance().update();
      QCoreApplication::processEvents();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }

  QVariantMap node(const QString &id) const {
    for (const QVariant &each : model.nodes())
      if (each.toMap().value("id").toString() == id)
        return each.toMap();
    return {};
  }
  QString idOf(const QString &type) const {
    for (const QVariant &each : model.nodes())
      if (each.toMap().value("type").toString() == type)
        return each.toMap().value("id").toString();
    return {};
  }
  QString add(const QString &type, qreal x, qreal y) {
    const qsizetype before = model.nodes().size();
    const QString id = model.addNode(type, x, y);
    EXPECT_TRUE(eventually([&] { return model.nodes().size() > before; }));
    return id;
  }
  QString pin(const QString &id, const QString &side,
              const QString &name) const {
    for (const QVariant &each : node(id).value(side).toList())
      if (each.toMap().value("name").toString() == name)
        return each.toMap().value("id").toString();
    return {};
  }
  void wire(const QString &from, const QString &output, const QString &to,
            const QString &input) {
    const qsizetype before = model.connections().size();
    model.connectPorts(pin(from, "outputs", output), pin(to, "inputs", input));
    EXPECT_TRUE(
        eventually([&] { return model.connections().size() > before; }));
  }

  PhEngine &core = PhEngine::instance();
  PhAssetServer &assets = core.getSubsystem<PhAssetServer>();
  PhSceneServer &scenes = core.getSubsystem<PhSceneServer>();
  PhCommandServer *commands = nullptr;
  std::string flowId;
  PhGraphModel model;
  fs::path root;
  fs::path projectBefore;
  fs::path assetsBefore;
};

TEST_F(PhSceneFlowEditTest, TheStatesAreOfferedInAFlowAlone) {
  const auto offers = [](const PhGraphModel &graph, const char *type) {
    return graph.nodeCatalog().join('\n').contains(type);
  };
  for (const char *type : {"SceneStateNode", "SceneTransitionNode",
                           "AlwaysOnNode", "SceneFlowStartNode", "DelayNode"})
    EXPECT_TRUE(offers(model, type)) << type;

  ASSERT_TRUE(assets.createAsset("GraphScene", path("Other")));
  PhGraphModel other;
  other.setCommandServer(commands);
  other.setSceneId(scenes.openSceneAsset(path("Other")));
  settle();
  EXPECT_FALSE(offers(other, "SceneStateNode"));
  EXPECT_TRUE(offers(other, "DelayNode"));
  other.setSceneId({});
  scenes.unregisterScene(path("Other"));
  assets.unloadAsset(path("Other"));
}

TEST_F(PhSceneFlowEditTest, AStateSaysWhatIsWrongAndPlaysAtItsButton) {
  const QString first = idOf("SceneStateNode");
  const QString second = add("SceneStateNode", 760, 0);
  put(first, {"Attract"});
  put(second, {"Game"});
  const auto problem = [&](const QString &id) {
    return node(id).value("problem").toString();
  };
  EXPECT_TRUE(eventually([&] { return !problem(second).isEmpty(); }))
      << "nothing leads to it";
  EXPECT_TRUE(eventually([&] { return problem(first).isEmpty(); }))
      << problem(first).toStdString();

  const QString way = add("SceneTransitionNode", 540, 200);
  // As the canvas picks one.
  model.setNodeProperty(way, "when",
                        static_cast<int>(PhSceneTransitionWhen::After));
  model.setNodeProperty(way, "seconds", 3600.0);
  // What it waits for is asked only of one that waits.
  EXPECT_TRUE(eventually([&] {
    return std::ranges::any_of(
        node(way).value("params").toList(), [](const QVariant &row) {
          return row.toMap().value("name").toString() == "seconds";
        });
  }));
  wire(first, "onward", way, "from");
  wire(way, "to", second, "enter");
  EXPECT_TRUE(eventually([&] {
    return problem(second).isEmpty() && problem(way).isEmpty();
  })) << problem(second).toStdString()
      << problem(way).toStdString();

  const auto isOn = [&](const std::string &name) {
    const auto flow = core.getSubsystem<PhSceneDirector>().find(flowId);
    return flow && flow->stateId == name;
  };
  scenes.startScene(flowId);
  ASSERT_TRUE(eventually([&] { return isOn(first.toStdString()); }));
  EXPECT_TRUE(node(second).value("manualTrigger").toBool());
  model.executeNode(second);
  EXPECT_TRUE(eventually([&] { return isOn(second.toStdString()); }));
}

// By name, and a Scene Flow is none of them.
TEST_F(PhSceneFlowEditTest, ThePanelHasTheScenesToChooseFrom) {
  put(idOf("SceneStateNode"), {"Game"});
  settle();
  QVariantMap scenesRow;
  scenes.findRuntimeForSceneId(flowId)->runTaskSync([&](PhScene &flow) {
    for (PhGraphNode *each : dynamic_cast<PhGraphScene &>(flow).graph().nodes())
      if (auto *state = dynamic_cast<PhSceneStateNode *>(each))
        for (const QVariant &row :
             phReflectedPropertiesFor(state, state->typeInfo()))
          if (row.toMap().value("name").toString() == "scenes")
            scenesRow = row.toMap();
  });
  EXPECT_EQ(scenesRow.value("value").toList(), QVariantList{scene("Game")});
  EXPECT_TRUE(scenesRow.value("resizable").toBool());
  EXPECT_EQ(scenesRow.value("optionLabels").toStringList(),
            (QStringList{"Attract", "Game"}));
  EXPECT_EQ(scenesRow.value("options").toStringList(),
            (QStringList{scene("Attract"), scene("Game")}));
}

// It is wired to nothing, and no pins are made up for it.
TEST_F(PhSceneFlowEditTest, WhatAlwaysPlaysHasNoPins) {
  const QString always = add("AlwaysOnNode", 0, 300);
  ASSERT_FALSE(node(always).isEmpty());
  EXPECT_TRUE(node(always).value("inputs").toList().isEmpty());
  EXPECT_TRUE(node(always).value("outputs").toList().isEmpty());
}

} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}