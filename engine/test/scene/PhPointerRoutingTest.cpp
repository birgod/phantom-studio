#include <PhEngine.hpp>
#include <input/PhInputServer.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhCameraComponent2d.hpp>
#include <scene/2d/components/PhColliderComponent2d.hpp>
#include <scene/PhCameraFeed.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCameraSourceLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhCanvasSourceLayerComponent.hpp>

#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A pointer on a picture of a 2D scene, taken to what it hit: the 2D scene's
// hooks, the composite's routes from canvas pixels to the camera layers on
// them, and the whole way from the input server's records.
namespace {

// What a node was told, in order.
class Heard : public PhComponent2d {
public:
  std::vector<std::string> told;
  PhVector2f last{0.0f, 0.0f};
  PhVector2f scrolled{0.0f, 0.0f};
  void note(const char *what, const PhPointerEvent2d &e) {
    told.emplace_back(what);
    last = e.position;
  }
  void onPointerDown(const PhPointerEvent2d &e) override { note("down", e); }
  void onPointerUp(const PhPointerEvent2d &e) override { note("up", e); }
  void onPointerEnter(const PhPointerEvent2d &e) override { note("enter", e); }
  void onPointerExit(const PhPointerEvent2d &e) override { note("exit", e); }
  void onPointerMove(const PhPointerEvent2d &e) override { note("move", e); }
  void onPointerScroll(const PhPointerEvent2d &e) override {
    note("scroll", e);
    scrolled = e.scroll;
  }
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
    e.cameraId = camera->id();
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

  // Taken away while it holds the button, as a touch the system claims is: it
  // is let go, and what comes after is not its.
  told.clear();
  board.scene->pointer(board.at(Phase::Press, 0.75f, 0.25f));
  board.scene->pointer(board.at(Phase::Cancel, 0, 0));
  board.scene->pointer(board.at(Phase::Move, 0.1f, 0.9f));
  EXPECT_EQ(told, (std::vector<std::string>{"enter", "down", "exit", "up"}));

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

// A wheel turned over the button goes to it, with how far; off it, nowhere.
TEST(PhPointerRouting, AWheelTurnsOnWhatIsUnderIt) {
  Board board;
  board.scene->load();
  board.scene->start();
  auto e = board.at(Phase::Scroll, 0.75f, 0.25f);
  e.scroll = {0.0f, 2.0f};
  board.scene->pointer(e);
  EXPECT_EQ(board.heard->told, (std::vector<std::string>{"enter", "scroll"}));
  EXPECT_EQ(board.heard->scrolled, PhVector2f(0.0f, 2.0f));
  board.heard->told.clear();
  board.scene->pointer(board.at(Phase::Scroll, 0.1f, 0.9f));
  EXPECT_EQ(board.heard->told, (std::vector<std::string>{"exit"}));
}

// A picture laid on its layer as the renderer lays it: letterboxed into part
// of the layer, flipped, then cropped -- and only the letterbox shows it.
TEST(PhPointerRouting, APictureIsReadAsItIsDrawn) {
  PhPointerPicture picture;
  picture.content = {0.25f, 0.0f, 0.5f, 1.0f};
  picture.source = {0.5f, 0.0f, 0.5f, 1.0f};
  picture.flipHorizontal = true;
  const PhPointerAffine toTexture = picture.layerToTexture();
  EXPECT_NEAR(toTexture.apply(0.25f, 0.5f).x(), 1.0f, 1e-6f);
  EXPECT_NEAR(toTexture.apply(0.75f, 0.5f).x(), 0.5f, 1e-6f);
  EXPECT_NEAR(toTexture.apply(0.5f, 0.3f).x(), 0.75f, 1e-6f);
  EXPECT_NEAR(toTexture.apply(0.5f, 0.3f).y(), 0.3f, 1e-6f);
  EXPECT_TRUE(picture.shows({0.5f, 0.5f}));
  EXPECT_FALSE(picture.shows({0.1f, 0.5f}));

  // Composed: the second after the first.
  PhPointerAffine twice;
  twice.m[0] = 2.0f;
  twice.m[5] = 3.0f;
  const PhVector2f p = toTexture.after(twice).apply(0.25f, 0.1f);
  EXPECT_NEAR(p.x(), toTexture.apply(0.5f, 3.1f).x(), 1e-6f);
  EXPECT_NEAR(p.y(), toTexture.apply(0.5f, 3.1f).y(), 1e-6f);
}

namespace {

// A 200 x 100 canvas about the origin; layers in its pixels, y up.
struct Show {
  std::shared_ptr<PhSceneComposite> scene =
      std::make_shared<PhSceneComposite>();
  PhLayer *canvas = nullptr;

  Show() {
    canvas = scene->rootLayer()->addChild(std::make_unique<PhLayer>("Main"));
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
  const std::string canvasId = show.canvas->id();
  const std::string sceneId = show.scene->id();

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

  // The layer of a 3D camera set to let pointers through, drawn over it.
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

// A canvas shown on another through a Canvas Source layer passes the pointer
// on: the mapping canvas's pixel goes to the shown canvas's pixel, and from
// there to the camera layer on it. A loop between canvases adds nothing.
TEST(PhPointerRouting, ACanvasShownOnAnotherPassesThePointerOn) {
  offer("board", "eye", true);
  Show show;
  // 100 x 100, its upper right quarter a camera layer: its pixels 50..100
  // across, 0..50 down.
  auto *content =
      show.scene->rootLayer()->addChild(std::make_unique<PhLayer>("Content"));
  content->setPosition({1000.0f, 0.0f});
  content->setSize({100.0f, 100.0f});
  content->addComponent(std::make_shared<PhCanvasLayerComponent>());
  auto *eye = content->addChild(std::make_unique<PhLayer>("Board"));
  eye->setPosition({25.0f, 25.0f});
  eye->setSize({50.0f, 50.0f});
  auto camera = std::make_shared<PhCameraSourceLayerComponent>();
  camera->setSourceCamera("eye");
  eye->addComponent(std::move(camera));
  // On the main canvas squashed to half its height: its pixels 0..100 across,
  // 25..75 down. The content's pixel (x, y) is the main's (x, 25 + y / 2).
  auto *mapped = show.canvas->addChild(std::make_unique<PhLayer>("Mapped"));
  mapped->setPosition({-50.0f, 0.0f});
  mapped->setSize({100.0f, 50.0f});
  auto shown = std::make_shared<PhCanvasSourceLayerComponent>();
  shown->setSourceCanvas(content->id());
  mapped->addComponent(std::move(shown));
  // And back: the content shows the main canvas, which shows nothing.
  auto *loop = content->addChild(std::make_unique<PhLayer>("Loop"));
  loop->setSize({10.0f, 10.0f});
  loop->setPosition({-40.0f, -40.0f});
  auto back = std::make_shared<PhCanvasSourceLayerComponent>();
  back->setSourceCanvas(show.canvas->id());
  loop->addComponent(std::move(back));
  show.scene->publishPointerRoutes();
  const std::string sceneId = show.scene->id();
  const std::string mainId = show.canvas->id();

  auto route = PhPointerRoutes::resolve(sceneId, mainId, 75.0f, 37.5f);
  ASSERT_TRUE(route);
  EXPECT_EQ(route->cameraId, "eye");
  EXPECT_NEAR(route->pictureUv(75.0f, 37.5f).x(), 0.5f, 1e-5f);
  EXPECT_NEAR(route->pictureUv(75.0f, 37.5f).y(), 0.5f, 1e-5f);
  EXPECT_NEAR(route->pictureUv(60.0f, 30.0f).x(), 0.2f, 1e-5f);
  EXPECT_NEAR(route->pictureUv(60.0f, 30.0f).y(), 0.2f, 1e-5f);
  // On the content but not on its camera layer; off the content.
  EXPECT_FALSE(PhPointerRoutes::resolve(sceneId, mainId, 25.0f, 37.5f));
  EXPECT_FALSE(PhPointerRoutes::resolve(sceneId, mainId, 75.0f, 80.0f));
  // The content canvas is reached on its own too.
  route = PhPointerRoutes::resolve(sceneId, content->id(), 75.0f, 25.0f);
  ASSERT_TRUE(route);
  EXPECT_NEAR(route->pictureUv(75.0f, 25.0f).x(), 0.5f, 1e-5f);

  PhPointerRoutes::forgetScene(sceneId);
  PhCameraFeed::forgetScene("board");
}

// The whole way: a press on an output window's canvas pixel, in the input
// server's records, reaches the button in the 2D scene the canvas shows.
TEST(PhPointerRouting, AnOutputWindowsPressReachesTheNodeUnderIt) {
  ASSERT_TRUE(PhEngine::instance().initialize());
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  auto *input = PhEngine::instance().findSubsystem<PhInputServer>();
  ASSERT_TRUE(scenes && input);

  // Gone before the engine is: what they drew is of its device.
  {
    Board board;
    ASSERT_TRUE(scenes->registerScene("scenes/board.scene", board.scene));
    ASSERT_TRUE(scenes->loadScene(board.scene->id()));
    ASSERT_TRUE(scenes->startScene(board.scene->id()));
    Show show;
    ASSERT_TRUE(scenes->registerScene("scenes/show.scene", show.scene));
    ASSERT_TRUE(scenes->loadScene(show.scene->id()));
    auto boardRuntime = scenes->findRuntimeForSceneId(board.scene->id());
    auto showRuntime = scenes->findRuntimeForSceneId(show.scene->id());

    // The board publishes its camera; the show its route to it.
    boardRuntime->update();
    show.cameraLayer("Board", {50.0f, 25.0f}, {100.0f, 50.0f},
                     board.camera->id());
    showRuntime->update();
    scenes->updateRuntimes(); // the router starts from here

    const std::string surface = show.scene->id() + "/" + show.canvas->id();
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

    // A wheel that does not say where: where the pointer last was.
    PhPointerRecord wheel;
    wheel.kind = PhPointerRecord::Kind::Wheel;
    wheel.dy = 1.0f;
    input->submitPointer(PhInputScope::View, wheel, surface);
    scenes->updateRuntimes();
    boardRuntime->update();
    EXPECT_EQ(board.heard->told.back(), "scroll");
    EXPECT_EQ(board.heard->scrolled, PhVector2f(0.0f, 1.0f));

    scenes->unregisterScene("scenes/show.scene");
    scenes->unregisterScene("scenes/board.scene");
  }
  PhEngine::instance().finalize();
}
