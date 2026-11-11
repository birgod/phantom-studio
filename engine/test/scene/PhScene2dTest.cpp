#include <PhCameraComponent2d.hpp>
#include <PhComponent2d.hpp>
#include <PhLayer.hpp>
#include <PhLayerComponent.hpp>
#include <PhNode2d.hpp>
#include <PhNode3d.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dArchive.hpp>
#include <PhSpriteComponent2d.hpp>
#include <PhTypeRegistry.hpp>
#include <gtest/gtest.h>
#include <memory>

// The free 2D scene: nodes in world units (y up), cameras that see a part of
// it, and play sessions that put back what they changed.
namespace {

PhVector2f transformPoint(const PhMatrix4f &m, float x, float y) {
  return {m(0, 0) * x + m(0, 1) * y + m(0, 3),
          m(1, 0) * x + m(1, 1) * y + m(1, 3)};
}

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
  const PhVector2f corner = transformPoint(child->getWorldMatrix(), 1.0f, 0.0f);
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
  EXPECT_EQ(node.getComponentCount(), 1u);
  node.insertNodeComponent(std::make_shared<PhLayerComponent>(), SIZE_MAX);
  EXPECT_EQ(node.getComponentCount(), 1u) << "a layer's component stays off";
  EXPECT_EQ(node.createComponent("LayerComponent"), nullptr);
  EXPECT_NE(node.createComponent("CameraComponent2d"), nullptr);

  EXPECT_EQ(node.insertChildNode(std::make_unique<PhNode3d>("3D")), nullptr);
  EXPECT_EQ(node.insertChildNode(std::make_unique<PhLayer>("Layer")), nullptr);
  EXPECT_EQ(node.getChildCount(), 0u);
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

  ASSERT_EQ(copy.getRootNode()->getChildCount(), 1u);
  PhNode2d *loaded = copy.getRootNode()->getChild(0);
  EXPECT_EQ(loaded->getId(), node->getId());
  EXPECT_EQ(loaded->getName(), "Player");
  EXPECT_NEAR(loaded->position().x(), 1.5f, 1e-6f);
  EXPECT_NEAR(loaded->rotation(), 30.0f, 1e-6f);
  EXPECT_EQ(loaded->getTag(), "hero");
  auto *loadedSprite = loaded->getComponent<PhSpriteComponent2d>();
  ASSERT_NE(loadedSprite, nullptr);
  EXPECT_EQ(loadedSprite->getSortingOrder(), 4);
  EXPECT_FLOAT_EQ(loadedSprite->getPixelsPerUnit(), 32.0f);
  EXPECT_TRUE(loadedSprite->getFlipX());
  EXPECT_FLOAT_EQ(loadedSprite->getColor().g, 0.5f);
  ASSERT_EQ(loaded->getChildCount(), 1u);
  EXPECT_EQ(loaded->getChild(0)->getName(), "Hand");
}

// What a play session changes is put back when it stops -- in place, so the
// objects the editor holds are the same ones afterwards.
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
  ASSERT_EQ(scene.getRootNode()->getChildCount(), 1u) << "the spawn is gone";
  EXPECT_EQ(scene.getRootNode()->getChild(0), node) << "the same object";
  EXPECT_NEAR(node->position().y(), 5.0f, 1e-6f);
  EXPECT_EQ(node->getComponent<PhSpriteComponent2d>(), sprite.get());
  EXPECT_EQ(sprite->getSortingOrder(), 0);
}

TEST(PhScene2dTest, IsAKindOfScene) {
  PhScene2d scene;
  EXPECT_EQ(scene.getSceneType(), PhScene::SceneType::Scene2D);
  const auto names = scene.getComponentTypeNames();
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
