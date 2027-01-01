#include "viewport/PhScene3dView.hpp"

#include "PhEditor.hpp"
#include "PhEngine.hpp"
#include "common/PhSelectionModel.hpp"
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QCoreApplication>
#include <QCursor>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QHoverEvent>
#include <QVariantMap>
#include <algorithm>
#include <chrono>
#include <future>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

template <typename Predicate> bool waitUntil(Predicate predicate) {
  QElapsedTimer timer;
  timer.start();
  while (!predicate() && timer.elapsed() < 2000) {
    PhEditor::instance().updateEngine();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return predicate();
}

// The scene the way the window opens it: the editor camera is already framed,
// the view is handed its node.
class PhScene3dViewTest : public ::testing::TestWithParam<bool> {
protected:
  // All the view needs of an engine, so the test runs without a GPU.
  static void SetUpTestSuite() {
    auto &engine = PhEngine::instance();
    if (!engine.findSubsystem<PhSettingsServer>())
      engine.registerSubsystem(std::make_unique<PhSettingsServer>());
  }

  void SetUp() override {
    auto node = std::make_unique<PhNode3d>("EditorCamera");
    node->transform().setPosition(kPosition);
    node->transform().lookAt(PhVector3f::Zero());
    node->addComponent(std::make_shared<PhCameraComponent3d>());
    cameraId = node->id();
    camera = node.get();
    scene->rootNode()->addChild(std::move(node));

    runtime = std::make_shared<PhSceneRuntime>(scene);
    runtime->setThreaded(GetParam());
    QObject::connect(&view, &PhScene3dView::cameraStateChanged,
                     [this] { ++stateChanges; });
    QObject::connect(&view, &PhScene3dView::projectionChanged,
                     [this] { ++projectionChanges; });
    view.setRuntime(runtime);
    view.setSceneId(scene->id());
    view.setCameraNodeId(cameraId);
  }

  void TearDown() override {
    view.clearScene();
    runtime->setThreaded(false);
    runtime->flush();
  }

  bool waitForState() {
    return waitUntil([this] {
      if (!runtime->isThreaded())
        runtime->flush();
      return stateChanges > 0;
    });
  }

  // Every axis where the camera sees it.
  void expectAxesSeenBy(const PhQuaternionf &rotation) {
    const PhVector3f directions[] = {{1, 0, 0},  {-1, 0, 0}, {0, 1, 0},
                                     {0, -1, 0}, {0, 0, 1},  {0, 0, -1}};
    const QVariantList axes = view.navGizmoAxes();
    ASSERT_EQ(axes.size(), 6);
    for (int i = 0; i < 6; ++i) {
      const PhVector3f seen = rotation.inverse() * directions[i];
      const QVariantMap axis = axes[i].toMap();
      EXPECT_NEAR(axis["nx"].toDouble(), seen.x(), 1e-4) << "axis " << i;
      EXPECT_NEAR(axis["ny"].toDouble(), seen.y(), 1e-4) << "axis " << i;
      EXPECT_NEAR(axis["depth"].toDouble(), seen.z(), 1e-4) << "axis " << i;
    }
  }

  PhQuaternionf cameraRotation() {
    PhQuaternionf rotation;
    runtime->runTaskSync(
        [&](PhScene &) { rotation = camera->transform().rotation(); });
    return rotation;
  }

  const PhVector3f kPosition{3.0f, 3.0f, -3.0f};
  std::shared_ptr<PhScene3d> scene = std::make_shared<PhScene3d>();
  PhNode3d *camera = nullptr;
  std::string cameraId;
  std::shared_ptr<PhSceneRuntime> runtime;
  // Before the view, whose signals count into them to its end.
  int stateChanges = 0;
  int projectionChanges = 0;
  PhScene3dView view;
};

TEST_P(PhScene3dViewTest, TheAxisGizmoFollowsTheCameraBeforeItIsMoved) {
  ASSERT_TRUE(waitForState());
  const PhQuaternionf rotation = cameraRotation();
  ASSERT_FALSE(rotation.isApprox(PhQuaternionf::Identity(), 1e-2f));
  expectAxesSeenBy(rotation);
}

// What a session restores is set right after the camera, and the first reading
// of the camera must find it there rather than take it back.
TEST_P(PhScene3dViewTest, ARestoredVantageAndProjectionSurviveTheFirstReading) {
  const PhVector3f position{-2.0f, 5.0f, 1.0f};
  const PhVector3f target{0.5f, 1.0f, 0.0f};
  view.applyCameraState(position, target);
  view.setOrthographic(true);

  ASSERT_TRUE(waitForState());
  // The readings still on their way.
  runtime->runTaskSync([](PhScene &) {});
  QCoreApplication::processEvents();
  QCoreApplication::processEvents();

  EXPECT_TRUE(view.isOrthographic());
  EXPECT_EQ(projectionChanges, 1);
  EXPECT_TRUE(view.cameraPosition().isApprox(position, 1e-4f));
  EXPECT_TRUE(view.cameraTarget().isApprox(target, 1e-4f));
  expectAxesSeenBy(cameraRotation());
}

// Drawing a large scene again for every move of a hand over it kept the GPU at
// work for nothing. What lights up under the pointer is drawn all the same.
TEST_P(PhScene3dViewTest, APointerThatOnlyPassesOverDoesNotDrawTheSceneAgain) {
  auto thing = std::make_unique<PhNode3d>("Thing");
  PhNode3d *node = thing.get();
  const std::string id = node->id();
  runtime->runTaskSync([&](PhScene &) {
    scene->rootNode()->addChild(std::move(thing));
    // Not to wait a sixtieth of a second for each answer.
    scene->setFrameRate(PhFrameRate::Fps_Custom);
    scene->setCustomFrameRate(480.0f);
  });
  view.setSize({400.0, 300.0});
  PhSelectionModel selection;
  view.setSelectionModel(&selection);
  selection.selectObjectId(PhSelectionModel::Kind::Node, id, scene->id());

  // To the scene, back to the view, and the same for what the view then asks.
  const auto settle = [&] {
    for (int i = 0; i < 4; ++i) {
      std::promise<void> there;
      runtime->postLook([&there](PhScene &) {
        there.set_value();
        return false;
      });
      if (!runtime->isThreaded())
        runtime->update();
      there.get_future().wait();
      QCoreApplication::processEvents();
    }
  };
  // A name given behind the scene's back is published with the next step that
  // takes the scene to have changed, which is one that draws it.
  const auto isDrawnFor = [&](const QPointF &at) {
    const std::string name = "At " + std::to_string(at.x());
    runtime->postLook([&](PhScene &) {
      node->setName(name);
      return false;
    });
    settle();
    QHoverEvent move(QEvent::HoverMove, at, at, at);
    QCoreApplication::sendEvent(&view, &move);
    settle();
    const auto directory = runtime->latestObjectDirectory();
    return std::ranges::any_of(directory->objects, [&](const auto &object) {
      return object.name == name;
    });
  };
  settle();

  int drawn = 0;
  int lit = 0;
  Qt::CursorShape cursor = view.cursor().shape();
  for (int x = 4; x < 400; x += 6) {
    const bool isDrawn = isDrawnFor({static_cast<double>(x), 150.0});
    drawn += isDrawn ? 1 : 0;
    const Qt::CursorShape now = view.cursor().shape();
    lit += now != Qt::ArrowCursor ? 1 : 0;
    if (now != cursor)
      EXPECT_TRUE(isDrawn) << "a handle lit up, or went out, at " << x;
    cursor = now;
  }
  EXPECT_GT(lit, 0) << "no handle was met";
  EXPECT_LT(lit, 40);
  EXPECT_GT(drawn, 1);
  EXPECT_LT(drawn, 12);

  view.setSelectionModel(nullptr);
}

INSTANTIATE_TEST_SUITE_P(RuntimeModes, PhScene3dViewTest, ::testing::Bool());
} // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
