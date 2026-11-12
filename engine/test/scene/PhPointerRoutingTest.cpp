#include <PhCameraComponent2d.hpp>
#include <PhCameraFeed.hpp>
#include <PhCameraSourceLayerComponent.hpp>
#include <PhCanvasLayerComponent.hpp>
#include <PhColliderComponent2d.hpp>
#include <PhEngine.hpp>
#include <PhInputServer.hpp>
#include <PhLayer.hpp>
#include <PhNode2d.hpp>
#include <PhPointerRouting.hpp>
#include <PhScene2d.hpp>
#include <PhSceneComposite.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

// A pointer on a picture of a 2D scene, taken to what it hit: the 2D scene's
// hooks, the composite's routes from canvas pixels to the camera layers on
// them, and the whole way from the input server's records.
namespace {

// What a node was told, in order.
class Heard : public PhComponent2d {
public:
  std::vector<std::string> told;
  PhVector2f last{0.0f, 0.0f};
  void note(const char *what, const PhPointerEvent2d &e) {
    told.emplace_back(what);
    last = e.position;
  }
  void onPointerDown(const PhPointerEvent2d &e) override { note("down", e); }
  void onPointerUp(const PhPointerEvent2d &e) override { note("up", e); }
  void onPointerEnter(const PhPointerEvent2d &e) override { note("enter", e); }
  void onPointerExit(const PhPointerEvent2d &e) override { note("exit", e); }
  void onPointerMove(const PhPointerEvent2d &e) override { note("move", e); }
};

// A camera seeing [-1, 1] both ways, square, and a half-unit button whose
// collider is at (0.5, 0.5): the picture's upper right quarter.
struct Board {
  std::shared_ptr<PhScene2d> scene = std::make_shared<PhScene2d>();
  PhCameraComponent2d *camera = nullptr;
  PhNode2d *button = nullptr;
  Heard *heard = nullptr;

  Board() {
    auto *eye = scene->createNode("Camera");
    auto c = std::make_shared<PhCameraComponent2d>();
    c->setSize(1.0f);
    c->setResolution({100, 100});
    camera = c.get();
    eye->addComponent(std::move(c));
    button = scene->createNode("Button");
    button->setPosition({0.5f, 0.5f});
    auto collider = std::make_shared<PhColliderComponent2d>();
    collider->setSize({0.5f, 0.5f});
    button->addComponent(std::move(collider));
    auto listener = std::make_shared<Heard>();
    heard = listener.get();
    button->addComponent(std::move(listener));
  }

  PhScenePointer at(PhScenePointer::Phase phase, float u, float v) const {
    PhScenePointer e;
    e.phase = phase;
    e.cameraId = camera->getId();
    e.uv = {u, v};
    e.aspect = 1.0f;
    return e;
  }
};

using Phase = PhScenePointer::Phase;

} // namespace

// Over, pressed, dragged off and released: the button is told each, the
// moves and the release after it left too -- it was pressed -- and where in
// the world is where the camera puts the picture's point.
TEST(PhPointerRouting, ANodeHearsThePointerItIsUnder) {
  Board board;
  board.scene->load();
  board.scene->start();
  auto &told = board.heard->told;

  board.scene->pointer(board.at(Phase::Move, 0.75f, 0.25f));
  EXPECT_NEAR(board.heard->last.x(), 0.5f, 1e-5f);
  EXPECT_NEAR(board.heard->last.y(), 0.5f, 1e-5f);
  board.scene->pointer(board.at(Phase::Press, 0.75f, 0.25f));
  board.scene->pointer(board.at(Phase::Move, 0.1f, 0.9f));
  board.scene->pointer(board.at(Phase::Release, 0.1f, 0.9f));
  EXPECT_NEAR(board.heard->last.x(), -0.8f, 1e-5f);
  EXPECT_NEAR(board.heard->last.y(), -0.8f, 1e-5f);
  EXPECT_EQ(told, (std::vector<std::string>{"enter", "move", "down", "exit",
                                            "move", "up"}));

  // Pressed elsewhere and released over it: not its press, not its release.
  told.clear();
  board.scene->pointer(board.at(Phase::Press, 0.1f, 0.9f));
  board.scene->pointer(board.at(Phase::Release, 0.75f, 0.25f));
  EXPECT_EQ(told, (std::vector<std::string>{"enter"}));
  // Gone off the picture: it left.
  board.scene->pointer(board.at(Phase::Cancel, 0, 0));
  EXPECT_EQ(told, (std::vector<std::string>{"enter", "exit"}));

  // Only while playing.
  board.scene->stop();
  told.clear();
  board.scene->pointer(board.at(Phase::Press, 0.75f, 0.25f));
  EXPECT_TRUE(told.empty());
}

// A picture cut to a wide layer's shape shows the middle of the camera's
// frame: the same point of the picture is nearer the middle of the world.
TEST(PhPointerRouting, APictureCutToItsLayerIsReadAsItWasCut) {
  Board board;
  board.scene->load();
  board.scene->start();
  auto e = board.at(Phase::Move, 0.75f, 0.125f);
  // Twice as wide as tall: the frame's full width, its middle half high.
  e.aspect = 2.0f;
  board.scene->pointer(e);
  EXPECT_NEAR(board.heard->last.x(), 0.5f, 1e-5f);
  EXPECT_NEAR(board.heard->last.y(), 0.375f, 1e-5f);
  EXPECT_EQ(board.heard->told, (std::vector<std::string>{"enter", "move"}));
}

namespace {

// A 200 x 100 canvas about the origin; layers in its pixels, y up.
struct Show {
  std::shared_ptr<PhSceneComposite> scene =
      std::make_shared<PhSceneComposite>();
  PhLayer *canvas = nullptr;

  Show() {
    canvas = scene->getRootLayer()->addChild(std::make_unique<PhLayer>("Main"));
    canvas->setSize({200.0f, 100.0f});
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  }

  PhLayer *cameraLayer(const char *name, PhVector2f at, PhVector2f size,
                       const std::string &cameraId) {
    auto *layer = canvas->addChild(std::make_unique<PhLayer>(name));
    layer->setPosition(at);
    layer->setSize(size);
    auto source = std::make_shared<PhCameraSourceLayerComponent>();
    source->setSourceCamera(cameraId);
    layer->addComponent(std::move(source));
    return layer;
  }
};

void offer(const std::string &sceneId, const std::string &cameraId,
           bool pointable) {
  PhCameraFeed::publishCameras(sceneId, {{cameraId, sceneId, "Board / Camera",
                                          "", 100, 100, pointable}});
}

} // namespace

// The canvas pixel a pointer is on, as a point of the camera's picture: through
// the canvas's frame and the layer's, the topmost layer first; a layer showing
// a camera nothing is taken to is passed through.
TEST(PhPointerRouting, ACanvasTakesItsPixelToTheTopmostCameraLayer) {
  offer("board", "eye", true);
  offer("studio", "lens", false);
  Show show;
  // x 0..100, y 0..50 of the canvas's frame: its pixels 100..200 across and
  // 0..50 down.
  show.cameraLayer("Board", {50.0f, 25.0f}, {100.0f, 50.0f}, "eye");
  show.scene->publishPointerRoutes();
  const std::string canvasId = show.canvas->getId();
  const std::string sceneId = show.scene->getId();

  auto route = PhPointerRoutes::resolve(sceneId, canvasId, 150.0f, 25.0f);
  ASSERT_TRUE(route);
  EXPECT_EQ(route->sceneId, "board");
  EXPECT_EQ(route->cameraId, "eye");
  const PhVector2f middle = route->pictureUv(150.0f, 25.0f);
  EXPECT_NEAR(middle.x(), 0.5f, 1e-5f);
  EXPECT_NEAR(middle.y(), 0.5f, 1e-5f);
  const PhVector2f corner = route->pictureUv(110.0f, 5.0f);
  EXPECT_NEAR(corner.x(), 0.1f, 1e-5f);
  EXPECT_NEAR(corner.y(), 0.1f, 1e-5f);
  EXPECT_FALSE(PhPointerRoutes::resolve(sceneId, canvasId, 50.0f, 25.0f));

  // A 3D camera's layer drawn over it does not take the pointer.
  show.cameraLayer("Studio", {50.0f, 25.0f}, {100.0f, 50.0f}, "lens");
  // Another board layer, above both, over the left half of the first.
  offer("board", "eye", true);
  auto *second =
      show.cameraLayer("Inset", {25.0f, 25.0f}, {50.0f, 50.0f}, "eye");
  show.scene->publishPointerRoutes();
  route = PhPointerRoutes::resolve(sceneId, canvasId, 110.0f, 25.0f);
  ASSERT_TRUE(route);
  EXPECT_NEAR(route->pictureUv(110.0f, 25.0f).x(), 0.2f, 1e-5f);
  route = PhPointerRoutes::resolve(sceneId, canvasId, 175.0f, 25.0f);
  ASSERT_TRUE(route);
  EXPECT_NEAR(route->pictureUv(175.0f, 25.0f).x(), 0.75f, 1e-5f);

  // Taken away, it takes its route.
  second->setActive(false);
  show.scene->publishPointerRoutes();
  EXPECT_NEAR(PhPointerRoutes::resolve(sceneId, canvasId, 110.0f, 25.0f)
                  ->pictureUv(110.0f, 25.0f)
                  .x(),
              0.1f, 1e-5f);
  PhPointerRoutes::forgetScene(sceneId);
  PhCameraFeed::forgetScene("board");
  PhCameraFeed::forgetScene("studio");
}

// The whole way: a press on an output window's canvas pixel, in the input
// server's records, reaches the button in the 2D scene the canvas shows.
TEST(PhPointerRouting, AnOutputWindowsPressReachesTheNodeUnderIt) {
  ASSERT_TRUE(PhEngine::getInstance().initialize());
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  auto *input = PhEngine::getInstance().getSubsystem<PhInputServer>();
  ASSERT_TRUE(scenes && input);

  Board board;
  ASSERT_TRUE(scenes->registerScene("scenes/board.scene", board.scene));
  ASSERT_TRUE(scenes->loadScene(board.scene->getId()));
  ASSERT_TRUE(scenes->startScene(board.scene->getId()));
  Show show;
  ASSERT_TRUE(scenes->registerScene("scenes/show.scene", show.scene));
  ASSERT_TRUE(scenes->loadScene(show.scene->getId()));
  auto boardRuntime = scenes->getRuntimeForSceneId(board.scene->getId());
  auto showRuntime = scenes->getRuntimeForSceneId(show.scene->getId());

  // The board publishes its camera; the show its route to it.
  boardRuntime->update();
  show.cameraLayer("Board", {50.0f, 25.0f}, {100.0f, 50.0f},
                   board.camera->getId());
  showRuntime->update();
  scenes->updateRuntimes(); // the router starts from here

  const std::string surface = show.scene->getId() + "/" + show.canvas->getId();
  PhPointerRecord press;
  press.kind = PhPointerRecord::Kind::Press;
  press.hasPosition = true;
  // The layer's upper right quarter: the button. The layer is 2:1, so the
  // camera's picture on it is the middle half of its frame.
  press.x = 175.0f;
  press.y = 5.0f;
  input->submitPointer(PhInputScope::View, press, surface);
  PhPointerRecord release = press;
  release.kind = PhPointerRecord::Kind::Release;
  input->submitPointer(PhInputScope::View, release, surface);
  scenes->updateRuntimes();
  boardRuntime->update();

  EXPECT_EQ(board.heard->told,
            (std::vector<std::string>{"enter", "down", "up"}));
  EXPECT_NEAR(board.heard->last.x(), 0.5f, 1e-4f);
  EXPECT_NEAR(board.heard->last.y(), 0.4f, 1e-4f);

  scenes->unregisterScene("scenes/show.scene");
  scenes->unregisterScene("scenes/board.scene");
  PhEngine::getInstance().finalize();
}
