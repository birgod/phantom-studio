// A shader graph on the canvas: only its own nodes to add, what the compiler
// has against one shown at it, and a picture of what it looks like.

#include "PhEditor.hpp"
#include "common/PhDragItem.hpp"
#include "graph/PhGraphModel.hpp"
#include "graph/PhShaderGraphView.hpp"
#include "property/PhReflectedProperties.hpp"
#include "settings/PhGraphSettings.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/PhCommandServer.hpp>
#include <core/PhProviderServer.hpp>
#include <graph/PhContainerNode.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginManifest.hpp>
#include <plugin/PhProjectExport.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/graph/PhCompiledGraphResource.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <serialization/PhArchive.hpp>
#include <settings/PhSettingsServer.hpp>
#include <PhProject.hpp>

#include <QElapsedTimer>
#include <QGuiApplication>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <thread>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

class PhShaderGraphEditTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  virtual const char *assetType() const { return "ShaderGraphResource"; }
  // The asset before it is opened to be edited.
  virtual void prepare() {}

  void SetUp() override {
    auto &engine = PhEngine::instance();
    if (engine.getSubsystem<PhProviderServer>().getNames("shaderGraph").empty())
      GTEST_SKIP() << "no ShaderGraph plugin beside the tests";
    projectBefore = PhFilePath::projectRoot();
    assetsBefore = PhFilePath::assetsRoot();
    root = fs::temp_directory_path() /
           (std::string("PhShaderGraphEditTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    PhFilePath::setProjectRoot(root);
    PhFilePath::setAssetsRoot(root / "assets");

    auto &assets = engine.getSubsystem<PhAssetServer>();
    ASSERT_TRUE(assets.createAsset(assetType(), path));
    const auto opened = assets.openAsset(path);
    ASSERT_TRUE(opened);
    // A function is compiled only as a part of others.
    graph = std::dynamic_pointer_cast<PhCompiledGraphResource>(opened);
    prepare();
    const std::string scene =
        engine.getSubsystem<PhSceneServer>().openSceneAsset(path);
    ASSERT_FALSE(scene.empty());
    // As the editor opens one.
    engine.getSubsystem<PhSceneServer>()
        .findRuntimeForSceneId(scene)
        ->setThreaded(true);
    model.setCommandServer(engine.findSubsystem<PhCommandServer>());
    model.setSceneId(scene);
  }
  void TearDown() override {
    if (root.empty())
      return;
    model.setSceneId({});
    PhEngine::instance().getSubsystem<PhSceneServer>().unregisterScene(path);
    PhFilePath::setProjectRoot(projectBefore);
    PhFilePath::setAssetsRoot(assetsBefore);
    std::error_code error;
    fs::remove_all(root, error);
  }

  static bool eventually(const std::function<bool()> &done) {
    // A turn that draws takes as long as the machine needs for its shaders,
    // and what it drew is seen in a later one: only a little of each counts.
    qint64 waited = 0;
    QElapsedTimer turn;
    while (!done()) {
      if (waited > 8000)
        return false;
      turn.start();
      PhEngine::instance().update();
      QCoreApplication::processEvents();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      waited += std::min<qint64>(turn.elapsed(), 100);
    }
    return true;
  }

  QVariantMap node(const QString &type) const {
    for (const QVariant &node : model.nodes())
      if (node.toMap().value("type").toString() == type)
        return node.toMap();
    return {};
  }

  // Of a node shown on the canvas with its preview on.
  QVariantMap preview(const QString &id) const {
    return model.nodePreviews().value(id).toMap();
  }
  bool isDrawn(const QString &id) {
    model.setNodeProperty(id, "previewVisible", true);
    model.setPreviewNodes({id});
    return eventually([&] {
      return preview(id).value("kind").toString() == "image" &&
             !preview(id).value("source").toString().isEmpty();
    });
  }

  const std::string path = "assets://Paint.asset";
  fs::path root;
  fs::path projectBefore;
  fs::path assetsBefore;
  std::shared_ptr<PhCompiledGraphResource> graph;
  PhGraphModel model;
};

class PhLayerShaderEditTest : public PhShaderGraphEditTest {
protected:
  const char *assetType() const override { return "LayerShaderResource"; }
};

class PhShaderFunctionEditTest : public PhShaderGraphEditTest {
protected:
  const char *assetType() const override { return "ShaderFunctionResource"; }
};

class PhParticleGraphEditTest : public PhShaderGraphEditTest {
protected:
  const char *assetType() const override { return "ParticleGraphResource"; }
};

class PhGeometryGraphEditTest : public PhShaderGraphEditTest {
protected:
  const char *assetType() const override { return "GeometryGraphResource"; }
};

// One that has a solid instead.
class PhSolidGraphEditTest : public PhGeometryGraphEditTest {
protected:
  void prepare() override {
    graph->setModel(PhArchive::parse(PhGeometryGraphResource::newFile("Solid"),
                                     PhArchive::Format::YAML));
  }
};

} // namespace

TEST_F(PhShaderGraphEditTest, OffersOnlyTheNodesOfAShader) {
  ASSERT_TRUE(eventually([&] { return !model.nodes().isEmpty(); }));
  const QStringList kinds = model.nodeCatalog();
  EXPECT_TRUE(kinds.contains("ShaderSurfaceNode"));
  EXPECT_TRUE(kinds.contains("ShaderMathNode"));
  EXPECT_FALSE(kinds.contains("MathNode"));
  EXPECT_FALSE(kinds.contains("LogNode"));
}

TEST_F(PhShaderGraphEditTest, ShowsWhatItLooksLikeAndWhatIsWrongAtTheNode) {
  auto *view = qobject_cast<PhShaderGraphView *>(model.shaderView());
  ASSERT_NE(view, nullptr);
  ASSERT_TRUE(eventually([&] { return !view->source().isEmpty(); }))
      << graph->status().message;
  EXPECT_TRUE(view->available());
  EXPECT_TRUE(view->problem().isEmpty()) << view->problem().toStdString();
  EXPECT_TRUE(node("ShaderSurfaceNode").value("problem").toString().isEmpty());

  // An edit draws it again.
  const QString before = view->source();
  model.setNodeProperty(
      node("ShaderColorNode").value("id").toString(), "value",
      QVariantMap{{"r", 0.1}, {"g", 0.2}, {"b", 0.9}, {"a", 1.0}});
  EXPECT_TRUE(eventually([&] { return view->source() != before; }));

  // Two surfaces: which is meant is not known.
  model.addNode("ShaderSurfaceNode", 0, 0);
  EXPECT_TRUE(eventually([&] {
    return std::ranges::any_of(model.nodes(), [](const QVariant &node) {
      return !node.toMap().value("problem").toString().isEmpty();
    });
  }));
  EXPECT_FALSE(view->source().isEmpty()) << "what drew before goes on";
}

TEST_F(PhShaderGraphEditTest, ANodeShowsWhatIsOnItsPin) {
  ASSERT_TRUE(eventually([&] { return !model.nodes().isEmpty(); }));
  const QString id = node("ShaderColorNode").value("id").toString();
  // What it makes, and not what it takes in.
  EXPECT_EQ(node("ShaderSurfaceNode").value("previewPorts").toList().size(), 0);
  ASSERT_TRUE(isDrawn(id));
  const QString before = preview(id).value("source").toString();
  model.setNodeProperty(
      id, "value", QVariantMap{{"r", 0.9}, {"g", 0.1}, {"b", 0.1}, {"a", 1.0}});
  EXPECT_TRUE(eventually(
      [&] { return preview(id).value("source").toString() != before; }));
  // What goes by the surface is seen on one.
  const QString shape = model.addNode("ShaderGeometryNode", 0, 0);
  ASSERT_TRUE(
      eventually([&] { return !node("ShaderGeometryNode").isEmpty(); }));
  EXPECT_TRUE(isDrawn(shape));
  // It is no edit of the graph's own look.
  EXPECT_TRUE(graph->issues().empty());
}

TEST_F(PhShaderGraphEditTest, AGroupIsMadeAndSaysWhatIsWrongInIt) {
  ASSERT_TRUE(eventually([&] { return !model.nodes().isEmpty(); }));
  model.groupNodes({node("ShaderColorNode").value("id").toString()});
  ASSERT_TRUE(eventually([&] { return !node("GroupNode").isEmpty(); }));
  const QString id = node("GroupNode").value("id").toString();
  EXPECT_TRUE(eventually(
      [&] { return graph->waitBuilt(std::chrono::milliseconds(1)); }));
  EXPECT_TRUE(graph->issues().empty());
  // One shown through it, and one in it.
  EXPECT_TRUE(isDrawn(id));

  model.enterGroup(id);
  ASSERT_TRUE(eventually([&] { return !node("ShaderColorNode").isEmpty(); }));
  EXPECT_TRUE(isDrawn(node("ShaderColorNode").value("id").toString()));
  // A second surface, in there.
  model.addNode("ShaderSurfaceNode", 0, 0);
  EXPECT_TRUE(eventually([&] {
    return !node("ShaderSurfaceNode").value("problem").toString().isEmpty();
  }));
  model.exitToDepth(0);
  EXPECT_TRUE(eventually([&] {
    return !node("GroupNode").value("problem").toString().isEmpty();
  }));
}

TEST_F(PhShaderGraphEditTest, TakesFunctionsAndNoGraphThatPlays) {
  ASSERT_TRUE(eventually([&] { return !model.nodes().isEmpty(); }));
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  ASSERT_TRUE(
      assets.createAsset("ShaderFunctionResource", "assets://Tint.asset"));
  ASSERT_TRUE(assets.createAsset("GraphResource", "assets://Plays.asset"));
  const auto dragged = [](const char *asset, const char *type) {
    const PhDragItem item = PhDragItem::asset(asset, type);
    return PhDragItem::describe(std::span(&item, 1));
  };
  EXPECT_FALSE(
      model.canDropItem(dragged("assets://Plays.asset", "GraphResource")));
  const QString tint = dragged("assets://Tint.asset", "ShaderFunctionResource");
  EXPECT_TRUE(model.canDropItem(tint));
  model.dropItem(tint, 0, 0);
  ASSERT_TRUE(eventually([&] { return !node("GraphPartNode").isEmpty(); }));
  EXPECT_EQ(node("GraphPartNode").value("name").toString(), "Tint");
  EXPECT_EQ(node("GraphPartNode").value("inputs").toList().size(), 1);
  EXPECT_TRUE(node("GraphPartNode").value("problem").toString().isEmpty());
}

// What is set on a group in a shader graph: its inputs, and nothing of runs.
TEST(PhShaderGraphRows, AreTheInputsOfAGroup) {
  PhGraph graph;
  graph.setFamily("shader");
  auto *group = dynamic_cast<PhContainerNode *>(graph.createNode("GroupNode"));
  ASSERT_NE(group, nullptr);
  for (auto *node : group->container().nodes())
    if (auto *input = dynamic_cast<PhGraphInputNode *>(node))
      input->setParameters({"amount (float) = 0.5", "tint (color)"});
  const auto names = [](PhGraphNode *node) {
    QStringList names;
    for (const QVariant &row : phGraphNodeProperties(node))
      names << row.toMap().value("name").toString();
    return names;
  };
  const QStringList ofGroup = names(group);
  EXPECT_TRUE(ofGroup.contains("pin:amount"));
  EXPECT_TRUE(ofGroup.contains("pin:tint"));
  EXPECT_FALSE(ofGroup.contains("mode"));
  const QStringList ofInput = names(graph.createNode("GraphInputNode"));
  EXPECT_TRUE(ofInput.contains("parameters"));
  EXPECT_FALSE(ofInput.contains("timeout"));

  for (const QVariant &row :
       phGraphNodeProperties(graph.createNode("GraphPartNode")))
    if (row.toMap().value("name").toString() == "graph")
      EXPECT_EQ(row.toMap().value("meta").toMap().value("newAsset").toString(),
                "ShaderFunctionResource");
  PhGraph plays;
  EXPECT_TRUE(names(plays.createNode("GroupNode")).contains("mode"));
}

TEST_F(PhShaderFunctionEditTest, OffersTheNodesOfAnyShaderAndShowsThem) {
  ASSERT_TRUE(eventually([&] { return !model.nodes().isEmpty(); }));
  const QStringList kinds = model.nodeCatalog();
  for (const char *kind : {"ShaderMathNode", "ShaderPictureNode", "GroupNode",
                           "GraphPartNode", "GraphOutputNode", "CommentNode"})
    EXPECT_TRUE(kinds.contains(kind)) << kind;
  for (const char *kind : {"ShaderSurfaceNode", "ShaderLayerOutputNode",
                           "MathNode", "ForEachNode"})
    EXPECT_FALSE(kinds.contains(kind)) << kind;
  // It is nothing to look at by itself, and its nodes are.
  auto *view = qobject_cast<PhShaderGraphView *>(model.shaderView());
  ASSERT_NE(view, nullptr);
  EXPECT_FALSE(view->available());
  const QString id = model.addNode("ShaderColorNode", 0, 0);
  ASSERT_TRUE(eventually([&] { return !node("ShaderColorNode").isEmpty(); }));
  EXPECT_TRUE(isDrawn(id));
}

// How the wires are drawn is a setting, and an open graph follows it.
TEST_F(PhShaderGraphEditTest, ItsWiresAreDrawnAsTheSettingSays) {
  auto *settings = PhSettingsServer::section<PhGraphSettings>();
  ASSERT_NE(settings, nullptr);
  EXPECT_FALSE(model.curvedWires()) << "as they always were";
  int told = 0;
  QObject::connect(&model, &PhGraphModel::curvedWiresChanged,
                   [&told] { ++told; });
  const auto choose = [&](PhGraphWires wires) {
    settings->wires = wires;
    PhEngine::instance().getSubsystem<PhSettingsServer>().notifyChanged(
        PhTypeRegistry::getType<PhGraphSettings>(), "wires");
  };
  choose(PhGraphWires::Curved);
  EXPECT_TRUE(eventually([&] { return told == 1; }));
  EXPECT_TRUE(model.curvedWires());
  choose(PhGraphWires::Straight);
  EXPECT_TRUE(eventually([&] { return told == 2; }));
  EXPECT_FALSE(model.curvedWires());
}

TEST_F(PhLayerShaderEditTest, OffersOnlyTheNodesOfALayer) {
  ASSERT_TRUE(eventually([&] { return !model.nodes().isEmpty(); }));
  const QStringList kinds = model.nodeCatalog();
  EXPECT_TRUE(kinds.contains("ShaderLayerOutputNode"));
  EXPECT_TRUE(kinds.contains("ShaderPictureNode"));
  EXPECT_TRUE(kinds.contains("ShaderMathNode"));
  EXPECT_FALSE(kinds.contains("ShaderSurfaceNode"));
  EXPECT_FALSE(kinds.contains("ShaderFresnelNode"));
  EXPECT_FALSE(kinds.contains("MathNode"));
}

TEST_F(PhLayerShaderEditTest, ShowsAPictureWithItAndWhatIsWrongAtTheNode) {
  auto *view = qobject_cast<PhShaderGraphView *>(model.shaderView());
  ASSERT_NE(view, nullptr);
  ASSERT_TRUE(eventually([&] { return !view->source().isEmpty(); }))
      << graph->status().message;
  EXPECT_TRUE(view->available());
  EXPECT_FALSE(view->turns());
  EXPECT_NEAR(view->aspect(), 16.0 / 9.0, 0.01);
  EXPECT_TRUE(view->problem().isEmpty()) << view->problem().toStdString();

  // An edit draws it again.
  const QString before = view->source();
  model.removeNodes({node("ShaderPictureNode").value("id").toString()});
  EXPECT_TRUE(eventually([&] { return view->source() != before; }));

  model.addNode("ShaderLayerOutputNode", 0, 0);
  EXPECT_TRUE(eventually([&] {
    return std::ranges::any_of(model.nodes(), [](const QVariant &node) {
      return !node.toMap().value("problem").toString().isEmpty();
    });
  }));
  EXPECT_TRUE(eventually([&] { return !view->problem().isEmpty(); }));
  EXPECT_FALSE(view->source().isEmpty()) << "what drew before goes on";
}

TEST_F(PhLayerShaderEditTest, ANodeShowsWhatIsOnItsPin) {
  ASSERT_TRUE(eventually([&] { return !model.nodes().isEmpty(); }));
  EXPECT_TRUE(isDrawn(node("ShaderPictureNode").value("id").toString()));
  const QString noise = model.addNode("ShaderNoiseNode", 0, 0);
  ASSERT_TRUE(eventually([&] { return !node("ShaderNoiseNode").isEmpty(); }));
  EXPECT_TRUE(isDrawn(noise));
}

TEST_F(PhParticleGraphEditTest, ShowsParticlesThatGoByIt) {
  ASSERT_TRUE(eventually([&] { return !model.nodes().isEmpty(); }));
  // What is worked out for each particle is no picture.
  for (const QVariant &node : model.nodes())
    EXPECT_TRUE(node.toMap().value("previewPorts").toList().isEmpty());
  const QStringList kinds = model.nodeCatalog();
  EXPECT_TRUE(kinds.contains("ShaderParticleNode"));
  EXPECT_TRUE(kinds.contains("ShaderParticleBirthNode"));
  EXPECT_TRUE(kinds.contains("ShaderMathNode"));
  EXPECT_FALSE(kinds.contains("ShaderSurfaceNode"));
  EXPECT_FALSE(kinds.contains("ShaderPictureNode"));

  auto *view = qobject_cast<PhShaderGraphView *>(model.shaderView());
  ASSERT_NE(view, nullptr);
  ASSERT_TRUE(eventually([&] { return !view->source().isEmpty(); }))
      << graph->status().message;
  EXPECT_TRUE(view->turns());
  EXPECT_TRUE(view->problem().isEmpty()) << view->problem().toStdString();

  // They go on by themselves.
  const QString before = view->source();
  EXPECT_TRUE(eventually([&] { return view->source() != before; }));

  model.addNode("ShaderParticleStepNode", 0, 0);
  EXPECT_TRUE(eventually([&] {
    return std::ranges::any_of(model.nodes(), [](const QVariant &node) {
      return !node.toMap().value("problem").toString().isEmpty();
    });
  }));
  EXPECT_FALSE(view->source().isEmpty()) << "what went before goes on";
}

// Code on a node: its arguments are its pins as soon as it is written, an undo
// brings back the wire that went with one, and an error says its line.
TEST_F(PhLayerShaderEditTest, CodeHasThePinsItsArgumentsSay) {
  ASSERT_TRUE(eventually([&] { return !model.nodes().isEmpty(); }));
  model.addNode("ShaderCodeNode", 0, 0);
  ASSERT_TRUE(eventually([&] { return !node("ShaderCodeNode").isEmpty(); }));
  const QString id = node("ShaderCodeNode").value("id").toString();
  const auto inputs = [&] {
    QStringList names;
    for (const QVariant &port : node("ShaderCodeNode").value("inputs").toList())
      names.append(port.toMap().value("name").toString());
    return names;
  };
  const auto write = [&](const char *code) {
    model.setNodeProperty(id, "code", QString::fromUtf8(code));
  };
  write("float4 main(Picture source, float2 uv, float3 tint)\n"
        "{ return source.Sample(uv) * float4(tint, 1.0); }\n");
  ASSERT_TRUE(eventually([&] {
    return inputs() == QStringList{"source", "uv", "tint"};
  })) << inputs().join(",").toStdString();

  const auto portId = [&](const char *type, const char *side,
                          const char *name) {
    for (const QVariant &port : node(type).value(side).toList())
      if (port.toMap().value("name").toString() == name)
        return port.toMap().value("id").toString();
    return QString();
  };
  // Those the canvas draws. The graph keeps the wire of a pin that has gone,
  // which is how it comes back with the pin.
  const auto wires = [&] {
    QStringList pins;
    for (const QVariant &node : model.nodes())
      for (const char *side : {"inputs", "outputs"})
        for (const QVariant &port : node.toMap().value(side).toList())
          pins.append(port.toMap().value("id").toString());
    return std::ranges::count_if(model.connections(), [&](const QVariant &c) {
      return pins.contains(c.toMap().value("from").toString()) &&
             pins.contains(c.toMap().value("to").toString());
    });
  };
  const auto before = wires();
  model.connectPorts(portId("ShaderPictureNode", "outputs", "color"),
                     portId("ShaderCodeNode", "inputs", "tint"));
  ASSERT_TRUE(eventually([&] { return wires() == before + 1; }));

  write("float4 main(Picture source, float2 uv)\n"
        "{ return source.Sample(uv); }\n");
  ASSERT_TRUE(
      eventually([&] { return inputs() == QStringList{"source", "uv"}; }));
  EXPECT_TRUE(eventually([&] { return wires() == before; }));
  PhEngine::instance().getSubsystem<PhCommandServer>().undo();
  ASSERT_TRUE(eventually(
      [&] { return inputs() == QStringList{"source", "uv", "tint"}; }));
  EXPECT_TRUE(eventually([&] { return wires() == before + 1; }));

  // Read by the layer, so that there is a shader it is wrong in.
  model.connectPorts(portId("ShaderCodeNode", "outputs", "out"),
                     portId("ShaderLayerOutputNode", "inputs", "color"));
  write("float4 main(Picture source, float2 uv, float3 tint)\n"
        "{\n"
        "    return source.Sample(uvv);\n"
        "}\n");
  EXPECT_TRUE(eventually([&] {
    return node("ShaderCodeNode")
        .value("problem")
        .toString()
        .startsWith("Line 3: ");
  })) << node("ShaderCodeNode").value("problem").toString().toStdString();
}

// The plugin stays behind in an export, and what it compiled goes.
TEST_F(PhLayerShaderEditTest, AnExportTakesItsShaderAndNotThePlugin) {
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(eventually([&] { return !model.nodes().isEmpty(); }));
  model.setSceneId({});
  engine.getSubsystem<PhSceneServer>().unregisterScene(path);
  ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Show"));
  ASSERT_TRUE(engine.openProject(PhFilePath::toUtf8(root / "phantom.toml")));
  const PhExportReport report = phPlanExport();
  EXPECT_TRUE(report.succeeded) << ::testing::PrintToString(report.errors);
  EXPECT_EQ(
      std::ranges::count(report.files,
                         ".phantom/shaders/" + PhPluginManifest::platformTag()),
      1)
      << ::testing::PrintToString(report.files);
  EXPECT_EQ(
      std::ranges::count(report.plugins, "ShaderGraph", &PhExportPlugin::id),
      0);
  engine.closeProject();
}

TEST_F(PhSolidGraphEditTest, ShowsTheShapeAndTurnsIt) {
  auto *view = qobject_cast<PhShaderGraphView *>(model.shaderView());
  ASSERT_NE(view, nullptr);
  ASSERT_TRUE(eventually([&] { return !view->source().isEmpty(); }))
      << graph->status().message;
  EXPECT_TRUE(model.nodeCatalog().contains("ShaderSolidSphereNode"));
  EXPECT_FALSE(model.nodeCatalog().contains("ShaderSurfaceNode"));
  EXPECT_TRUE(view->turns());
  EXPECT_EQ(view->aspect(), 1.0);
  QString before = view->source();
  view->rotate(20.0, 0.0);
  EXPECT_NE(view->source(), before);

  before = view->source();
  model.setNodeProperty(node("ShaderSolidSphereNode").value("id").toString(),
                        "radius", 0.8);
  EXPECT_TRUE(eventually([&] { return view->source() != before; }));
}

// The same asset with a Geometry Output, as a new one is: its shape, that of
// the node selected, and what is wrong at a node.
TEST_F(PhGeometryGraphEditTest, ShowsTheGeometryOfTheNodeThatIsSelected) {
  auto &engine = PhEngine::instance();
  auto *view = qobject_cast<PhShaderGraphView *>(model.shaderView());
  ASSERT_NE(view, nullptr);
  ASSERT_TRUE(
      eventually([&] { return !node("GeometryOutputNode").isEmpty(); }));
  ASSERT_TRUE(eventually(
      [&] { return !view->source().isEmpty() && !view->summary().isEmpty(); }));
  EXPECT_TRUE(model.nodeCatalog().contains("GeometryScatterNode"));
  EXPECT_TRUE(model.nodeCatalog().contains("ShaderSolidSphereNode"))
      << "both kinds are in one graph";
  EXPECT_FALSE(model.nodeCatalog().contains("ShaderSurfaceNode"));
  EXPECT_TRUE(view->turns());
  EXPECT_TRUE(view->problem().isEmpty()) << view->problem().toStdString();
  const QString whole = view->summary();

  // The box before it is pushed in has six faces.
  view->setNode(node("GeometryShapeNode").value("id").toString().toStdString());
  EXPECT_TRUE(eventually([&] { return view->summary() != whole; }));
  EXPECT_TRUE(view->summary().contains("8 points, 6 faces"))
      << view->summary().toStdString();
  view->setNode({});
  EXPECT_TRUE(eventually([&] {
    return view->summary().contains("faces") &&
           !view->summary().contains(" 6 faces");
  }));

  const QString extrude = node("GeometryExtrudeNode").value("id").toString();
  model.setNodeProperty(extrude, "where", "nomal.y > 0");
  EXPECT_TRUE(eventually([&] {
    return node("GeometryExtrudeNode")
        .value("problem")
        .toString()
        .contains("nomal");
  }));
  EXPECT_TRUE(node("GeometryShapeNode").value("problem").toString().isEmpty());
  model.setNodeProperty(extrude, "where", "normal.y > 0");
  EXPECT_TRUE(eventually([&] {
    return node("GeometryExtrudeNode").value("problem").toString().isEmpty();
  }));
  EXPECT_TRUE(engine.findSubsystem<PhSceneServer>());
}

// The canvas follows the graph by a timer, which runs in an application.
int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
