// A shader graph on the canvas: only its own nodes to add, what the compiler
// has against one shown at it, and a picture of what it looks like.

#include "PhEditor.hpp"
#include "graph/PhGraphModel.hpp"
#include "graph/PhShaderGraphView.hpp"
#include "settings/PhGraphSettings.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/PhCommandServer.hpp>
#include <core/PhProviderServer.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginManifest.hpp>
#include <plugin/PhProjectExport.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/graph/PhCompiledGraphResource.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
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
    graph = std::dynamic_pointer_cast<PhCompiledGraphResource>(
        assets.openAsset(path));
    ASSERT_TRUE(graph);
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

  QVariantMap node(const QString &type) const {
    for (const QVariant &node : model.nodes())
      if (node.toMap().value("type").toString() == type)
        return node.toMap();
    return {};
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

// The canvas follows the graph by a timer, which runs in an application.
int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
