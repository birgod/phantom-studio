#include <PhEngine.hpp>
#include <graph/PhGraphPort.hpp>
#include <math/PhCameraIntrinsics.hpp>
#include <resource/3d/PhPrimitiveMeshResources.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/components/PhCameraComponent2d.hpp>
#include <scene/2d/components/PhColliderComponent2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhPointerDragComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <scene/3d/components/PhVisibleRangeComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include <scene/PhCameraFeed.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/graph/nodes/scene/PhTouchNode.hpp>

#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A mouse or a finger on the picture of a 3D scene, taken to what it is over:
// the components there, what is dragged, and the graphs that watch it.
namespace {

using Phase = PhScenePointer::Phase;
using Told = std::vector<std::string>;

class Heard : public PhComponent3d {
public:
  Told told;
  PhPointerEvent3d last;
  std::function<void()> onDown;
  void note(const char *what, const PhPointerEvent3d &e) {
    told.emplace_back(what);
    last = e;
  }
  void onPointerDown(const PhPointerEvent3d &e) override {
    note("down", e);
    if (onDown)
      onDown();
  }
  void onPointerUp(const PhPointerEvent3d &e) override { note("up", e); }
  void onPointerEnter(const PhPointerEvent3d &e) override { note("enter", e); }
  void onPointerExit(const PhPointerEvent3d &e) override { note("exit", e); }
  void onPointerMove(const PhPointerEvent3d &e) override { note("move", e); }
  void onPointerScroll(const PhPointerEvent3d &e) override {
    note("scroll", e);
  }
};

std::shared_ptr<PhBoxMesh3dResource> boxOf(const PhVector3f &size) {
  auto box = std::make_shared<PhBoxMesh3dResource>();
  box->setSize(size);
  box->load();
  return box;
}

// A camera at z = -5 looking at the middle, twice as wide as high.
struct Stage {
  PhScene3d scene;
  PhCameraComponent3d *camera = nullptr;

  Stage() {
    auto *eye = scene.createNode("Camera");
    eye->transform().setPosition({0.0f, 0.0f, -5.0f});
    eye->transform().lookAt({0.0f, 0.0f, 0.0f});
    auto component = std::make_shared<PhCameraComponent3d>();
    component->setResolution({200, 100});
    component->setPerspective(60.0f, 0.1f, 100.0f);
    camera = component.get();
    eye->addComponent(std::move(component));
  }

  void play() {
    scene.load();
    scene.start();
  }

  PhNode3d *box(const char *name, const PhVector3f &at,
                const PhVector3f &size = {1.0f, 1.0f, 1.0f},
                PhNode3d *in = nullptr) {
    auto *node = (in ? in : scene.rootNode())
                     ->addChild(std::make_unique<PhNode3d>(name));
    node->transform().setPosition(at);
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(boxOf(size)));
    node->addComponent(std::move(mesh));
    return node;
  }

  static Heard *listen(PhNode3d *node) {
    auto heard = std::make_shared<Heard>();
    auto *raw = heard.get();
    node->addComponent(std::move(heard));
    return raw;
  }

  // Where in the camera's picture a point of the world is seen.
  PhVector2f seen(const PhVector3f &p, float aspect = 2.0f) const {
    const PhVector4f clip(camera->getViewProjectionMatrix(aspect) *
                          PhVector4f(p.x(), p.y(), p.z(), 1.0f));
    return {clip(0) / clip(3) * 0.5f + 0.5f, 0.5f - clip(1) / clip(3) * 0.5f};
  }

  void point(Phase phase, const PhVector3f &at, int pointer = 0,
             int button = 0) {
    PhScenePointer e;
    e.phase = phase;
    e.pointer = pointer;
    e.button = button;
    e.cameraId = camera->id();
    e.aspect = 2.0f;
    e.uv = seen(at);
    e.scroll = {0.0f, phase == Phase::Scroll ? 2.0f : 0.0f};
    scene.pointer(e);
  }
  void step(double seconds = 0.01) { scene.update(seconds); }
  void moveTo(const PhVector3f &at, int pointer = 0) {
    point(Phase::Move, at, pointer);
    step();
  }
};

void expectNear(const PhVector3f &a, const PhVector3f &b, float by = 2e-3f) {
  EXPECT_NEAR(a.x(), b.x(), by);
  EXPECT_NEAR(a.y(), b.y(), by);
  EXPECT_NEAR(a.z(), b.z(), by);
}

const PhVector3f kNowhere{3.0f, 1.5f, -0.5f};

} // namespace

// Over, pressed, dragged off and let go, and which way what it is on faces.
TEST(PhPointer3d, ANodeHearsThePointerItIsUnder) {
  Stage stage;
  auto *heard = Stage::listen(stage.box("Box", {0.0f, 0.0f, 0.0f}));
  stage.play();

  stage.moveTo({0.2f, 0.3f, -0.5f});
  EXPECT_EQ(heard->told, (Told{"enter", "move"}));
  expectNear(heard->last.position, {0.2f, 0.3f, -0.5f});
  expectNear(heard->last.normal, {0.0f, 0.0f, -1.0f});
  EXPECT_TRUE(heard->last.onSurface);
  EXPECT_EQ(heard->last.hitNode(), heard->node());

  stage.point(Phase::Press, {0.2f, 0.3f, -0.5f});
  stage.moveTo(kNowhere);
  EXPECT_FALSE(heard->last.onSurface);
  // Carried along as far away as it was pressed.
  expectNear(heard->last.position, kNowhere);
  expectNear(heard->last.pressedAt, {0.2f, 0.3f, -0.5f});
  stage.point(Phase::Release, kNowhere);
  EXPECT_EQ(heard->told, (Told{"enter", "move", "down", "exit", "move", "up"}));

  // Pressed elsewhere and let go over it: not its press.
  heard->told.clear();
  stage.point(Phase::Press, kNowhere);
  stage.point(Phase::Release, {0.0f, 0.0f, -0.5f});
  stage.point(Phase::Scroll, {0.0f, 0.0f, -0.5f});
  EXPECT_EQ(heard->last.scroll, PhVector2f(0.0f, 2.0f));
  stage.point(Phase::Cancel, {});
  EXPECT_EQ(heard->told, (Told{"enter", "scroll", "exit"}));

  // Only while it plays.
  stage.scene.stop();
  heard->told.clear();
  stage.point(Phase::Press, {0.0f, 0.0f, -0.5f});
  EXPECT_TRUE(heard->told.empty());
}

// Many moves between two steps are one, and one before a press comes before it.
TEST(PhPointer3d, AMoveIsLookedForOnceAStep) {
  Stage stage;
  auto *heard = Stage::listen(stage.box("Box", {0.0f, 0.0f, 0.0f}));
  stage.play();
  for (int i = 0; i < 20; ++i)
    stage.point(Phase::Move, {0.01f * static_cast<float>(i), 0.0f, -0.5f});
  EXPECT_TRUE(heard->told.empty());
  stage.step();
  EXPECT_EQ(heard->told, (Told{"enter", "move"}));
  EXPECT_NEAR(heard->last.position.x(), 0.19f, 2e-3f);
  stage.step();
  EXPECT_EQ(heard->told.size(), 2u);
  stage.point(Phase::Move, {0.3f, 0.0f, -0.5f});
  stage.point(Phase::Press, {0.3f, 0.0f, -0.5f});
  EXPECT_EQ(heard->told, (Told{"enter", "move", "move", "down"}));
}

// The nearest takes it, and those it is in hear of it too: a model of parts is
// not left on the way from one part to the next.
TEST(PhPointer3d, TheNearestTakesItAndWhatItIsInHears) {
  Stage stage;
  auto *model = stage.scene.createNode("Model");
  auto *left = stage.box("Left", {-0.5f, 0.0f, 0.0f}, {1, 1, 1}, model);
  auto *right = stage.box("Right", {0.5f, 0.0f, 0.0f}, {1, 1, 1}, model);
  auto *behind = Stage::listen(stage.box("Behind", {0.0f, 0.0f, 3.0f}));
  auto *whole = Stage::listen(model);
  auto *part = Stage::listen(left);
  stage.play();

  stage.moveTo({-0.3f, 0.0f, -0.5f});
  EXPECT_EQ(whole->last.hitNode(), left);
  stage.moveTo({0.3f, 0.0f, -0.5f});
  EXPECT_EQ(whole->last.hitNode(), right);
  EXPECT_EQ(part->told, (Told{"enter", "move", "exit"}));
  EXPECT_EQ(whole->told, (Told{"enter", "move", "move"}));
  EXPECT_TRUE(behind->told.empty());

  // What is not shown is not there.
  model->setActive(false);
  stage.moveTo({0.0f, 0.0f, 2.5f});
  EXPECT_EQ(behind->told, (Told{"enter", "move"}));
}

// What the camera does not show is not in the way of what it does.
TEST(PhPointer3d, ItGoesThroughWhatTheCameraDoesNotShow) {
  Stage stage;
  auto *front = stage.box("Front", {0.0f, 0.0f, 0.0f});
  front->setLayer(2);
  auto *hidden = Stage::listen(front);
  auto *behind = Stage::listen(stage.box("Behind", {0.0f, 0.0f, 3.0f}));
  stage.camera->setCullingMask(1);
  stage.play();
  stage.moveTo({0.0f, 0.0f, 2.5f});
  EXPECT_TRUE(hidden->told.empty());
  EXPECT_EQ(behind->told, (Told{"enter", "move"}));
  stage.camera->setCullingMask(3);
  stage.moveTo({0.0f, 0.0f, -0.5f});
  EXPECT_EQ(hidden->told, (Told{"enter", "move"}));
}

// Nor what shows from further off or nearer than the camera is.
TEST(PhPointer3d, ItGoesThroughWhatIsNotSeenFromThere) {
  Stage stage;
  auto *front = stage.box("Front", {0.0f, 0.0f, 0.0f});
  auto range = std::make_shared<PhVisibleRangeComponent3d>();
  range->setTo(4.0f);
  front->addComponent(range);
  auto *inFront = Stage::listen(front);
  auto *behind = Stage::listen(stage.box("Behind", {0.0f, 0.0f, 3.0f}));
  stage.play();
  stage.moveTo({0.0f, 0.0f, 2.5f});
  EXPECT_TRUE(inFront->told.empty());
  EXPECT_EQ(behind->told, (Told{"enter", "move"}));
  range->setTo(6.0f);
  stage.moveTo({0.1f, 0.0f, -0.5f});
  EXPECT_EQ(inFront->told, (Told{"enter", "move"}));
}

// Two fingers, each its own; one lifted lets go of its own.
TEST(PhPointer3d, EachFingerHasItsOwn) {
  Stage stage;
  auto *a = Stage::listen(stage.box("A", {-1.0f, 0.0f, 0.0f}));
  auto *b = Stage::listen(stage.box("B", {1.0f, 0.0f, 0.0f}));
  stage.play();
  stage.point(Phase::Press, {-1.0f, 0.0f, -0.5f}, 7);
  stage.point(Phase::Press, {1.0f, 0.0f, -0.5f}, 8);
  EXPECT_EQ(a->told, (Told{"enter", "down"}));
  EXPECT_EQ(b->told, (Told{"enter", "down"}));
  EXPECT_EQ(b->last.pointer, 8);
  // Taken away without a release: it is let go all the same.
  stage.point(Phase::Cancel, {}, 7);
  EXPECT_EQ(a->told, (Told{"enter", "down", "exit", "up"}));
  EXPECT_EQ(b->told.size(), 2u);
}

// A script may stop the scene or take the node away from inside a hook.
TEST(PhPointer3d, WhatIsToldMayEndIt) {
  Stage stage;
  auto *node = stage.box("Box", {0.0f, 0.0f, 0.0f});
  auto *heard = Stage::listen(node);
  stage.play();
  heard->onDown = [&] { stage.scene.stop(); };
  stage.point(Phase::Move, {0.0f, 0.0f, -0.5f}, 1);
  stage.point(Phase::Press, {0.0f, 0.0f, -0.5f});
  EXPECT_NE(stage.scene.sceneState(), PhScene::SceneState::Running);

  stage.scene.start();
  heard->onDown = [&] { stage.scene.rootNode()->takeChild(node); };
  stage.point(Phase::Press, {0.0f, 0.0f, -0.5f});
  stage.moveTo(kNowhere);
  stage.point(Phase::Release, kNowhere);
}

// The picture cut to another shape, and bent as a lens bends it.
TEST(PhPointer3d, APictureIsReadAsItWasDrawn) {
  Stage stage;
  const auto passes = [&](const PhPictureRay3d &ray, const PhVector3f &p) {
    const PhVector3f to = p - ray.origin;
    return (to - ray.direction * to.dot(ray.direction)).norm();
  };
  const PhVector3f at{1.8f, 1.6f, -0.5f};
  for (const float aspect : {2.0f, 1.0f, 3.0f}) {
    const auto ray = stage.camera->pictureToRay(stage.seen(at, aspect), aspect);
    ASSERT_TRUE(ray);
    EXPECT_LT(passes(*ray, at), 1e-3f) << aspect;
    EXPECT_NEAR(ray->direction.norm(), 1.0f, 1e-4f);
    expectNear(ray->forward, {0.0f, 0.0f, 1.0f});
  }

  // Where the lens puts a point is where a pointer finds it.
  stage.camera->setDistortion(PhLensDistortion::BrownConrady);
  stage.camera->setDistortionCoefficients({-0.3f, 0.05f});
  stage.camera->setDrawDistortion(true);
  const PhCameraIntrinsics lens = stage.camera->intrinsics();
  const PhVector2f straight = stage.seen(at);
  const PhIdealFrame frame = lens.straightFrame();
  const PhVector2f bent =
      lens.distort({frame.left + straight.x() * frame.width(),
                    frame.top + straight.y() * frame.height()});
  const PhVector2f uv{(bent.x() * lens.fx + lens.cx + 0.5f) / 200.0f,
                      (bent.y() * lens.fy + lens.cy + 0.5f) / 100.0f};
  EXPECT_GT((uv - straight).norm(), 5e-3f);
  const auto ray = stage.camera->pictureToRay(uv, 2.0f);
  ASSERT_TRUE(ray);
  EXPECT_LT(passes(*ray, at), 5e-3f);
}

// A camera's picture takes pointers unless it is told to let them through, and
// so does a projector's.
TEST(PhPointer3d, ACameraSaysWhetherItsPictureIsTouched) {
  Stage stage;
  auto *rig = stage.scene.createNode("Projector");
  auto throws = std::make_shared<PhProjectorComponent3d>();
  auto *projector = throws.get();
  rig->transform().setPosition({0.0f, 0.0f, -5.0f});
  rig->transform().lookAt({0.0f, 0.0f, 0.0f});
  rig->addComponent(std::move(throws));
  const auto pointable = [&](const std::string &id) {
    for (const auto &each :
         stage.scene.feedCameras(buildSceneObjectDirectory(stage.scene)))
      if (each.cameraId == id)
        return each.pointable;
    ADD_FAILURE();
    return false;
  };
  EXPECT_TRUE(pointable(stage.camera->id()));
  EXPECT_TRUE(pointable(projector->id()));
  stage.camera->setTakesPointer(false);
  EXPECT_FALSE(pointable(stage.camera->id()));

  auto *heard = Stage::listen(stage.box("Box", {0.0f, 0.0f, 0.0f}));
  stage.play();
  PhScenePointer e;
  e.phase = Phase::Press;
  e.cameraId = projector->id();
  e.uv = {0.5f, 0.5f};
  e.aspect = 16.0f / 9.0f;
  stage.scene.pointer(e);
  EXPECT_EQ(heard->told, (Told{"enter", "down"}));
}

// In the editor's own view, in its pixels.
TEST(PhPointer3d, TheEditorsViewGivesItItsPointer) {
  Stage stage;
  auto *heard = Stage::listen(stage.box("Box", {0.0f, 0.0f, 0.0f}));
  stage.play();
  PhScenePointer e;
  e.phase = Phase::Press;
  e.viewPixel = true;
  e.pixel = {200.0f, 100.0f};
  stage.scene.pointer(e);
  EXPECT_TRUE(heard->told.empty());
  stage.point(Phase::Cancel, {});
  stage.scene.setPointerView(stage.camera, 400.0f, 200.0f);
  stage.scene.pointer(e);
  EXPECT_EQ(heard->told, (Told{"enter", "down"}));
  expectNear(heard->last.position, {0.0f, 0.0f, -0.5f});
}

// A mesh nothing draws is a place to touch all the same, unless it is there to
// be copied: then the copies are what there is.
TEST(PhPointer3d, AMeshThatIsOnlyCopiedIsNotThere) {
  Stage stage;
  auto *node = stage.box("Box", {0.0f, 0.0f, 0.0f});
  auto *heard = Stage::listen(node);
  stage.play();
  stage.moveTo({0.0f, 0.0f, -0.5f});
  EXPECT_EQ(heard->told, (Told{"enter", "move"}));
  node->addComponent(std::make_shared<PhMeshCopiesComponent3d>());
  stage.moveTo({0.1f, 0.0f, -0.5f});
  EXPECT_EQ(heard->told, (Told{"enter", "move", "exit"}));
}

// A scan's triangles are far smaller than a millimetre.
TEST(PhPointer3d, ASmallThingIsTouchedAsALargeOneIs) {
  Stage stage;
  auto *heard = Stage::listen(
      stage.box("Grain", {0.0f, 0.0f, 0.0f}, {2e-4f, 2e-4f, 2e-4f}));
  stage.play();
  stage.moveTo({0.0f, 0.0f, 0.0f});
  EXPECT_EQ(heard->told, (Told{"enter", "move"}));
}

namespace {

PhPointerDragComponent3d *draggable(PhNode3d *node, PhPointerDragMode mode,
                                    const PhVector3f &axis = {0, 1, 0}) {
  auto drag = std::make_shared<PhPointerDragComponent3d>();
  drag->setMode(mode);
  drag->setAxis(axis);
  auto *raw = drag.get();
  node->addComponent(std::move(drag));
  return raw;
}

PhVector3f placeOf(const PhNode3d *node) {
  return PhTransformf(node->worldMatrix()).position();
}
PhVector3f turned(const PhNode3d *node, const PhVector3f &way) {
  return PhVector3f(Eigen::Vector3f(
      node->worldMatrix().toEigen().topLeftCorner<3, 3>() * way.toEigen()));
}

} // namespace

// The point that was taken hold of stays under the pointer.
TEST(PhPointer3d, ANodeIsDraggedAlong) {
  Stage stage;
  // Under a turned and scaled one: it goes where the pointer does all the same.
  auto *above = stage.scene.createNode("Above");
  above->transform().setScale(PhVector3f(2.0f, 2.0f, 2.0f));
  above->transform().setRotation(PhQuaternionf(PhVector3f::UnitZ(), 0.7f));
  auto *box = stage.box("Box", {0.0f, 0.0f, 0.0f}, {0.5f, 0.5f, 0.5f}, above);
  auto *drag = draggable(box, PhPointerDragMode::Free);
  stage.play();
  const float face =
      -0.5f; // twice a quarter, towards the camera: the front of the box
  stage.point(Phase::Press, {0.1f, 0.1f, face});
  EXPECT_TRUE(drag->isHeld());
  stage.moveTo({0.9f, -0.4f, face});
  expectNear(placeOf(box), {0.8f, -0.5f, 0.0f});
  // Another finger on it does not take it over.
  stage.point(Phase::Press, {0.9f, -0.4f, face}, 5);
  stage.moveTo({0.0f, 0.0f, face}, 5);
  expectNear(placeOf(box), {0.8f, -0.5f, 0.0f});
  stage.point(Phase::Release, {0.6f, 0.1f, face});
  stage.step();
  EXPECT_FALSE(drag->isHeld());
  expectNear(placeOf(box), {0.5f, 0.0f, 0.0f});
  stage.step();
  expectNear(placeOf(box), {0.5f, 0.0f, 0.0f});
}

TEST(PhPointer3d, ANodeIsDraggedAcrossAPlaneOrAlongALine) {
  Stage stage;
  stage.camera->node()->transform().setPosition({0.0f, 3.0f, -5.0f});
  stage.camera->node()->transform().lookAt({0.0f, 0.0f, 0.0f});
  auto *box = stage.box("Box", {0.0f, 0.0f, 0.0f});
  auto *drag = draggable(box, PhPointerDragMode::Plane);
  stage.play();
  // Its top, over the floor.
  stage.point(Phase::Press, {0.0f, 0.5f, 0.0f});
  stage.moveTo({1.0f, 0.5f, 2.0f});
  expectNear(placeOf(box), {1.0f, 0.0f, 2.0f}, 5e-3f);
  // Above the horizon there is no floor: it stays.
  stage.moveTo({0.0f, 9.0f, 5.0f});
  expectNear(placeOf(box), {1.0f, 0.0f, 2.0f}, 5e-3f);
  stage.point(Phase::Cancel, {});
  stage.step();
  EXPECT_FALSE(drag->isHeld());

  box->transform().setPosition({0.0f, 0.0f, 0.0f});
  drag->setMode(PhPointerDragMode::Line);
  drag->setAxis({1.0f, 0.0f, 0.0f});
  stage.point(Phase::Press, {0.0f, 0.5f, 0.0f});
  stage.moveTo({1.5f, 0.5f, 0.0f});
  expectNear(placeOf(box), {1.5f, 0.0f, 0.0f}, 5e-3f);
}

TEST(PhPointer3d, ANodeIsTurned) {
  Stage stage;
  auto *box = stage.box("Box", {0.0f, 0.0f, 0.0f});
  auto *drag = draggable(box, PhPointerDragMode::Turn);
  stage.play();
  // Half as far away as its middle is deep: that far round, as its front goes
  // to where the pointer does.
  stage.point(Phase::Press, {0.0f, 0.0f, -0.5f});
  for (int i = 1; i <= 10; ++i)
    stage.moveTo({0.025f * static_cast<float>(i), 0.0f, -0.5f});
  expectNear(turned(box, {0.0f, 0.0f, -1.0f}),
             {std::sin(0.5f), 0.0f, -std::cos(0.5f)}, 5e-3f);
  expectNear(placeOf(box), {0.0f, 0.0f, 0.0f});
  stage.point(Phase::Cancel, {});
  stage.step();

  // A dial seen from the front goes round with the pointer.
  box->transform().setRotation(PhQuaternionf::Identity());
  drag->setMode(PhPointerDragMode::Spin);
  drag->setAxis({0.0f, 0.0f, 1.0f});
  stage.point(Phase::Press, {0.4f, 0.0f, -0.5f});
  for (int i = 1; i <= 9; ++i) {
    const float angle = 0.1f * static_cast<float>(i);
    stage.moveTo({0.4f * std::cos(angle), 0.4f * std::sin(angle), -0.5f});
  }
  expectNear(turned(box, {1.0f, 0.0f, 0.0f}),
             {std::cos(0.9f), std::sin(0.9f), 0.0f}, 5e-3f);
  stage.point(Phase::Cancel, {});
  stage.step();

  // A turntable from its side: its front goes the way the pointer does.
  box->transform().setRotation(PhQuaternionf::Identity());
  drag->setAxis({0.0f, 1.0f, 0.0f});
  stage.point(Phase::Press, {0.0f, 0.0f, -0.5f});
  stage.moveTo({0.1f, 0.3f, -0.5f});
  expectNear(turned(box, {0.0f, 0.0f, -1.0f}),
             {std::sin(0.2f), 0.0f, -std::cos(0.2f)}, 5e-3f);
}

// Let go on the move it goes on and comes to rest; let go at rest it stays.
TEST(PhPointer3d, WhatIsLetGoGlidesToAStop) {
  Stage stage;
  auto *box = stage.box("Box", {0.0f, 0.0f, 0.0f});
  auto *drag = draggable(box, PhPointerDragMode::Free);
  drag->setGlide(0.5f);
  stage.play();
  // A metre a second.
  stage.point(Phase::Press, {0.0f, 0.0f, -0.5f});
  for (int i = 1; i <= 40; ++i)
    stage.moveTo({0.01f * static_cast<float>(i), 0.0f, -0.5f});
  stage.point(Phase::Release, {0.4f, 0.0f, -0.5f});
  stage.step();
  const float from = placeOf(box).x();
  for (int i = 0; i < 100; ++i)
    stage.step();
  const float gone = placeOf(box).x() - from;
  // Its speed times half a second over 4.6, as the slowing adds up to.
  EXPECT_NEAR(gone, 0.5f / 4.6f, 0.02f);
  stage.step();
  EXPECT_NEAR(placeOf(box).x() - from, gone, 1e-4f);

  const float x = placeOf(box).x();
  stage.point(Phase::Press, {x, 0.0f, -0.5f});
  stage.moveTo({x + 0.2f, 0.0f, -0.5f});
  for (int i = 0; i < 60; ++i)
    stage.step();
  stage.point(Phase::Release, {x + 0.2f, 0.0f, -0.5f});
  for (int i = 0; i < 20; ++i)
    stage.step();
  EXPECT_NEAR(placeOf(box).x(), x + 0.2f, 3e-3f);
}

// A body is the hand's while it is held, and thrown when it is let go.
TEST(PhPointer3d, ABodyIsTakenFromThePhysicsAndThrown) {
  Stage stage;
  auto *box = stage.box("Box", {0.0f, 0.0f, 0.0f});
  auto rigid = std::make_shared<PhRigidBodyComponent3d>();
  rigid->setMotionType(PhPhysicsBodyMotion::Dynamic);
  box->addComponent(rigid);
  auto *drag = draggable(box, PhPointerDragMode::Free);
  stage.play();
  stage.point(Phase::Press, {0.0f, 0.0f, -0.5f});
  EXPECT_EQ(rigid->effectiveMotionType(), PhPhysicsBodyMotion::Kinematic);
  EXPECT_EQ(rigid->motionType(), PhPhysicsBodyMotion::Dynamic);
  for (int i = 1; i <= 40; ++i)
    stage.moveTo({0.0f, 0.02f * static_cast<float>(i), -0.5f});
  stage.point(Phase::Release, {0.0f, 0.8f, -0.5f});
  // Not before the step.
  EXPECT_EQ(rigid->effectiveMotionType(), PhPhysicsBodyMotion::Kinematic);
  stage.point(Phase::Move, {0.0f, 0.8f, -0.5f});
  stage.step();
  EXPECT_EQ(rigid->effectiveMotionType(), PhPhysicsBodyMotion::Dynamic);
  EXPECT_NEAR(rigid->linearVelocity().y(), 2.0f, 0.05f);
  EXPECT_NEAR(rigid->linearVelocity().x(), 0.0f, 1e-2f);

  // Switched off, or stopped, while it is held: given back.
  const PhVector3f at = placeOf(box) + PhVector3f(0.0f, 0.0f, -0.5f);
  stage.point(Phase::Press, at);
  EXPECT_EQ(rigid->effectiveMotionType(), PhPhysicsBodyMotion::Kinematic);
  drag->setEnabled(false);
  EXPECT_EQ(rigid->effectiveMotionType(), PhPhysicsBodyMotion::Dynamic);
  stage.point(Phase::Cancel, {});
  drag->setEnabled(true);
  stage.point(Phase::Press, at);
  EXPECT_EQ(rigid->effectiveMotionType(), PhPhysicsBodyMotion::Kinematic);
  stage.scene.stop();
  EXPECT_EQ(rigid->effectiveMotionType(), PhPhysicsBodyMotion::Dynamic);
}

namespace {

// A Touch node run by hand, and which of its pulses fired.
struct Watcher {
  PhTouchNode node;
  std::map<std::string, uint64_t> pulses;

  explicit Watcher(const std::string &target) {
    node.setTargetId(target);
    look();
  }
  Told look() {
    node.process();
    Told fired;
    for (const char *name : {"entered", "pressed", "released", "left"}) {
      const uint64_t now = node.findOutput(name)->revision();
      if (pulses.contains(name) && pulses[name] != now)
        fired.emplace_back(name);
      pulses[name] = now;
    }
    return fired;
  }
  const PhVariant &value(const char *name) {
    return node.findOutput(name)->value();
  }
  PhVector3f vec(const char *name) { return *value(name).getAs<PhVector3f>(); }
};

} // namespace

// A graph hears of a tap between two looks, on a node or on a part of it.
TEST(PhPointer3d, AGraphWatchesANode) {
  Stage stage;
  auto *model = stage.scene.createNode("Model");
  auto *box = stage.box("Box", {0.0f, 0.0f, 0.0f}, {1, 1, 1}, model);
  stage.play();
  Watcher watcher(model->id());
  EXPECT_TRUE(watcher.look().empty());

  stage.point(Phase::Press, {0.1f, 0.0f, -0.5f}, 3);
  stage.point(Phase::Release, {0.1f, 0.0f, -0.5f}, 3);
  stage.point(Phase::Cancel, {}, 3);
  EXPECT_EQ(watcher.look(), (Told{"entered", "pressed", "released", "left"}));
  EXPECT_FALSE(watcher.value("over").toBool());
  EXPECT_FALSE(watcher.value("held").toBool());
  EXPECT_EQ(watcher.value("part").toString(), box->id());
  expectNear(watcher.vec("position"), {0.1f, 0.0f, -0.5f});

  stage.point(Phase::Press, {0.1f, 0.0f, -0.5f});
  stage.point(Phase::Scroll, {0.1f, 0.0f, -0.5f});
  stage.moveTo({0.4f, 0.2f, -0.5f});
  EXPECT_EQ(watcher.look(), (Told{"entered", "pressed"}));
  EXPECT_TRUE(watcher.value("held").toBool());
  expectNear(watcher.vec("drag"), {0.3f, 0.2f, 0.0f});
  EXPECT_NEAR(watcher.value("scroll").toDouble(), 2.0, 1e-6);
  EXPECT_TRUE(watcher.look().empty());
  EXPECT_NEAR(watcher.value("scroll").toDouble(), 0.0, 1e-6);
  // The scene stopped: nobody holds it any more.
  stage.scene.stop();
  EXPECT_EQ(watcher.look(), (Told{"released", "left"}));
}

TEST(PhPointer3d, AGraphWatchesANodeOfA2dScene) {
  PhScene2d scene;
  auto *eye = scene.createNode("Camera");
  auto camera = std::make_shared<PhCameraComponent2d>();
  camera->setSize(1.0f);
  camera->setResolution({100, 100});
  const std::string cameraId = camera->id();
  eye->addComponent(std::move(camera));
  auto *button = scene.createNode("Button");
  auto collider = std::make_shared<PhColliderComponent2d>();
  collider->setSize({0.5f, 0.5f});
  button->addComponent(std::move(collider));
  scene.load();
  scene.start();
  Watcher watcher(button->id());
  const auto point = [&](Phase phase, float u, float v) {
    PhScenePointer e;
    e.phase = phase;
    e.cameraId = cameraId;
    e.uv = {u, v};
    scene.pointer(e);
  };
  point(Phase::Press, 0.5f, 0.5f);
  point(Phase::Move, 0.75f, 0.5f);
  EXPECT_EQ(watcher.look(), (Told{"entered", "pressed", "left"}));
  EXPECT_TRUE(watcher.value("held").toBool());
  expectNear(watcher.vec("drag"), {0.5f, 0.0f, 0.0f});
  scene.stop();
  EXPECT_EQ(watcher.look(), (Told{"released"}));
}
