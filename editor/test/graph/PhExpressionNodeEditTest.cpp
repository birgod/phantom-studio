// An Expression node on the canvas: its pins follow the formula as it is
// typed, and what is wrong with it is shown at the node.

#include "PhEditor.hpp"
#include "graph/PhGraphModel.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/PhCommandServer.hpp>
#include <os/PhFilePath.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>

#include <QElapsedTimer>
#include <QGuiApplication>
#include <chrono>
#include <filesystem>
#include <functional>
#include <thread>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

class PhExpressionNodeEditTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    auto &engine = PhEngine::instance();
    projectBefore = PhFilePath::projectRoot();
    assetsBefore = PhFilePath::assetsRoot();
    root = fs::temp_directory_path() / "PhExpressionNodeEditTest";
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    PhFilePath::setProjectRoot(root);
    PhFilePath::setAssetsRoot(root / "assets");
    ASSERT_TRUE(engine.getSubsystem<PhAssetServer>().createAsset(
        "GraphResource", path));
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
  QStringList inputs() const {
    QStringList names;
    for (const QVariant &port : node("ExpressionNode").value("inputs").toList())
      names.append(port.toMap().value("name").toString());
    return names;
  }
  QString problem() const {
    return node("ExpressionNode").value("problem").toString();
  }

  const std::string path = "assets://Values.graph";
  fs::path root;
  fs::path projectBefore;
  fs::path assetsBefore;
  PhGraphModel model;
};

} // namespace

TEST_F(PhExpressionNodeEditTest, ShowsItsPinsAndWhatIsWrongAsItIsTyped) {
  ASSERT_TRUE(model.nodeCatalog().contains("ExpressionNode"));
  model.addNode("ExpressionNode", 0, 0);
  ASSERT_TRUE(eventually([&] { return !node("ExpressionNode").isEmpty(); }));
  EXPECT_EQ(inputs(), (QStringList{"a", "b"}));
  EXPECT_TRUE(problem().isEmpty()) << problem().toStdString();
  const QString id = node("ExpressionNode").value("id").toString();
  const auto write = [&](const char *formula) {
    model.setNodeProperty(id, "expression", QString::fromUtf8(formula));
  };

  write("speed * (time");
  EXPECT_TRUE(eventually([&] { return problem().contains("not closed"); }))
      << problem().toStdString();
  EXPECT_EQ(inputs(), (QStringList{"a", "b"})) << "until it can be read";

  write("speed * (time + offset)");
  EXPECT_TRUE(eventually([&] {
    return problem().isEmpty() && inputs() == QStringList{"speed", "offset"};
  })) << problem().toStdString();

  PhEngine::instance().getSubsystem<PhCommandServer>().undo();
  PhEngine::instance().getSubsystem<PhCommandServer>().undo();
  EXPECT_TRUE(eventually([&] {
    return problem().isEmpty() && inputs() == QStringList{"a", "b"};
  })) << problem().toStdString();
}

// Words on the canvas: nothing to wire, and as high as what they say.
TEST_F(PhExpressionNodeEditTest, ACommentHasNoPins) {
  model.addNode("CommentNode", 0, 0);
  ASSERT_TRUE(eventually([&] { return !node("CommentNode").isEmpty(); }));
  EXPECT_TRUE(node("CommentNode").value("isComment").toBool());
  EXPECT_TRUE(node("CommentNode").value("inputs").toList().isEmpty());
  EXPECT_TRUE(node("CommentNode").value("outputs").toList().isEmpty());

  model.setNodeProperty(node("CommentNode").value("id").toString(), "text",
                        QString::fromUtf8("照明の調整"));
  EXPECT_TRUE(eventually([&] {
    return node("CommentNode").value("comment").toString() ==
           QString::fromUtf8("照明の調整");
  }));

  const qreal line = model.textHeight("One line", 400, 12);
  EXPECT_GT(line, 10);
  EXPECT_NEAR(model.textHeight("One\nTwo", 400, 12), 2 * line, 2);
  EXPECT_GT(model.textHeight("Some words that do not fit", 40, 12), 2 * line);
}

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication application(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
