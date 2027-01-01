#include "output/PhMovieRenderModel.hpp"

#include "PhEditor.hpp"
#include "output/PhMovieRenderDialog.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhProviderServer.hpp>
#include <os/PhFilePath.hpp>
#include <render/PhShotRenderer.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <PhProject.hpp>

#include <QApplication>
#include <QFile>
#include <QQuickItem>
#include <QQuickWidget>
#include <QTest>
#include <filesystem>
#include <memory>
#include <random>
#include <string>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

namespace fs = std::filesystem;

class PhMovieRenderModelTest : public ::testing::Test {
protected:
  static fs::path _root;

  static void SetUpTestSuite() {
    // This process's own: the settings are written there.
    _root =
        fs::temp_directory_path() / ("ph_movie_render_model_test_" +
                                     std::to_string(std::random_device{}()));
    fs::create_directories(_root / "user");
    PhFilePath::setUserRoot(_root / "user");
    auto &engine = PhEngine::instance();
    ASSERT_TRUE(engine.initialize());
    const std::string project = PhFilePath::toUtf8(_root / "project");
    ASSERT_TRUE(PhProject::create(project, "Show"));
    ASSERT_NE(engine.openProject(project), nullptr);
    make("SceneComposite", "Wall.asset", [](PhScene &scene) {
      for (const char *name : {"Main", "Side"}) {
        auto *node =
            dynamic_cast<PhSceneComposite &>(scene).rootLayer()->addChild(
                std::make_unique<PhLayer>(name));
        node->setSize(name == std::string("Main") ? PhVector2f(640.0f, 360.0f)
                                                  : PhVector2f(101.0f, 50.0f));
        node->addComponent(std::make_shared<PhCanvasLayerComponent>());
      }
    });
    make("Scene3d", "Room.asset", [](PhScene &scene) {
      dynamic_cast<PhScene3d &>(scene)
          .rootNode()
          ->addChild(std::make_unique<PhNode3d>("Eye"))
          ->addComponent(std::make_shared<PhCameraComponent3d>());
    });
    make("GraphScene", "Logic.asset", [](PhScene &) {});
  }
  static void TearDownTestSuite() {
    PhEngine::instance().finalize();
    fs::remove_all(_root);
  }

  template <typename Fill>
  static void make(const char *type, const char *name, Fill fill) {
    auto &engine = PhEngine::instance();
    auto &scenes = engine.getSubsystem<PhSceneServer>();
    const std::string path =
        PhFilePath::toUtf8(PhFilePath::assetsRoot() / name);
    ASSERT_TRUE(engine.getSubsystem<PhAssetServer>().createAsset(type, path));
    const auto runtime =
        scenes.findRuntimeForSceneId(scenes.openSceneAsset(path));
    ASSERT_NE(runtime, nullptr);
    ASSERT_TRUE(runtime->runTaskSync([&](PhScene &scene) { fill(scene); }));
  }
  static QString asset(const char *name) {
    return QString::fromStdString(
        PhFilePath::toUtf8(PhFilePath::assetsRoot() / name));
  }
  static int indexOf(const QStringList &list, const QString &start) {
    for (int i = 0; i < list.size(); ++i)
      if (list[i].startsWith(start))
        return i;
    return -1;
  }
};
fs::path PhMovieRenderModelTest::_root;

TEST_F(PhMovieRenderModelTest, OffersTheOpenScenesThatHaveAPicture) {
  PhMovieRenderModel model;
  model.prepare(asset("Wall.asset"));
  EXPECT_EQ(model.scenes(), QStringList({"Room", "Wall"}));
  EXPECT_EQ(model.scene(), 1);
  EXPECT_EQ(model.views(), QStringList({"Main", "Side"}));
  EXPECT_EQ(model.width(), 640);
  EXPECT_EQ(model.height(), 360);
  // One that draws nothing may still have to run.
  const auto others = model.others();
  ASSERT_EQ(others.size(), 2);
  EXPECT_EQ(others[0].toMap().value("name"), "Logic");
  EXPECT_FALSE(others[0].toMap().value("runs").toBool());
  model.setRuns(others[0].toMap().value("asset").toString(), true);
  EXPECT_EQ(model.settings().scenes.size(), 2u);

  model.setScene(0);
  EXPECT_EQ(model.views(), QStringList({"Eye"}));
  EXPECT_EQ(model.settings().scenes,
            std::vector<std::string>{asset("Room.asset").toStdString()});
}

TEST_F(PhMovieRenderModelTest, TheFileFollowsTheFormatUntilItIsChosen) {
  PhMovieRenderModel model;
  model.prepare(asset("Wall.asset"));
  const int png = indexOf(model.formats(), "PNG");
  const int exr = indexOf(model.formats(), "EXR");
  // At first one file, and not one for each frame.
  if (indexOf(model.formats(), "MP4") < 0) {
    EXPECT_TRUE(model.file().endsWith("/renders/Wall.mov"))
        << model.file().toStdString();
    EXPECT_FALSE(model.formatNote().isEmpty());
  } else {
    EXPECT_TRUE(model.file().endsWith("/renders/Wall.mp4"))
        << model.file().toStdString();
    EXPECT_TRUE(model.formatNote().isEmpty());
  }
  ASSERT_GE(png, 0);
  ASSERT_GE(exr, 0);
  model.setFormat(png);
  EXPECT_EQ(model.format(), png);
  EXPECT_TRUE(model.file().endsWith("/renders/Wall/Wall.####.png"))
      << model.file().toStdString();
  EXPECT_TRUE(model.takesAlpha());
  EXPECT_EQ(model.colors(), QStringList({"SDR"}));
  model.setAlpha(true);
  model.setFormat(exr);
  EXPECT_TRUE(model.file().endsWith("/renders/Wall/Wall.####.exr"))
      << model.file().toStdString();
  EXPECT_TRUE(model.alpha());
  EXPECT_EQ(model.colors(), QStringList({"Linear light"}));
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();

  // Another scene has another name; a file that was chosen stays.
  model.setScene(0);
  EXPECT_TRUE(model.file().endsWith("/renders/Room/Room.####.exr"))
      << model.file().toStdString();
  // Whichever format it was, and not only the first in the list; so it does
  // when the dialog is opened again.
  model.setFormat(png);
  model.setScene(1);
  EXPECT_EQ(model.format(), png);
  model.prepare(asset("Wall.asset"));
  EXPECT_EQ(model.format(), png);
  EXPECT_TRUE(model.file().endsWith("/renders/Wall/Wall.####.png"))
      << model.file().toStdString();
  model.setScene(0);
  // With the drive, where there are any.
  const QString chosen =
      QString::fromStdString(PhFilePath::toUtf8(_root / "take"));
  model.setFile(chosen + ".####.png");
  EXPECT_EQ(model.format(), png);
  model.setScene(1);
  EXPECT_EQ(model.file(), chosen + ".####.png");
  model.setFile(chosen + " two");
  EXPECT_EQ(model.format(), png);
  EXPECT_EQ(model.file(), chosen + " two.png");

  // Written by the project, and read so; a name alone stays in its folder.
  model.setFile("project://renders/first.png");
  EXPECT_EQ(model.file(), "project://renders/first.png");
  EXPECT_TRUE(PhFilePath::fromUtf8(model.settings().file).is_absolute());
  model.setFile("second");
  EXPECT_EQ(model.file(), "project://renders/second.png");
}

TEST_F(PhMovieRenderModelTest, AMovIsOneFileThatMayBeSeeThroughOrHdr) {
  PhMovieRenderModel model;
  model.prepare(asset("Wall.asset"));
  const int mov = indexOf(model.formats(), "MOV");
  ASSERT_GE(mov, 0);
  model.setFormat(mov);
  EXPECT_TRUE(model.file().endsWith("/renders/Wall.mov"))
      << model.file().toStdString();
  EXPECT_TRUE(model.takesAlpha());
  EXPECT_EQ(model.colors(), QStringList({"SDR", "HDR (PQ)", "HDR (HLG)"}));
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();
}

TEST_F(PhMovieRenderModelTest, AnExrHoldsMoreThanColours) {
  PhMovieRenderModel model;
  model.prepare(asset("Room.asset"));
  const int exr = indexOf(model.formats(), "EXR");
  ASSERT_GE(exr, 0);
  model.setFormat(indexOf(model.formats(), "PNG"));
  EXPECT_FALSE(model.takesPasses());
  model.setFormat(exr);
  EXPECT_TRUE(model.takesPasses());
  EXPECT_TRUE(model.hasDepth());
  model.setPasses(true);
  EXPECT_TRUE(model.settings().passes);
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();
  model.setScene(1); // a composite, which has masks alone
  EXPECT_TRUE(model.takesPasses());
  EXPECT_FALSE(model.hasDepth());
  EXPECT_TRUE(model.settings().passes);
  model.setFormat(indexOf(model.formats(), "PNG"));
  EXPECT_FALSE(model.takesPasses());
  EXPECT_FALSE(model.settings().passes);
}

TEST_F(PhMovieRenderModelTest, TheSamplesStayWhateverIsRendered) {
  PhMovieRenderModel model;
  model.prepare(asset("Wall.asset"));
  EXPECT_EQ(model.samples(), 1);
  model.setSamples(1000);
  EXPECT_EQ(model.samples(), 256);
  model.setSamples(16);
  model.setShutterAngle(90.0);
  model.setScene(0);
  EXPECT_EQ(model.settings().samples, 16);
  EXPECT_EQ(model.settings().shutterAngle, 90.0);
}

TEST_F(PhMovieRenderModelTest, VariationsAreReadWithTheOpenScenes) {
  PhMovieRenderModel model;
  model.prepare(asset("Room.asset"));
  model.setFormat(indexOf(model.formats(), "PNG"));
  EXPECT_EQ(model.movies(), 0);
  model.setVariations(
      "Eye.fieldOfView = 30..90 x 3\n\n@Eye.position.y = 1, 2\n");
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();
  EXPECT_EQ(model.movies(), 6);
  EXPECT_TRUE(model.moviesFolder().endsWith("/renders/Room"))
      << model.moviesFolder().toStdString();
  model.setVariationMix(1);
  EXPECT_TRUE(model.problem().contains("as many"))
      << model.problem().toStdString();
  model.setVariationMix(2);
  model.setVariationCount(7);
  EXPECT_EQ(model.movies(), 7);
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();
  model.setVariations("Ear.fieldOfView = 30, 40");
  EXPECT_TRUE(model.problem().contains("Ear")) << model.problem().toStdString();
  // Another scene, which has no such thing either.
  model.setVariations("Eye.fieldOfView = 30, 40");
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();
  model.setScene(1);
  EXPECT_FALSE(model.problem().isEmpty());
  model.setVariations("");
  EXPECT_EQ(model.movies(), 0);
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();
}

class NoRenderer : public PhShotRendererProvider {
public:
  std::string name() const override { return "Slow"; }
  std::unique_ptr<PhShotRenderer> create(std::string &) override { return {}; }
};

TEST_F(PhMovieRenderModelTest, OffersTheRenderersThereAre) {
  PhMovieRenderModel model;
  model.prepare(asset("Room.asset"));
  // The plugins' of this build are not loaded here.
  ASSERT_EQ(model.renderers().size(), 1);
  EXPECT_EQ(model.renderer(), 0);
  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  providers.add(std::make_shared<NoRenderer>());
  ASSERT_EQ(model.renderers().size(), 2);
  EXPECT_EQ(model.renderers()[1], "Slow");
  model.setRenderer(1);
  model.setRays(0);
  model.setDenoise(false);
  EXPECT_EQ(model.renderer(), 1);
  EXPECT_EQ(model.settings().renderer, "Slow");
  EXPECT_EQ(model.settings().quality.rays, 1);
  EXPECT_FALSE(model.settings().quality.denoise);
  model.setRenderer(0);
  EXPECT_TRUE(model.settings().renderer.empty());
  providers.remove(PhShotRendererProvider::kKind, "Slow");
}

TEST_F(PhMovieRenderModelTest, SaysWhatIsInTheWay) {
  PhMovieRenderModel model;
  model.prepare(asset("Wall.asset"));
  model.setFormat(indexOf(model.formats(), "PNG"));
  model.setDuration(0.0);
  EXPECT_FALSE(model.problem().isEmpty());
  model.setDuration(1.0);
  EXPECT_TRUE(model.problem().isEmpty()) << model.problem().toStdString();

  model.setFile(QString::fromStdString(PhFilePath::toUtf8(_root / "a.##.png")));
  EXPECT_TRUE(model.fileInTheWay().isEmpty());
  // The first picture it would write is of the frame it starts at.
  model.setStart(0.5);
  model.setRate(indexOf(model.rates(), "24"));
  QFile there(QString::fromStdString(PhFilePath::toUtf8(_root / "a.12.png")));
  ASSERT_TRUE(there.open(QIODevice::WriteOnly));
  EXPECT_TRUE(model.fileInTheWay().endsWith("a.12.png"))
      << model.fileInTheWay().toStdString();
}

TEST_F(PhMovieRenderModelTest, TheDialogShowsTheSettingsAndThenTheRender) {
  PhMovieRenderDialog dialog(nullptr, [] { return true; });
  dialog.present(asset("Wall.asset"));
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&dialog));
  auto *view = dialog.findChild<QQuickWidget *>();
  ASSERT_NE(view, nullptr);
  ASSERT_EQ(view->status(), QQuickWidget::Ready);
  auto *model = dialog.findChild<PhMovieRenderModel *>();
  ASSERT_NE(model, nullptr);
  model->setFormat(indexOf(model->formats(), "PNG"));

  EXPECT_FALSE(model->job().value("active").toBool());
  model->requestStart();
  EXPECT_TRUE(model->job().value("active").toBool());
  model->stop();
  ASSERT_TRUE(QTest::qWaitFor(
      [&] {
        PhEngine::instance().update();
        return model->job().value("over").toBool();
      },
      60'000));
  model->dismiss();
  EXPECT_FALSE(model->job().value("active").toBool());
}

// Last: it leaves the project the others are about.
TEST_F(PhMovieRenderModelTest, AFileChosenInOneProjectIsNotAnothers) {
  PhMovieRenderModel model;
  model.prepare(asset("Wall.asset"));
  model.setFile("project://renders/take.png");
  model.prepare(asset("Wall.asset"));
  EXPECT_EQ(model.file(), "project://renders/take.png");

  const std::string other = PhFilePath::toUtf8(_root / "other");
  ASSERT_TRUE(PhProject::create(other, "Other"));
  ASSERT_NE(PhEngine::instance().openProject(other), nullptr);
  make("SceneComposite", "Wall.asset", [](PhScene &scene) {
    dynamic_cast<PhSceneComposite &>(scene)
        .rootLayer()
        ->addChild(std::make_unique<PhLayer>("Main"))
        ->addComponent(std::make_shared<PhCanvasLayerComponent>());
  });
  model.prepare(asset("Wall.asset"));
  EXPECT_FALSE(model.file().contains("take")) << model.file().toStdString();
  EXPECT_TRUE(model.file().startsWith("project://renders/Wall"))
      << model.file().toStdString();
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
