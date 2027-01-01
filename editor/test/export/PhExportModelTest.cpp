#include "export/PhExportModel.hpp"

#include "PhEditor.hpp"
#include "export/PhExportDialog.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <os/PhFilePath.hpp>
#include <scene/PhLaunchSettings.hpp>
#include <settings/PhSettingsServer.hpp>
#include <PhProject.hpp>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QQuickItem>
#include <QQuickWidget>
#include <QTest>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

namespace fs = std::filesystem;

class PhExportModelTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    _root = fs::temp_directory_path() /
            ("ph_export_model_test_" + std::to_string(std::random_device{}()));
    fs::create_directories(_root / "user");
    fs::create_directories(_root / "exports");
    PhFilePath::setUserRoot(_root / "user");
    auto &engine = PhEngine::instance();
    ASSERT_TRUE(engine.initialize());
    const std::string project = PhFilePath::toUtf8(_root / "project");
    ASSERT_TRUE(PhProject::create(project, "Show"));
    ASSERT_NE(engine.openProject(project), nullptr);
  }
  static void TearDownTestSuite() {
    PhEngine::instance().finalize();
    fs::remove_all(_root);
  }
  void SetUp() override {
    *PhSettingsServer::section<PhExportSettings>() = {};
    model.prepare(path("exports"));
  }

  static QString path(const std::string &inRoot) {
    return QDir::fromNativeSeparators(
        QString::fromStdString(PhFilePath::toUtf8(_root / inRoot)));
  }

  static fs::path _root;
  PhExportModel model;
};
fs::path PhExportModelTest::_root;

TEST_F(PhExportModelTest, TheFolderFollowsTheNameUntilItIsChosen) {
  EXPECT_TRUE(model.application());
  EXPECT_EQ(model.name(), "Show");
  EXPECT_EQ(model.folder(), path("exports/Show"));
  model.setName("Festival");
  EXPECT_EQ(model.folder(), path("exports/Festival"));
  model.setApplication(false);
  EXPECT_EQ(model.folder(), path("exports/Festival Runtime"));
  model.setApplication(true);

  model.setFolder(path("exports/mine"));
  EXPECT_EQ(model.folder(), path("exports/mine"));
  model.setName("Other");
  EXPECT_EQ(model.folder(), path("exports/mine"));
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();

  // One with other things in it is where the folder goes.
  fs::create_directories(_root / "full");
  std::ofstream(_root / "full" / "letter.txt") << "mine";
  model.setFolder(path("full"));
  EXPECT_EQ(model.folder(), path("full/Other"));
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();
  // An earlier export is written over.
  fs::create_directories(_root / "earlier");
  std::ofstream(_root / "earlier" / PhExportedApp::kFile) << "[app]\n";
  model.setFolder(path("earlier"));
  EXPECT_EQ(model.folder(), path("earlier"));
  // One for macOS too, but not a folder of applications.
  const fs::path resources = _root / "mac" / "Show.app/Contents/Resources";
  fs::create_directories(resources);
  std::ofstream(resources / PhExportedApp::kFile) << "[app]\n";
  model.setFolder(path("mac"));
  EXPECT_EQ(model.folder(), path("mac"));
  fs::create_directories(_root / "mac" / "Letters.app");
  model.setFolder(path("mac"));
  EXPECT_EQ(model.folder(), path("mac/Other"));
}

TEST_F(PhExportModelTest, SaysWhatIsWrongWithAName) {
  model.setName("What?");
  EXPECT_TRUE(model.problem().contains("What?"));
  model.setName("Fine");
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();
  model.setCompany("a/b");
  EXPECT_FALSE(model.problem().isEmpty());
  // The runtime as it is has no name to give.
  model.setApplication(false);
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();
}

TEST_F(PhExportModelTest, IsKeptWithTheProject) {
  // The project's own name is not written down: it may change.
  model.setName("Show");
  EXPECT_TRUE(PhSettingsServer::section<PhExportSettings>()->name.empty());
  model.setName("Festival");
  model.setIcon(path("project/assets/icon.png"));
  EXPECT_EQ(model.icon(), "assets://icon.png");
  model.setCarriesOutputs(false);
  // Encrypted from the start, with nothing to hand on beside it.
  EXPECT_EQ(model.encryption(), 1);
  model.setEncryption(2);
  EXPECT_TRUE(model.compressTextures());
  model.setCompressTextures(false);
  EXPECT_FALSE(model.installer());
  model.setInstaller(true);
  EXPECT_FALSE(model.isSigned());
  model.setSigned(true);
  model.keep();
  auto &server = PhEngine::instance().getSubsystem<PhSettingsServer>();
  *PhSettingsServer::section<PhExportSettings>() = {};
  server.loadScope(PhSettingsScope::Project);
  EXPECT_EQ(model.name(), "Festival");
  EXPECT_EQ(model.icon(), "assets://icon.png");
  EXPECT_FALSE(model.carriesOutputs());
  EXPECT_EQ(model.encryption(), 2);
  EXPECT_FALSE(model.compressTextures());
  EXPECT_TRUE(model.installer());
  EXPECT_TRUE(model.isSigned());
}

// An export that opens no scene runs nothing, and nobody is told until then.
TEST_F(PhExportModelTest, StartsWithASceneWithoutBeingTold) {
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  auto *launch = PhSettingsServer::section<PhLaunchSettings>();
  ASSERT_NE(launch, nullptr);
  launch->scenes.clear();
  EXPECT_EQ(model.scene(), -1); // the project has none yet
  const auto file = [](const char *name) {
    return path("project/assets") + "/" + name;
  };
  for (const char *name : {"First.asset", "Second.asset"})
    ASSERT_TRUE(assets.createAsset("Scene3d", file(name).toStdString()));

  model.prepare(path("exports"));
  EXPECT_EQ(model.scenes(), (QStringList{"First", "Second"}));
  EXPECT_EQ(model.scene(), 0);
  // The one that is worked on, and nothing is written before the export is.
  model.prepare(path("exports"), file("Second.asset"));
  EXPECT_EQ(model.scene(), 1);
  EXPECT_TRUE(launch->scenes.empty());
  model.keep();
  EXPECT_EQ(launch->scenes, std::vector<std::string>{"assets://Second.asset"});
  // What the project says goes over what is worked on.
  model.prepare(path("exports"), file("First.asset"));
  EXPECT_EQ(model.scene(), 1);
  model.setScene(0);
  model.keep();
  EXPECT_EQ(launch->scenes, std::vector<std::string>{"assets://First.asset"});

  // Several stay as they are.
  launch->scenes = {"assets://Second.asset", "assets://First.asset"};
  model.prepare(path("exports"));
  EXPECT_EQ(model.scene(), -1);
  EXPECT_EQ(model.launchCount(), 2);
  model.keep();
  EXPECT_EQ(launch->scenes.size(), 2u);
  launch->scenes.clear();
}

TEST_F(PhExportModelTest, TheDialogStartsWhatWasChosen) {
  QString started;
  bool goes = false;
  PhExportDialog dialog(nullptr, [&](const QString &folder) {
    started = folder;
    return goes;
  });
  dialog.present(path("exports"));
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&dialog));
  auto *view = dialog.findChild<QQuickWidget *>();
  ASSERT_NE(view, nullptr);
  ASSERT_EQ(view->status(), QQuickWidget::Ready);
  auto *shown = dialog.findChild<PhExportModel *>();
  ASSERT_NE(shown, nullptr);
  if (const QString shot = qEnvironmentVariable("PH_TEST_SCREENSHOT");
      !shot.isEmpty()) {
    QTest::qWait(300);
    dialog.grab().save(shot);
  }

  shown->setName("What?");
  shown->requestStart();
  EXPECT_TRUE(started.isEmpty());
  shown->setName("Festival");
  shown->requestStart();
  EXPECT_EQ(started, path("exports/Festival"));
  EXPECT_TRUE(dialog.isVisible());
  goes = true;
  shown->requestStart();
  EXPECT_FALSE(dialog.isVisible());
}
} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  // Not the system's own: that of macOS draws with a window's help, and there
  // is none.
  qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
  ::testing::InitGoogleTest(&argc, argv);
  QApplication app(argc, argv);
  return RUN_ALL_TESTS();
}
