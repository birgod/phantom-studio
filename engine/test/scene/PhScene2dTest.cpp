#include <command/node/PhCreateNodeCommand.hpp>
#include <command/node/PhDeleteNodeCommand.hpp>
#include <command/node/PhMoveNodeCommand.hpp>
#include <math/PhMath.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <scene/2d/PhComponent2d.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/PhScene2dArchive.hpp>
#include <scene/2d/components/PhCameraComponent2d.hpp>
#include <scene/2d/components/PhColliderComponent2d.hpp>
#include <scene/2d/components/PhJointComponent2d.hpp>
#include <scene/2d/components/PhRigidBodyComponent2d.hpp>
#include <scene/2d/components/PhSpriteComponent2d.hpp>
#include <scene/2d/components/PhTransformGizmoComponent2d.hpp>
#include <scene/2d/components/PhViewControllerComponent2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerComponent.hpp>

#include <algorithm>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// The free 2D scene: nodes in world units (y up), cameras that see a part of
// it, and play sessions that put back what they changed.
namespace {

PhVector2f transformPoint(const PhMatrix4f &m, float x, float y) {
  return {m(0, 0) * x + m(0, 1) * y + m(0, 3),
          m(1, 0) * x + m(1, 1) * y + m(1, 3)};
}

class CountedTexture : public PhTextureResource {
public:
  int updates = 0;
  bool live = false;
  void update() override { ++updates; }
  bool isLive() const override { return live; }
  void prepareGpuResources() override {}
};

// As one a plugin makes from the engine's.
class BusySprite : public PhSpriteComponent2d {
public:
  int steps = 0;
  void onUpdate(double deltaTime) override {
    PhSpriteComponent2d::onUpdate(deltaTime);
    ++steps;
  }
};

} // namespace

TEST(PhScene2dTest, ANodesFrameIsItsParentsTimesItsOwn) {
  PhScene2d scene;
  PhNode2d *parent = scene.createNode("Parent");
  parent->setPosition({10.0f, 0.0f});
  parent->setRotation(90.0f);
  PhNode2d *child = parent->createChild("Child");
  child->setPosition({2.0f, 0.0f});
  child->setScale({3.0f, 3.0f});

  // Turned a quarter, the parent's x is the world's y.
  const PhVector2f origin = child->worldPosition();
  EXPECT_NEAR(origin.x(), 10.0f, 1e-4f);
  EXPECT_NEAR(origin.y(), 2.0f, 1e-4f);
  const PhVector2f corner = transformPoint(child->worldMatrix(), 1.0f, 0.0f);
  EXPECT_NEAR(corner.x(), 10.0f, 1e-4f);
  EXPECT_NEAR(corner.y(), 5.0f, 1e-4f) << "the child's own scale";

  const PhVector2f back = child->worldToLocal(corner);
  EXPECT_NEAR(back.x(), 1.0f, 1e-4f);
  EXPECT_NEAR(back.y(), 0.0f, 1e-4f);
}

// Pixels are the picture's (top-left origin, y down), which is what a
// detector given the picture answers in.
TEST(PhScene2dTest, ACameraMapsTheWorldOntoItsPicture) {
  PhScene2d scene;
  PhNode2d *node = scene.createNode("Camera");
  node->setPosition({3.0f, 1.0f});
  auto camera = std::make_shared<PhCameraComponent2d>();
  camera->setSize(2.0f);
  camera->setResolution({400, 200});
  node->addComponent(camera);

  EXPECT_FLOAT_EQ(camera->aspect(), 2.0f);
  EXPECT_NEAR(camera->halfExtents().x(), 4.0f, 1e-5f);

  const PhVector2f center = camera->worldToPixel({3.0f, 1.0f});
  EXPECT_NEAR(center.x(), 200.0f, 1e-3f);
  EXPECT_NEAR(center.y(), 100.0f, 1e-3f);
  const PhVector2f topLeft = camera->worldToPixel({-1.0f, 3.0f});
  EXPECT_NEAR(topLeft.x(), 0.0f, 1e-3f);
  EXPECT_NEAR(topLeft.y(), 0.0f, 1e-3f);

  // A turn of the node turns what the camera sees; its scale does not.
  node->setRotation(90.0f);
  node->setScale({5.0f, 5.0f});
  const PhVector2f right = camera->worldToPixel({3.0f, 2.0f});
  EXPECT_NEAR(right.x(), 250.0f, 1e-3f)
      << "one unit up the world is one unit right in a turned camera";
  EXPECT_NEAR(right.y(), 100.0f, 1e-3f);
  const PhVector2f world = camera->pixelToWorld({250.0f, 100.0f});
  EXPECT_NEAR(world.x(), 3.0f, 1e-4f);
  EXPECT_NEAR(world.y(), 2.0f, 1e-4f);
}

// A node takes only its own kind's components and children.
TEST(PhScene2dTest, KindsDoNotMix) {
  PhNode2d node("Node");
  node.addComponent(std::make_shared<PhSpriteComponent2d>());
  EXPECT_EQ(node.componentCount(), 1u);
  node.insertNodeComponent(std::make_shared<PhLayerComponent>(), SIZE_MAX);
  EXPECT_EQ(node.componentCount(), 1u) << "a layer's component stays off";
  EXPECT_EQ(node.createComponent("LayerComponent"), nullptr);
  EXPECT_NE(node.createComponent("CameraComponent2d"), nullptr);

  EXPECT_EQ(node.insertChildNode(std::make_unique<PhNode3d>("3D")), nullptr);
  EXPECT_EQ(node.insertChildNode(std::make_unique<PhLayer>("Layer")), nullptr);
  EXPECT_EQ(node.childCount(), 0u);
  EXPECT_NE(node.insertChildNode(std::make_unique<PhNode2d>("2D")), nullptr);
}

TEST(PhScene2dTest, ASceneComesBackFromItsArchive) {
  PhScene2d scene;
  PhNode2d *node = scene.createNode("Player");
  node->setPosition({1.5f, -2.0f});
  node->setRotation(30.0f);
  node->setTag("hero");
  auto sprite = std::make_shared<PhSpriteComponent2d>();
  sprite->setSortingOrder(4);
  sprite->setPixelsPerUnit(32.0f);
  sprite->setFlipX(true);
  sprite->setColor(PhColor(1.0f, 0.5f, 0.25f, 1.0f));
  node->addComponent(sprite);
  node->createChild("Hand")->setPosition({0.5f, 0.0f});

  const PhArchive archive = PhScene2dArchive::saveScene(scene);
  PhScene2d copy;
  ASSERT_TRUE(PhScene2dArchive::loadScene(copy, archive));

  ASSERT_EQ(copy.rootNode()->childCount(), 1u);
  PhNode2d *loaded = copy.rootNode()->getChild(0);
  EXPECT_EQ(loaded->id(), node->id());
  EXPECT_EQ(loaded->name(), "Player");
  EXPECT_NEAR(loaded->position().x(), 1.5f, 1e-6f);
  EXPECT_NEAR(loaded->rotation(), 30.0f, 1e-6f);
  EXPECT_EQ(loaded->tag(), "hero");
  auto *loadedSprite = loaded->getComponent<PhSpriteComponent2d>();
  ASSERT_NE(loadedSprite, nullptr);
  EXPECT_EQ(loadedSprite->sortingOrder(), 4);
  EXPECT_FLOAT_EQ(loadedSprite->pixelsPerUnit(), 32.0f);
  EXPECT_TRUE(loadedSprite->flipX());
  EXPECT_FLOAT_EQ(loadedSprite->color().g, 0.5f);
  ASSERT_EQ(loaded->childCount(), 1u);
  EXPECT_EQ(loaded->getChild(0)->name(), "Hand");
}

// A sheet of pictures plays with the scene, and what is saved of it is how, and
// not where it had come to.
TEST(PhScene2dTest, ASpritesSheetPlaysWhileTheSceneDoes) {
  PhScene2d scene;
  PhNode2d *node = scene.createNode("Player");
  auto sprite = std::make_shared<PhSpriteComponent2d>();
  sprite->setColumns(4);
  sprite->setRows(2);
  sprite->setFrame(4);
  sprite->setFrameRate(10.0f);
  sprite->setPlayMode(PhSpritePlayMode::BackAndForth);
  sprite->setMargin(2);
  sprite->setSpacing(1);
  sprite->setAnimation("walk");
  node->addComponent(sprite);
  EXPECT_EQ(sprite->currentFrame(), 4);

  scene.start();
  EXPECT_TRUE(sprite->playing());
  scene.update(0.25);
  EXPECT_EQ(sprite->currentFrame(), 6);
  EXPECT_EQ(sprite->frame(), 4) << "it is not written to";
  const PhArchive archive = PhScene2dArchive::saveScene(scene);
  scene.stop();
  EXPECT_FALSE(sprite->playing());
  EXPECT_EQ(sprite->currentFrame(), 4);

  // Told to wait, it plays when it is asked to.
  sprite->setAutoPlay(false);
  scene.start();
  scene.update(0.25);
  EXPECT_EQ(sprite->currentFrame(), 4);
  sprite->play();
  scene.update(0.15);
  EXPECT_EQ(sprite->currentFrame(), 5);
  scene.stop();

  PhScene2d copy;
  ASSERT_TRUE(PhScene2dArchive::loadScene(copy, archive));
  auto *loaded =
      copy.rootNode()->getChild(0)->getComponent<PhSpriteComponent2d>();
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->columns(), 4);
  EXPECT_EQ(loaded->rows(), 2);
  EXPECT_EQ(loaded->frame(), 4);
  EXPECT_FLOAT_EQ(loaded->frameRate(), 10.0f);
  EXPECT_EQ(loaded->margin(), 2);
  EXPECT_EQ(loaded->spacing(), 1);
  EXPECT_EQ(loaded->animation(), "walk");
  EXPECT_EQ(loaded->playMode(), PhSpritePlayMode::BackAndForth);
  EXPECT_EQ(loaded->currentFrame(), 4);
}

// What a play session changes is put back when it stops -- in place, so the
// objects the editor holds are the same ones afterwards.
// One that plays nothing is not stepped, until it does.
TEST(PhScene2dTest, ASpriteBeginsToPlayWhenItIsGivenWhat) {
  PhScene2d scene;
  auto sprite = std::make_shared<PhSpriteComponent2d>();
  auto busy = std::make_shared<BusySprite>();
  sprite->setColumns(4);
  scene.createNode("Sprite")->addComponent(sprite);
  scene.createNode("Busy")->addComponent(busy);
  scene.load();
  scene.start();
  for (int i = 0; i < 3; ++i)
    scene.update(0.1);
  EXPECT_EQ(sprite->currentFrame(), 0);
  EXPECT_EQ(busy->steps, 3);
  sprite->setFrameRate(10.0f);
  scene.update(0.1);
  scene.update(0.1);
  EXPECT_EQ(sprite->currentFrame(), 2);
  sprite->setFrameRate(0.0f);
  scene.update(0.1);
  EXPECT_EQ(sprite->currentFrame(), 2);
  sprite->setFrameRate(10.0f);
  scene.update(0.1);
  EXPECT_EQ(sprite->currentFrame(), 3);
  scene.stop();
}

// However many show it, and none that is hidden.
TEST(PhScene2dTest, EachPictureIsKeptCurrentOnce) {
  PhScene2d scene;
  const auto one = std::make_shared<CountedTexture>();
  const auto other = std::make_shared<CountedTexture>();
  std::vector<std::shared_ptr<PhSpriteComponent2d>> sprites;
  for (int i = 0; i < 4; ++i) {
    sprites.push_back(std::make_shared<PhSpriteComponent2d>());
    sprites.back()->setTexture(PhRef<PhTextureResource>(i < 3 ? one : other));
    scene.createNode("Sprite")->addComponent(sprites.back());
  }
  scene.load();
  const auto updates = [&] {
    one->updates = other->updates = 0;
    scene.updateContent();
    return std::pair(one->updates, other->updates);
  };
  EXPECT_EQ(updates(), std::pair(1, 1));
  sprites[0]->setEnabled(false);
  EXPECT_EQ(updates(), std::pair(1, 1)) << "two show it still";
  sprites[1]->node()->setActive(false);
  sprites[2]->setTexture(PhRef<PhTextureResource>(other));
  EXPECT_EQ(updates(), std::pair(0, 1));
  EXPECT_FALSE(scene.hasLiveContent());
  one->live = true;
  EXPECT_FALSE(scene.hasLiveContent()) << "nobody shows it";
  sprites[0]->setEnabled(true);
  EXPECT_EQ(updates(), std::pair(1, 1));
  EXPECT_TRUE(scene.hasLiveContent());
}

TEST(PhScene2dTest, StoppingPutsBackWhatPlayChanged) {
  PhScene2d scene;
  PhNode2d *node = scene.createNode("Ball");
  node->setPosition({0.0f, 5.0f});
  auto sprite = std::make_shared<PhSpriteComponent2d>();
  node->addComponent(sprite);

  std::unordered_map<std::string, PhVariant> refs;
  const std::optional<PhArchive> baseline = scene.savePlayBaseline(refs);
  ASSERT_TRUE(baseline) << "a 2D scene restores on stop, as a 3D scene does";

  node->setPosition({0.0f, -3.0f});
  sprite->setSortingOrder(9);
  scene.createNode("Spawned");

  scene.restorePlayBaseline(*baseline, refs);
  ASSERT_EQ(scene.rootNode()->childCount(), 1u) << "the spawn is gone";
  EXPECT_EQ(scene.rootNode()->getChild(0), node) << "the same object";
  EXPECT_NEAR(node->position().y(), 5.0f, 1e-6f);
  EXPECT_EQ(node->getComponent<PhSpriteComponent2d>(), sprite.get());
  EXPECT_EQ(sprite->sortingOrder(), 0);
}

TEST(PhScene2dTest, IsAKindOfScene) {
  PhScene2d scene;
  EXPECT_EQ(scene.sceneType(), PhScene::SceneType::Scene2D);
  const auto names = scene.componentTypeNames();
  EXPECT_NE(std::ranges::find(names, "SpriteComponent2d"), names.end());
  EXPECT_NE(std::ranges::find(names, "CameraComponent2d"), names.end());
  EXPECT_EQ(std::ranges::find(names, "SpriteLayerComponent"), names.end());
  EXPECT_EQ(
      scene.describeComponentType("SpriteComponent2d")["category"].toString(),
      "2D");

  // The editor's view is not part of the scene.
  scene.setViewScale(50.0f);
  const PhArchive archive = PhScene2dArchive::saveScene(scene);
  EXPECT_EQ(archive.find("viewScale"), nullptr);
}

TEST(PhScene2dTest, TheEditorsViewMapsItsPixelsToTheWorld) {
  PhScene2d scene;
  scene.setViewportSize(800, 600);
  scene.setViewCenter({2.0f, 1.0f});
  scene.setViewScale(100.0f);
  const PhVector2f middle = scene.viewportToWorld(400.0f, 300.0f);
  EXPECT_NEAR(middle.x(), 2.0f, 1e-5f);
  EXPECT_NEAR(middle.y(), 1.0f, 1e-5f);
  const PhVector2f topLeft = scene.viewportToWorld(0.0f, 0.0f);
  EXPECT_NEAR(topLeft.x(), -2.0f, 1e-5f);
  EXPECT_NEAR(topLeft.y(), 4.0f, 1e-5f);

  // The matrix says the same.
  const PhMatrix4f vp = scene.editorViewProjection();
  const PhVector2f ndc = transformPoint(vp, -2.0f, 4.0f);
  EXPECT_NEAR(ndc.x(), -1.0f, 1e-5f);
  EXPECT_NEAR(ndc.y(), 1.0f, 1e-5f);
}

// All of the scene stays in view in a view of another size, until it is moved.
TEST(PhScene2dTest, AFittedViewStaysSoInAnotherSize) {
  PhScene2d scene;
  auto *node = scene.createNode("Camera");
  node->createComponent("CameraComponent2d");
  scene.dispatchEvent(PhViewportResizeEvent{.width = 800, .height = 600});
  EXPECT_FALSE(scene.isViewFitted());
  scene.fitView();
  EXPECT_TRUE(scene.isViewFitted());
  const float scale = scene.viewScale();
  scene.dispatchEvent(PhViewportResizeEvent{.width = 400, .height = 300});
  EXPECT_NEAR(scene.viewScale(), scale / 2.0f, scale * 1e-4f);

  scene.setViewCenter({5.0f, 5.0f});
  EXPECT_FALSE(scene.isViewFitted());
  scene.dispatchEvent(PhViewportResizeEvent{.width = 800, .height = 600});
  EXPECT_NEAR(scene.viewScale(), scale / 2.0f, scale * 1e-4f);
  EXPECT_EQ(scene.viewCenter(), PhVector2f(5.0f, 5.0f));
}
// Home with nothing in the scene goes back to the origin, not nowhere.
TEST(PhScene2dTest, HomeInAnEmptySceneGoesToTheOrigin) {
  PhScene2d scene;
  scene.setViewportSize(800, 600);
  scene.setViewCenter({609.0f, 1087.0f});
  scene.setViewScale(95.0f);
  scene.fitView();
  EXPECT_EQ(scene.viewCenter(), PhVector2f(0.0f, 0.0f));
  EXPECT_EQ(scene.viewScale(), PhScene2d::kDefaultViewScale);
}

namespace {
PhMouseButtonEvent leftButton(PhMouseButtonEvent::Action action, float x,
                              float y) {
  return {PhMouseButtonEvent::Button::Left, action, x, y, PhModNone};
}

PhMouseMoveEvent moveTo(float x, float y, uint32_t modifiers = PhModNone) {
  return {x, y, 0.0f, 0.0f, modifiers};
}

// Drags the gizmo from view pixel `from` to `to`, releasing there.
void drag(PhScene2d &scene, PhVector2f from, PhVector2f to,
          uint32_t modifiers = PhModNone) {
  scene.dispatchEvent(
      leftButton(PhMouseButtonEvent::Action::Press, from.x(), from.y()));
  scene.dispatchEvent(moveTo(to.x(), to.y(), modifiers));
  scene.dispatchEvent(
      leftButton(PhMouseButtonEvent::Action::Release, to.x(), to.y()));
}

// The 3D gizmo's span on screen, which the 2D one is drawn at.
constexpr float kSpan = 90.0f;

void expectNear(const PhVector2f &v, float x, float y, const char *what) {
  EXPECT_NEAR(v.x(), x, 1e-3f) << what;
  EXPECT_NEAR(v.y(), y, 1e-3f) << what;
}
} // namespace

// The gizmo stands at the median of the selection's origins and carries all
// of it by the world-space drag, each node in its own parent's frame; an
// arrow keeps the drag on its axis.
TEST(PhScene2dTest, TheGizmoMovesTheSelection) {
  PhScene2d scene;
  scene.setViewportSize(200, 100);
  scene.setViewScale(50.0f);
  PhNode2d *a = scene.createNode("A");
  a->setPosition({1.0f, 0.0f});
  PhNode2d *parent = scene.createNode("Parent");
  parent->setPosition({-2.0f, 0.0f});
  parent->setScale({2.0f, 2.0f});
  PhNode2d *b = parent->createChild("B");
  b->setPosition({0.5f, 0.25f});
  auto gizmo = std::make_shared<PhTransformGizmoComponent2d>();
  gizmo->setSelection({a->id(), b->id()});
  a->addComponent(gizmo);

  // A is at (1, 0), B at (-1, 0.5): the pivot (0, 0.25) is pixel (100, 37.5).
  expectNear(gizmo->pivot(), 0.0f, 0.25f, "pivot");
  using H = PhTransformGizmo2dHandle;
  EXPECT_EQ(gizmo->handleAt(100.0f, 37.5f), H::Center);
  EXPECT_EQ(gizmo->handleAt(100.0f + 0.6f * kSpan, 37.5f), H::X);
  EXPECT_EQ(gizmo->handleAt(100.0f, 37.5f - 0.6f * kSpan), H::Y);
  EXPECT_EQ(gizmo->handleAt(100.0f + 0.32f * kSpan, 37.5f - 0.32f * kSpan),
            H::Plane);
  EXPECT_EQ(gizmo->handleAt(20.0f, 90.0f), H::None);

  drag(scene, {100.0f, 37.5f}, {125.0f, 12.5f});
  EXPECT_FALSE(gizmo->isDragging());
  expectNear(a->position(), 1.5f, 0.5f, "A");
  // Half a unit in the world is a quarter in its scaled parent.
  expectNear(b->position(), 0.75f, 0.5f, "B");

  // Along x only, wherever the cursor goes. The pivot is now (0.5, 0.75).
  const PhVector2f at = a->position();
  drag(scene, {125.0f + 0.5f * kSpan, 12.5f}, {135.0f + 0.5f * kSpan, 60.0f});
  EXPECT_EQ(gizmo->pressedHandle(), H::X);
  expectNear(a->position(), at.x() + 0.2f, at.y(), "along x");

  // A locked transform shows no gizmo to take.
  a->setTransformLocked(true);
  EXPECT_EQ(gizmo->handleAt(gizmo->pivot().x() * 50.0f + 100.0f,
                            50.0f - gizmo->pivot().y() * 50.0f),
            H::None);
}

// The ring turns the selection about the pivot, each node by the same angle
// counter-clockwise; Ctrl snaps the turn to 15 degrees.
TEST(PhScene2dTest, TheGizmoTurnsTheSelection) {
  PhScene2d scene;
  scene.setViewportSize(400, 200);
  scene.setViewScale(50.0f);
  PhNode2d *a = scene.createNode("A");
  a->setPosition({1.0f, 0.0f});
  PhNode2d *c = scene.createNode("C");
  c->setPosition({3.0f, 0.0f});
  c->setRotation(10.0f);
  auto gizmo = std::make_shared<PhTransformGizmoComponent2d>();
  gizmo->setMode(PhTransformGizmoMode::Rotate);
  gizmo->setSelection({a->id(), c->id()});
  a->addComponent(gizmo);

  // The pivot (2, 0) is pixel (300, 100); the ring is 0.85 of the span out.
  using H = PhTransformGizmo2dHandle;
  const float ring = 0.85f * kSpan;
  EXPECT_EQ(gizmo->handleAt(300.0f + ring, 100.0f), H::Ring);
  EXPECT_EQ(gizmo->handleAt(300.0f + ring * 0.5f, 100.0f), H::None);

  // A quarter turn: from the ring's right to its top (up on screen is +y).
  drag(scene, {300.0f + ring, 100.0f}, {300.0f, 100.0f - ring});
  expectNear(a->position(), 2.0f, -1.0f, "A swung round");
  expectNear(c->position(), 2.0f, 1.0f, "C swung round");
  EXPECT_NEAR(a->rotation(), 90.0f, 1e-3f);
  EXPECT_NEAR(c->rotation(), 100.0f, 1e-3f);

  // 50 degrees with Ctrl held is 45.
  const float r = deg2rad(50.0f);
  drag(scene, {300.0f + ring, 100.0f},
       {300.0f + ring * std::cos(r), 100.0f - ring * std::sin(r)}, PhModCtrl);
  EXPECT_NEAR(a->rotation(), 135.0f, 1e-3f);
}

// A box stretches along its world axis about the pivot, the square and the
// outer circle both ways; a turned node takes the stretch on the axis of its
// own that lies along the world one.
TEST(PhScene2dTest, TheGizmoStretchesTheSelection) {
  PhScene2d scene;
  scene.setViewportSize(400, 200);
  scene.setViewScale(50.0f);
  PhNode2d *a = scene.createNode("A");
  PhNode2d *turned = scene.createNode("Turned");
  turned->setPosition({1.0f, 0.0f});
  turned->setRotation(90.0f);
  auto gizmo = std::make_shared<PhTransformGizmoComponent2d>();
  gizmo->setMode(PhTransformGizmoMode::Scale);
  gizmo->setSelection({a->id(), turned->id()});
  a->addComponent(gizmo);

  // The pivot (0.5, 0) is pixel (225, 100).
  using H = PhTransformGizmo2dHandle;
  const PhVector2f pivot(225.0f, 100.0f);
  const float box = 0.9f * kSpan;
  EXPECT_EQ(gizmo->handleAt(pivot.x() + box, pivot.y()), H::X);
  EXPECT_EQ(gizmo->handleAt(pivot.x(), pivot.y() - box), H::Y);
  EXPECT_EQ(gizmo->handleAt(pivot.x() - kSpan, pivot.y()), H::Outer);

  // Twice as wide: the box follows the cursor out to twice its distance.
  drag(scene, {pivot.x() + box, pivot.y()},
       {pivot.x() + 2.0f * box, pivot.y()});
  expectNear(a->scale(), 2.0f, 1.0f, "A wider");
  expectNear(a->position(), -0.5f, 0.0f, "A away from the pivot");
  // Turned a quarter, its own y lies along the world's x.
  expectNear(turned->scale(), 1.0f, 2.0f, "Turned taller");
  expectNear(turned->position(), 1.5f, 0.0f, "Turned away from the pivot");

  // The square both ways, half as big; Ctrl keeps it to tenths.
  const float plane = 0.32f * kSpan;
  drag(scene, {pivot.x() + plane, pivot.y() - plane},
       {pivot.x() + plane * 0.52f, pivot.y() - plane * 0.52f}, PhModCtrl);
  expectNear(a->scale(), 1.0f, 0.5f, "A both ways");
  expectNear(turned->scale(), 0.5f, 1.0f, "Turned both ways");
}

// The editor's gizmo and view controller are never saved, and one a file
// still has is not made again: the editor puts its own on.
TEST(PhScene2dTest, EditorOnlyComponentsStayOutOfTheFile) {
  PhScene2d scene;
  PhNode2d *a = scene.createNode("A");
  auto gizmo = std::make_shared<PhTransformGizmoComponent2d>();
  a->addComponent(gizmo);
  scene.rootNode()->addComponent(
      std::make_shared<PhViewControllerComponent2d>());
  EXPECT_TRUE(gizmo->hasFlag(PhComponentFlag::EditorOnly));

  PhArchive archive = PhScene2dArchive::saveScene(scene);
  const std::string text = archive.dump(PhArchive::Format::YAML);
  EXPECT_EQ(text.find("TransformGizmoComponent2d"), std::string::npos);
  EXPECT_EQ(text.find("ViewControllerComponent2d"), std::string::npos);

  // A node saved with one, as files once were.
  PhArchive node = PhScene2dArchive::saveNode(*a);
  PhArchive saved = PhScene2dArchive::saveComponent(*gizmo);
  ASSERT_FALSE(saved.isNull());
  node["components"].push(saved);
  auto made = PhScene2dArchive::createNode(node);
  ASSERT_TRUE(made);
  EXPECT_EQ(made->componentCount(), 0u);
}

// The wheel zooms about the cursor: the world point under it stays there.
TEST(PhScene2dTest, TheViewZoomsAboutTheCursor) {
  PhScene2d scene;
  scene.setViewportSize(200, 100);
  scene.setViewScale(100.0f);
  auto controller = std::make_shared<PhViewControllerComponent2d>();
  scene.rootNode()->addComponent(controller);

  scene.dispatchEvent(PhMouseMoveEvent{150.0f, 50.0f, 0.0f, 0.0f});
  const PhVector2f under = scene.viewportToWorld(150.0f, 50.0f);
  PhMouseScrollEvent scroll;
  scroll.dy = 1.0f;
  EXPECT_TRUE(scene.dispatchEvent(scroll));
  EXPECT_GT(scene.viewScale(), 100.0f);
  const PhVector2f after = scene.viewportToWorld(150.0f, 50.0f);
  EXPECT_NEAR(after.x(), under.x(), 1e-4f);
  EXPECT_NEAR(after.y(), under.y(), 1e-4f);

  // A grab: what was under the cursor follows it one to one.
  controller->beginGesture();
  controller->panBy(50.0f, 0.0f);
  const PhVector2f grabbed = scene.viewportToWorld(200.0f, 50.0f);
  EXPECT_NEAR(grabbed.x(), after.x(), 1e-4f);
}

// The node commands take a node of any kind: what they make is the parent's
// kind, and a 3D node keeps where it is in the world when it moves.
TEST(PhScene2dTest, TheNodeCommandsTakeEveryKind) {
  PhScene2d scene;
  PhCreateNodeCommand create(scene.rootNode(), "Made");
  create.execute();
  ASSERT_NE(create.createdNode(), nullptr);
  EXPECT_NE(dynamic_cast<PhNode2d *>(create.createdNode()), nullptr);
  EXPECT_EQ(scene.rootNode()->childCount(), 1u);

  PhDeleteNodeCommand remove(create.createdNode());
  remove.execute();
  EXPECT_EQ(scene.rootNode()->childCount(), 0u);
  remove.undo();
  EXPECT_EQ(scene.rootNode()->childCount(), 1u);
  create.undo();
  EXPECT_EQ(scene.rootNode()->childCount(), 0u);

  PhScene3d scene3d;
  PhNode3d *from = scene3d.createNode("From");
  PhNode3d *to = scene3d.createNode("To");
  to->transform().setPosition({5.0f, 0.0f, 0.0f});
  PhNode3d *child = from->createChild("Child");
  child->transform().setPosition({1.0f, 2.0f, 3.0f});
  PhMoveNodeCommand move(child, to, 0);
  move.execute();
  EXPECT_EQ(child->parent(), to);
  EXPECT_TRUE(child->transform().position().isApprox(
      PhVector3f(-4.0f, 2.0f, 3.0f), 1e-5f))
      << "the same place in the world";
  move.undo();
  EXPECT_EQ(child->parent(), from);
  EXPECT_TRUE(
      child->transform().position().isApprox(PhVector3f(1.0f, 2.0f, 3.0f)));
}

// A 3D node's rotation as the editor shows it: the angles it was typed as,
// written back as a rotation and the hint that keeps them.
TEST(PhScene2dTest, EulerAnglesStayAsTyped) {
  PhNode3d node("Node");
  node.setEulerAngles({0.0f, 270.0f, 0.0f});
  EXPECT_TRUE(node.eulerAngles().isApprox(PhVector3f(0.0f, 270.0f, 0.0f)));
  EXPECT_TRUE(node.transform().rotation().isApprox(
      PhQuaternionf(PhVector3f::UnitY(), 1.5f * 3.14159265f), 1e-5f));
  // A rotation set otherwise shows as the triple nearest the hint.
  node.transform().setRotation(PhQuaternionf::Identity());
  EXPECT_TRUE(node.eulerAngles().isApprox(PhVector3f(0.0f, 360.0f, 0.0f)) ||
              node.eulerAngles().isZero(1e-4f));
}

// The physics components come back as they were: a polygon's points, and the
// node a joint holds by reference.
TEST(PhScene2dTest, PhysicsComponentsComeBackFromTheArchive) {
  PhScene2d scene;
  PhNode2d *anchor = scene.createNode("Anchor");
  PhNode2d *door = scene.createNode("Door");
  auto body = std::make_shared<PhRigidBodyComponent2d>();
  body->setMotion(PhBody2dMotion::Kinematic);
  body->setMass(3.0f);
  body->setFixedRotation(true);
  door->addComponent(body);
  auto collider = std::make_shared<PhColliderComponent2d>();
  collider->setShape(PhShape2dType::Polygon);
  collider->setPoints({{0, 0}, {2, 0}, {1, 1.5f}});
  collider->setSensor(true);
  collider->setLayer(4);
  door->addComponent(collider);
  auto joint = std::make_shared<PhJointComponent2d>();
  joint->setType(PhJoint2dType::Wheel);
  joint->setConnected(PhRef<PhNode2d>(anchor));
  joint->setAnchor({0.5f, -0.25f});
  joint->setEnableMotor(true);
  joint->setMotorSpeed(90.0f);
  door->addComponent(joint);

  const PhArchive archive = PhScene2dArchive::saveScene(scene);
  PhScene2d copy;
  ASSERT_TRUE(PhScene2dArchive::loadScene(copy, archive));
  PhNode2d *loaded = copy.rootNode()->getChild(1);
  auto *b = loaded->getComponent<PhRigidBodyComponent2d>();
  auto *c = loaded->getComponent<PhColliderComponent2d>();
  auto *j = loaded->getComponent<PhJointComponent2d>();
  ASSERT_TRUE(b && c && j);
  EXPECT_EQ(b->motion(), PhBody2dMotion::Kinematic);
  EXPECT_FLOAT_EQ(b->mass(), 3.0f);
  EXPECT_TRUE(b->fixedRotation());
  EXPECT_EQ(c->shape(), PhShape2dType::Polygon);
  ASSERT_EQ(c->points().size(), 3u);
  EXPECT_FLOAT_EQ(c->points()[2].y(), 1.5f);
  EXPECT_TRUE(c->isSensor());
  EXPECT_EQ(c->layer(), 4u);
  EXPECT_EQ(j->type(), PhJoint2dType::Wheel);
  EXPECT_EQ(j->connected().get(), copy.rootNode()->getChild(0));
  EXPECT_FLOAT_EQ(j->anchor().y(), -0.25f);
  EXPECT_TRUE(j->enableMotor());
  EXPECT_FLOAT_EQ(j->motorSpeed(), 90.0f);
}

// A collider says where it is in its node's frame: its outline is what the
// editor draws and picks.
TEST(PhScene2dTest, AColliderIsWhereItsOutlineIs) {
  PhColliderComponent2d box;
  box.setSize({2.0f, 1.0f});
  box.setOffset({1.0f, 0.0f});
  box.setAngle(90.0f);
  const auto bounds = box.localBounds();
  ASSERT_TRUE(bounds);
  EXPECT_NEAR(bounds->width(), 1.0f, 1e-5f);
  EXPECT_NEAR(bounds->height(), 2.0f, 1e-5f);
  EXPECT_NEAR(bounds->x(), 0.5f, 1e-5f);

  // Into a body whose frame is the node's own, scaled by 3.
  PhMatrix4f toBody = PhMatrix4f::Identity();
  toBody(0, 0) = 3.0f;
  toBody(1, 1) = 3.0f;
  PhColliderComponent2d round;
  round.setShape(PhShape2dType::Circle);
  round.setRadius(0.5f);
  round.setOffset({1.0f, 1.0f});
  const PhPhysics2dShape shape = round.describe(toBody);
  EXPECT_NEAR(shape.radius, 1.5f, 1e-5f);
  EXPECT_NEAR(shape.center.x(), 3.0f, 1e-5f);
  EXPECT_EQ(shape.id, round.id());
}

// Where things are is kept from one pick to the next: whatever is done to some
// of them, what is picked is what looking at all of them finds.
TEST(PhScene2dTest, WhatIsPickedIsWhereItIsByNow) {
  PhScene2d scene;
  std::mt19937 random(7);
  const auto any = [&](float from, float to) {
    return std::uniform_real_distribution<float>(from, to)(random);
  };
  std::vector<PhNode2d *> nodes;
  const auto grow = [&](PhNode2d &parent) {
    auto *node = parent.createChild("N" + std::to_string(nodes.size()));
    node->setPosition({any(-3.0f, 3.0f), any(-3.0f, 3.0f)});
    auto collider = std::make_shared<PhColliderComponent2d>();
    collider->setSize({any(0.2f, 2.0f), any(0.2f, 2.0f)});
    node->addComponent(std::move(collider));
    nodes.push_back(node);
  };
  for (int i = 0; i < 40; ++i)
    grow(i < 10 ? *scene.rootNode() : *nodes[random() % nodes.size()]);

  // As long as nothing is kept.
  const auto shown = [&] {
    std::vector<PhNode2d *> all;
    const std::function<void(PhNode2d *)> walk = [&](PhNode2d *node) {
      if (!node->isShown())
        return;
      all.push_back(node);
      for (auto *child : node->children())
        walk(child);
    };
    walk(scene.rootNode());
    return all;
  };
  const auto frontmost = [&](const PhVector2f &at) -> PhNode2d * {
    const auto all = shown();
    for (auto it = all.rbegin(); it != all.rend(); ++it)
      for (auto *component : (*it)->allComponents())
        if (const auto bounds = component->isEnabled()
                                    ? component->localBounds()
                                    : std::nullopt;
            bounds && bounds->contains((*it)->worldToLocal(at)))
          return *it;
    return nullptr;
  };

  int hits = 0;
  for (int round = 0; round < 400; ++round) {
    PhNode2d *node = nodes[random() % nodes.size()];
    auto *collider = node->getComponent<PhColliderComponent2d>();
    switch (random() % 9) {
    case 0:
    case 1:
      node->setPosition({any(-3.0f, 3.0f), any(-3.0f, 3.0f)});
      break;
    case 2:
      node->setRotation(any(-180.0f, 180.0f));
      break;
    case 3:
      node->setScale({any(0.5f, 1.5f), any(0.5f, 1.5f)});
      break;
    case 4:
      collider->setSize({any(0.2f, 2.0f), any(0.2f, 2.0f)});
      break;
    case 5:
      node->setActive(!node->isActive());
      break;
    case 6:
      collider->setEnabled(!collider->isEnabled());
      break;
    case 7: {
      PhNode2d *to = nodes[random() % nodes.size()];
      bool isBelow = false;
      for (PhNode2d *each = to; each; each = each->parent())
        isBelow = isBelow || each == node;
      if (!isBelow)
        node->moveTo(*to);
      break;
    }
    case 8:
      grow(*node);
      break;
    }
    for (int i = 0; i < 5; ++i) {
      const PhVector2f at(any(-6.0f, 6.0f), any(-6.0f, 6.0f));
      PhNode2d *wanted = frontmost(at);
      ASSERT_EQ(scene.pickNode(at), wanted) << "round " << round;
      hits += wanted != nullptr;
    }
    const PhVector2f from(any(-6.0f, 6.0f), any(-6.0f, 6.0f));
    PhRectf area(from, PhVector2f(0.0f, 0.0f));
    area.expand(from + PhVector2f(2.0f, 2.0f));
    std::vector<PhNode2d *> touched;
    for (PhNode2d *each : shown())
      if (const auto bounds = PhScene2d::worldBounds(*each);
          bounds && bounds->intersects(area))
        touched.push_back(each);
    ASSERT_EQ(scene.pickNodesInRect(area.min(), area.max()), touched)
        << "round " << round;
  }
  EXPECT_GT(hits, 100);

  // One that is taken out is picked no more.
  PhNode2d *last = scene.createNode("Last");
  last->setPosition({50.0f, 0.0f});
  last->addComponent(std::make_shared<PhColliderComponent2d>());
  EXPECT_EQ(scene.pickNode({50.0f, 0.0f}), last);
  scene.removeNodeSafe(last);
  scene.flushPendingDeletions();
  EXPECT_EQ(scene.pickNode({50.0f, 0.0f}), nullptr);
}

// A value given as its fields -- a script's dict, a JSON object -- is the
// value. Before, the write reported success and the node did not move; a
// component made with such properties kept its defaults.
TEST(PhScene2dTest, AValueIsWrittenFromItsFields) {
  using Fields = std::map<std::string, PhVariant>;
  // How a binding hands one over: a loose map, shared.
  const auto fields = [](Fields f) {
    return PhVariant(std::make_shared<Fields>(std::move(f)));
  };
  PhScene2d scene;
  PhNode2d *node = scene.createNode("Crate");
  EXPECT_TRUE(node->setProperty("position", fields({{"x", 1.5}, {"y", -2}})));
  EXPECT_FLOAT_EQ(node->position().x(), 1.5f);
  EXPECT_FLOAT_EQ(node->position().y(), -2.0f);

  PhNode2d *floor = scene.createNodeWithComponentProperties(
      "ColliderComponent2d", Fields{{"size", fields({{"x", 8}, {"y", 0.5}})}},
      "Floor");
  ASSERT_NE(floor, nullptr);
  const auto *collider = floor->getComponent<PhColliderComponent2d>();
  EXPECT_FLOAT_EQ(collider->size().x(), 8.0f);
  EXPECT_FLOAT_EQ(collider->size().y(), 0.5f);

  // A field the type does not have is no value: it is said, and nothing is
  // written.
  EXPECT_THROW(node->setProperty("position", fields({{"z", 3.0}})),
               std::runtime_error);
  EXPECT_FLOAT_EQ(node->position().x(), 1.5f);
}
