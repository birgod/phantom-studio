// A Scene Flow on the canvas: the nodes it is made of are offered there and in
// no other graph, what is wrong with them shows on them, and a state's button
// has it on.

#include "PhEditor.hpp"
#include "common/PhDragItem.hpp"
#include "common/PhIconProvider.hpp"
#include "graph/PhGraphModel.hpp"
#include "graph/PhSceneFlowView.hpp"
#include "property/PhReflectedProperties.hpp"
#include "theme/PhTheme.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/PhCommandServer.hpp>
#include <os/PhFilePath.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/PhSceneDirector.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCameraSourceLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhPlateSourceLayerComponent.hpp>
#include <scene/composite/components/PhSceneInputLayerComponent.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/states/PhFlowSceneNode.hpp>
#include <scene/graph/nodes/states/PhSceneFlowNodes.hpp>

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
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
        for (const QVariant &row : phGraphNodeProperties(state))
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

// What is in a state: its scenes, and what they give each other.
class PhSceneFlowInsideTest : public PhSceneFlowEditTest {
protected:
  void SetUp() override {
    PhSceneFlowEditTest::SetUp();
    if (HasFatalFailure())
      return;
    state = idOf("SceneStateNode");
    // "Attract" has a camera, which a layer of "Show" shows.
    const std::string attract = scenes.openSceneAsset(path("Attract"));
    scenes.findRuntimeForSceneId(attract)->runTaskSync([&](PhScene &scene) {
      auto camera = std::make_shared<PhCameraComponent3d>();
      camera->setName("Eye");
      cameraId = camera->id();
      dynamic_cast<PhScene3d &>(scene)
          .rootNode()
          ->addChild(std::make_unique<PhNode3d>("Eye"))
          ->addComponent(std::move(camera));
    });
    ASSERT_TRUE(assets.createAsset("SceneComposite", path("Show")));
    scenes.openSceneAsset(path("Show"));
    inShow([&](PhSceneComposite &scene) {
      auto *canvas =
          scene.rootLayer()->addChild(std::make_unique<PhLayer>("Main"));
      canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
      back = canvas->addChild(std::make_unique<PhLayer>("Back"));
      auto source = std::make_shared<PhCameraSourceLayerComponent>();
      source->setSourceCamera(cameraId);
      source->setFitMode(PhPictureFit::Stretch);
      source->setShowBackground(true);
      back->addComponent(std::move(source));
    });
    settle();
  }
  void TearDown() override {
    for (const char *name : {"Show", "Attract"})
      scenes.unregisterScene(path(name));
    PhSceneFlowEditTest::TearDown();
  }
  void inShow(const std::function<void(PhSceneComposite &)> &work) {
    scenes.findRuntimeForSceneId(scenes.getSceneId(path("Show")))
        ->runTaskSync([&](PhScene &scene) {
          work(dynamic_cast<PhSceneComposite &>(scene));
        });
  }
  void enter() {
    model.enterGroup(state);
    ASSERT_TRUE(eventually([&] { return model.breadcrumb().size() == 2; }));
  }
  QString dragged(const std::string &name, const char *type) const {
    const std::vector items{
        PhDragItem::asset(QString::fromStdString(path(name)), type)};
    return PhDragItem::describe(items);
  }
  PhSceneFlowView &view() {
    return *qobject_cast<PhSceneFlowView *>(model.flowView());
  }
  // What the layer has, by its type's name.
  std::string shownBy() {
    std::string name;
    inShow([&](PhSceneComposite &) {
      if (back->getComponent<PhCameraSourceLayerComponent>())
        name = "camera";
      if (const auto *input = back->getComponent<PhSceneInputLayerComponent>())
        name +=
            input->fitMode() == PhPictureFit::Stretch && input->showBackground()
                ? "input"
                : "another input";
    });
    return name;
  }

  QString state;
  std::string cameraId;
  PhLayer *back = nullptr;
};

TEST_F(PhSceneFlowInsideTest, OnlyWhatGoesIntoAStateIsOffered) {
  EXPECT_FALSE(model.nodeCatalog().contains("FlowSceneNode"));
  enter();
  QStringList offered = model.nodeCatalog();
  offered.sort();
  EXPECT_EQ(offered,
            (QStringList{"CommentNode", "FlowProgramNode", "FlowSceneNode"}))
      << offered.join(' ').toStdString();
  const QString program = add("FlowProgramNode", 300, 0);
  EXPECT_EQ(node(program).value("inputs").toList().size(), 1);
}

TEST_F(PhSceneFlowInsideTest, ASceneIsDroppedIn) {
  EXPECT_FALSE(model.canDropItem(dragged("Flow", "SceneFlow")));
  ASSERT_TRUE(model.canDropItem(dragged("Show", "SceneComposite")));
  model.dropItem(dragged("Show", "SceneComposite"), 800, 0);
  ASSERT_TRUE(eventually([&] { return model.nodes().size() == 3; }));
  EXPECT_EQ(
      node(model.nodes().back().toMap().value("id").toString()).value("type"),
      "SceneStateNode");
  enter();
  ASSERT_TRUE(eventually([&] { return model.nodes().isEmpty(); }));
  model.dropItem(dragged("Show", "SceneComposite"), 0, 0);
  ASSERT_TRUE(eventually([&] {
    return !idOf("FlowSceneNode").isEmpty() &&
           !pin(idOf("FlowSceneNode"), "outputs", "Main").isEmpty();
  })) << "it has the scene's pins";
  EXPECT_EQ(node(idOf("FlowSceneNode")).value("name"), "Show");
}

TEST_F(PhSceneFlowInsideTest, WhatASceneShowsIsMadeAWire) {
  put(state, {"Attract", "Show"});
  enter();
  ASSERT_TRUE(eventually([&] { return view().found().size() == 1; }));
  EXPECT_TRUE(view().found().front().toMap().value("canTurn").toBool());
  QStringList edited;
  QObject::connect(&model, &PhGraphModel::graphOpenRequested,
                   [&](const QString &path) { edited << path; });
  commands->clear();
  view().turnIntoWires();
  const auto isWired = [&] {
    return shownBy() == "input" && model.nodes().size() == 2 &&
           model.connections().size() == 1 && view().found().isEmpty();
  };
  ASSERT_TRUE(eventually(isWired));
  EXPECT_EQ(edited.size(), 1) << "it is for a person to save";
  const auto wiredTo = [&] {
    std::string to;
    inShow([&](PhSceneComposite &) {
      if (auto *input = back->getComponent<PhSceneInputLayerComponent>())
        to = input->wiredTo();
    });
    return to;
  };
  EXPECT_TRUE(eventually([&] { return wiredTo() == "Attract / Eye"; }))
      << wiredTo();

  // One step, in both scenes.
  commands->undo();
  ASSERT_TRUE(eventually([&] {
    return shownBy() == "camera" && model.nodes().isEmpty() &&
           view().found().size() == 1;
  }));
  EXPECT_FALSE(commands->canUndo());
  commands->redo();
  EXPECT_TRUE(eventually(isWired));
  EXPECT_TRUE(eventually([&] { return wiredTo() == "Attract / Eye"; }))
      << wiredTo();
}

// Into the nodes that are there, and back again.
TEST_F(PhSceneFlowInsideTest, NodesThatAreThereAreWired) {
  put(state, {"Attract", "Show"});
  enter();
  for (const char *name : {"Attract", "Show"})
    model.dropItem(dragged(name, "Scene"), 0, 0);
  ASSERT_TRUE(eventually([&] {
    return model.nodes().size() == 2 && view().found().size() == 1 &&
           !view()
                .found()
                .front()
                .toMap()
                .value("fromPort")
                .toString()
                .isEmpty();
  }));
  commands->clear();
  view().turnIntoWires();
  const auto isWired = [&] {
    return shownBy() == "input" && model.nodes().size() == 2 &&
           model.connections().size() == 1;
  };
  ASSERT_TRUE(eventually(isWired));
  settle();
  for (int i = 0; i < 2; ++i) {
    commands->undo();
    ASSERT_TRUE(eventually([&] {
      return shownBy() == "camera" && model.connections().isEmpty();
    }));
    settle();
    commands->redo();
    ASSERT_TRUE(eventually(isWired));
    settle();
    const QVariantMap wire = model.connections().front().toMap();
    EXPECT_TRUE(wire.contains("sync")) << "its pin is there again";
  }
}

// The clean plate of a camera comes with its Camera Source alone.
TEST_F(PhSceneFlowInsideTest, ALayerAPlateIsTakenFromStays) {
  put(state, {"Attract", "Show"});
  inShow([&](PhSceneComposite &) {
    back->addChild(std::make_unique<PhLayer>("Plate"))
        ->addComponent(std::make_shared<PhPlateSourceLayerComponent>());
  });
  enter();
  ASSERT_TRUE(eventually([&] { return view().found().size() == 1; }));
  view().turnIntoWires();
  settle();
  EXPECT_EQ(shownBy(), "camera");
  EXPECT_TRUE(model.nodes().isEmpty());
  ASSERT_EQ(view().found().size(), 1);
  EXPECT_FALSE(view().found().front().toMap().value("canTurn").toBool());
  EXPECT_TRUE(
      view().found().front().toMap().value("why").toString().contains("Back"));
}

TEST_F(PhSceneFlowInsideTest, WhetherAPictureIsWaitedForIsTheWires) {
  put(state, {"Attract", "Show"});
  enter();
  ASSERT_TRUE(eventually([&] { return view().found().size() == 1; }));
  view().turnIntoWires();
  ASSERT_TRUE(eventually([&] { return model.connections().size() == 1; }));
  const auto wire = [&] { return model.connections().front().toMap(); };
  EXPECT_EQ(wire().value("sync").toInt(), 0);
  const QString id = wire().value("id").toString();
  const auto isLatest = [&](bool latest) {
    return eventually([&] {
      const QVariantMap said = view().wires().value(id).toMap();
      return !said.isEmpty() && said.value("latest").toBool() == latest;
    });
  };
  // The canvas hears of it apart from what the flow says, before or after.
  const auto isSync = [&](int sync) {
    return eventually([&] { return wire().value("sync").toInt() == sync; });
  };
  EXPECT_TRUE(isLatest(false));
  model.setWireSync(id, static_cast<int>(PhSceneWireSync::Latest));
  EXPECT_TRUE(isLatest(true));
  EXPECT_TRUE(isSync(2));
  commands->undo();
  EXPECT_TRUE(isLatest(false));
  EXPECT_TRUE(isSync(0));
}

// On the canvas itself, without a word of complaint from it.
TEST_F(PhSceneFlowInsideTest, TheCanvasShowsWhatGoesOn) {
  static QStringList complaints;
  complaints.clear();
  const auto before = qInstallMessageHandler([](QtMsgType type,
                                                const QMessageLogContext &,
                                                const QString &message) {
    if (type != QtDebugMsg && type != QtInfoMsg &&
        (message.contains("SceneFlowView") || message.contains("GraphPanel") ||
         message.contains("PhOutputStats")))
      complaints << message;
  });
  put(state, {"Attract", "Show"});
  PhTheme theme;
  ASSERT_TRUE(theme.load("dark"));
  qmlRegisterSingletonType<QObject>(
      "Phantom", 1, 0, "Theme", [&](QQmlEngine *, QJSEngine *) -> QObject * {
        QQmlEngine::setObjectOwnership(&theme, QQmlEngine::CppOwnership);
        return &theme;
      });
  QQuickWindow window;
  QQmlEngine engine;
  engine.addImageProvider("phicon", new PhIconProvider);
  engine.rootContext()->setContextProperty("theme", &theme);
  engine.rootContext()->setContextProperty("graphModel", &model);
  engine.rootContext()->setContextProperty(
      "editorState", QVariantMap{{"sceneStates", QVariantMap()}});
  engine.rootContext()->setContextProperty("documentSceneId",
                                           QString::fromStdString(flowId));
  QQmlComponent component(&engine, QUrl("qrc:/src/graph/GraphPanel.qml"));
  ASSERT_TRUE(component.isReady()) << component.errorString().toStdString();
  const std::unique_ptr<QQuickItem> panel(
      qobject_cast<QQuickItem *>(component.create()));
  ASSERT_NE(panel, nullptr);
  panel->setParentItem(window.contentItem());
  panel->setSize({1100, 600});
  window.resize(1100, 600);
  window.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
  // By what is drawn in what: a Repeater's items are no children of it.
  const std::function<bool(const QQuickItem &, const QString &)> has =
      [&](const QQuickItem &item, const QString &name) {
        return item.isVisible() &&
               (item.objectName() == name ||
                std::ranges::any_of(item.childItems(),
                                    [&](const QQuickItem *child) {
                                      return has(*child, name);
                                    }));
      };
  const auto isSeen = [&](const char *name) { return has(*panel, name); };
  const auto keep = [&](const char *name) {
    if (const QString folder = qEnvironmentVariable("PH_TEST_PICTURES");
        !folder.isEmpty())
      window.grabWindow().save(folder + "/" + name + ".png");
  };
  settle();
  EXPECT_FALSE(isSeen("flowNow"));
  scenes.startScene(flowId);
  EXPECT_TRUE(eventually([&] {
    return isSeen("flowNow") && view().now().value("stateId") == state;
  }));
  settle();
  keep("flow-top");

  // One that waits to be taken is offered to be.
  std::string later;
  scenes.findRuntimeForSceneId(flowId)->runTaskSync([&](PhScene &scene) {
    PhGraph &graph = dynamic_cast<PhGraphScene &>(scene).graph();
    auto *node =
        dynamic_cast<PhSceneStateNode *>(graph.createNode("SceneStateNode"));
    node->setName("Later");
    node->setScenes({assets.assetByPath(path("Attract")).id});
    node->setPosition({320.0f, 260.0f});
    later = node->id();
  });
  EXPECT_FALSE(isSeen("flowHeld"));
  EXPECT_TRUE(eventually([&] {
    view().prepare(QString::fromStdString(later));
    return isSeen("flowHeld") && isSeen("takeHeld");
  }));
  settle();
  keep("flow-held");
  view().letGo();
  EXPECT_TRUE(eventually([&] { return !isSeen("flowHeld"); }));
  enter();
  EXPECT_TRUE(eventually([&] { return isSeen("flowFound"); }));
  for (const auto &[name, x] :
       {std::pair{"Attract", 100.0}, std::pair{"Show", 600.0}})
    model.dropItem(dragged(name, "Scene"), x, 200);
  EXPECT_TRUE(eventually([&] { return isSeen("foundWire"); }));
  settle();
  keep("flow-found");
  view().turnIntoWires();
  EXPECT_TRUE(eventually(
      [&] { return !isSeen("foundWire") && model.connections().size() == 1; }));
  model.setWireSync(model.connections().front().toMap().value("id").toString(),
                    2);
  settle();
  keep("flow-wired");
  qInstallMessageHandler(before);
  EXPECT_TRUE(complaints.isEmpty()) << complaints.join('\n').toStdString();
}

} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  // The editor's own: macOS's needs a window that is on a screen.
  qputenv("QT_QUICK_CONTROLS_STYLE", "PhantomStyle");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}