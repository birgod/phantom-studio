#include <PhEngine.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhObjectChanges.hpp>
#include <core/PhObjectRegistry.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <math/PhProjection3d.hpp>
#include <math/PhTransform.hpp>
#include <media/PhMediaService.hpp>
#include <media/PhMediaSource.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhRegistrationBlock.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPhysicsSettingsResource.hpp>
#include <resource/3d/PhPrimitiveMeshResources.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhPreviewOrbit3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/PhSceneWalks3d.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhCameraControllerComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMediaPlayerComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/3d/components/PhTransformGizmoComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include <scene/3d/components/physics/PhTendonComponent3d.hpp>
#include <scene/PhAbsentComponent.hpp>
#include <scene/PhObjectPreset.hpp>
#include <scene/PhSceneNodeArchive.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <serialization/PhAbsentValues.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// ============================================================================
// Test components
// ============================================================================

class CounterComponent : public PhComponent3d {
public:
  int loadCount = 0;
  int unloadCount = 0;
  int startCount = 0;
  int stopCount = 0;
  int updateCount = 0;
  double lastDelta = 0.0;

protected:
  void onLoad() override { ++loadCount; }
  void onUnload() override { ++unloadCount; }
  void onStart() override { ++startCount; }
  void onStop() override { ++stopCount; }
  void onUpdate(double dt) override {
    ++updateCount;
    lastDelta = dt;
  }
};

class TaggedComponent : public PhComponent3d {
public:
  std::string tag;
  explicit TaggedComponent(std::string t) : tag(std::move(t)) {}
};

// Resolves a reference to the node it sits on as it is destroyed -- which is
// from inside that node's destructor.
class ResolveOnDestroyComponent : public PhComponent3d {
public:
  PhRef<PhNode3d> node;
  bool *resolved = nullptr;
  ~ResolveOnDestroyComponent() override {
    if (resolved)
      *resolved = node.get() != nullptr;
  }
};

// ============================================================================
// PhNode3d: construction & basic state
// ============================================================================

TEST(PhNode3dTest, DefaultName) {
  PhNode3d node;
  // Name defaults to empty or some value — just check it doesn't crash
  EXPECT_NO_THROW(node.name());
}

TEST(PhNode3dTest, NamedConstruction) {
  PhNode3d node("Player");
  EXPECT_EQ(node.name(), "Player");
}

TEST(PhNode3dTest, ActiveByDefault) {
  PhNode3d node;
  EXPECT_TRUE(node.isActive());
  EXPECT_TRUE(node.isActiveInHierarchy());
}

TEST(PhNode3dTest, SetActive) {
  PhNode3d node;
  node.setActive(false);
  EXPECT_FALSE(node.isActive());
}

// ============================================================================
// PhNode3d: hierarchy
// ============================================================================

TEST(PhNode3dTest, ParentChild) {
  PhNode3d parent("Parent");
  auto childOwned = std::make_unique<PhNode3d>("Child");
  auto *child = childOwned.get();

  parent.addChild(std::move(childOwned));

  EXPECT_EQ(parent.childCount(), 1u);
  EXPECT_EQ(parent.getChild(0), child);
  EXPECT_EQ(child->parent(), &parent);
}

TEST(PhNode3dTest, RemoveChild) {
  PhNode3d parent;
  auto childOwned = std::make_unique<PhNode3d>("C");
  auto *child = childOwned.get();

  parent.addChild(std::move(childOwned));
  EXPECT_EQ(parent.childCount(), 1u);

  childOwned = parent.takeChild(child);
  EXPECT_EQ(parent.childCount(), 0u);
  EXPECT_EQ(child->parent(), nullptr);
}

TEST(PhNode3dTest, MultipleChildren) {
  PhNode3d root;
  root.addChild(std::make_unique<PhNode3d>("C1"));
  root.addChild(std::make_unique<PhNode3d>("C2"));
  root.addChild(std::make_unique<PhNode3d>("C3"));

  EXPECT_EQ(root.childCount(), 3u);
  EXPECT_EQ(root.children().size(), 3u);
}

TEST(PhNode3dTest, FindChildByName) {
  PhNode3d root;
  auto childOwned = std::make_unique<PhNode3d>("Target");
  auto *child = childOwned.get();
  root.addChild(std::move(childOwned));

  EXPECT_EQ(root.findChild("Target"), child);
  EXPECT_EQ(root.findChild("Missing"), nullptr);
}

TEST(PhNode3dTest, FindChildRecursive) {
  PhNode3d root;
  auto midOwned = std::make_unique<PhNode3d>("Mid");
  auto *mid = midOwned.get();
  auto deepOwned = std::make_unique<PhNode3d>("Deep");
  auto *deep = deepOwned.get();

  mid->addChild(std::move(deepOwned));
  root.addChild(std::move(midOwned));

  EXPECT_EQ(root.findChild("Deep", true), deep);
  EXPECT_EQ(root.findChild("Deep", false), nullptr);
}

TEST(PhNode3dTest, ActiveInHierarchy) {
  PhNode3d parent;
  auto childOwned = std::make_unique<PhNode3d>("Child");
  auto *child = childOwned.get();
  parent.addChild(std::move(childOwned));

  EXPECT_TRUE(child->isActiveInHierarchy());

  parent.setActive(false);
  EXPECT_FALSE(child->isActiveInHierarchy());

  parent.setActive(true);
  child->setActive(false);
  EXPECT_FALSE(child->isActiveInHierarchy());
}

// ============================================================================
// PhNode3d: component management
// ============================================================================

TEST(PhNode3dTest, AddAndGetComponent) {
  PhNode3d node;
  auto comp = std::make_shared<CounterComponent>();

  node.addComponent(comp);

  auto *retrieved = node.getComponent<CounterComponent>();
  ASSERT_NE(retrieved, nullptr);
  EXPECT_EQ(retrieved, comp.get());
}

TEST(PhNode3dTest, GetComponentReturnsNullIfMissing) {
  PhNode3d node;
  EXPECT_EQ(node.getComponent<CounterComponent>(), nullptr);
}

TEST(PhNode3dTest, GetMultipleComponentsOfSameType) {
  PhNode3d node;
  auto c1 = std::make_shared<TaggedComponent>("A");
  auto c2 = std::make_shared<TaggedComponent>("B");

  node.addComponent(c1);
  node.addComponent(c2);

  auto components = node.getComponents<TaggedComponent>();
  EXPECT_EQ(components.size(), 2u);
}

TEST(PhNode3dTest, RemoveComponent) {
  PhNode3d node;
  auto comp = std::make_shared<CounterComponent>();
  node.addComponent(comp);

  node.removeComponent(comp.get());
  EXPECT_EQ(node.getComponent<CounterComponent>(), nullptr);
}

TEST(PhNode3dTest, RemoveComponentUnloadsLoadedComponent) {
  PhNode3d node;
  node.loadNode();

  auto comp = std::make_shared<CounterComponent>();
  node.addComponent(comp);
  EXPECT_EQ(comp->loadCount, 1);

  node.removeComponent(comp.get());
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(comp->isLoaded());
}

TEST(PhNode3dTest, RemoveComponentStopsAndUnloadsStartedComponent) {
  PhNode3d node;
  node.loadNode();
  node.startNode();

  auto comp = std::make_shared<CounterComponent>();
  node.addComponent(comp);
  EXPECT_EQ(comp->loadCount, 1);
  EXPECT_EQ(comp->startCount, 1);

  node.removeComponent(comp.get());
  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(comp->isStarted());
  EXPECT_FALSE(comp->isLoaded());
}

TEST(PhNode3dTest, DetachComponentStopsAndUnloadsStartedComponent) {
  PhNode3d node;
  node.loadNode();
  node.startNode();

  auto comp = std::make_shared<CounterComponent>();
  node.addComponent(comp);

  auto detached = node.detachComponent(comp.get());
  EXPECT_EQ(detached, comp);
  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(comp->isStarted());
  EXPECT_FALSE(comp->isLoaded());
}

TEST(PhScene3dTest, RemoveNodeSafeStopsAndUnloadsRemovedSubtree) {
  PhScene3d scene;
  auto nodeOwned = std::make_unique<PhNode3d>("Removed");
  auto *node = nodeOwned.get();
  auto comp = std::make_shared<CounterComponent>();
  node->addComponent(comp);
  scene.rootNode()->addChild(std::move(nodeOwned));

  scene.start();
  ASSERT_EQ(comp->loadCount, 1);
  ASSERT_EQ(comp->startCount, 1);

  scene.removeNodeSafe(node);

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(comp->isStarted());
  EXPECT_FALSE(comp->isLoaded());
}

TEST(PhScene3dTest, FlushInvalidatesRefsBeforeDestroying) {
  PhScene3d scene;
  auto nodeOwned = std::make_unique<PhNode3d>("Removed");
  auto *node = nodeOwned.get();
  auto *child = node->addChild(std::make_unique<PhNode3d>("Child"));
  bool resolved = true;
  {
    auto comp = std::make_shared<ResolveOnDestroyComponent>();
    comp->node = child;
    comp->resolved = &resolved;
    child->addComponent(comp);
  }
  scene.rootNode()->addChild(std::move(nodeOwned));

  PhRef<PhNode3d> childRef(child);
  const std::string childId = child->id();
  scene.removeNodeSafe(node);
  EXPECT_TRUE(childRef.isValid()) << "removed, but not destroyed yet";

  scene.flushPendingDeletions();
  EXPECT_FALSE(childRef.isValid());
  EXPECT_EQ(childRef.id(), childId);
  // The component went with the child's destructor, and by then the child no
  // longer resolved: a half-destroyed node is not handed out.
  EXPECT_FALSE(resolved);
}

TEST(PhScene3dTest, DestructorStopsAndUnloadsRunningScene) {
  auto scene = std::make_unique<PhScene3d>();
  auto nodeOwned = std::make_unique<PhNode3d>("Owned");
  auto *node = nodeOwned.get();
  auto comp = std::make_shared<CounterComponent>();
  node->addComponent(comp);
  scene->rootNode()->addChild(std::move(nodeOwned));

  scene->start();
  ASSERT_EQ(comp->loadCount, 1);
  ASSERT_EQ(comp->startCount, 1);

  scene.reset();

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(comp->isStarted());
  EXPECT_FALSE(comp->isLoaded());
}

TEST(PhScene3dTest, UnloadStopsRunningScene) {
  PhScene3d scene;
  auto nodeOwned = std::make_unique<PhNode3d>("Owned");
  auto *node = nodeOwned.get();
  auto comp = std::make_shared<CounterComponent>();
  node->addComponent(comp);
  scene.rootNode()->addChild(std::move(nodeOwned));

  scene.start();
  ASSERT_EQ(comp->loadCount, 1);
  ASSERT_EQ(comp->startCount, 1);

  scene.unload();

  EXPECT_EQ(scene.sceneState(), PhScene::SceneState::Stopped);
  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(comp->isStarted());
  EXPECT_FALSE(comp->isLoaded());
}

TEST(PhNode3dTest, AllComponents) {
  PhNode3d node;
  node.addComponent(std::make_shared<CounterComponent>());
  node.addComponent(std::make_shared<TaggedComponent>("t"));

  EXPECT_EQ(node.allComponents().size(), 2u);
}

TEST(PhNode3dTest, GetComponentInChildren) {
  PhNode3d root;
  auto childOwned = std::make_unique<PhNode3d>("Child");
  auto *child = childOwned.get();
  auto comp = std::make_shared<CounterComponent>();
  child->addComponent(comp);
  root.addChild(std::move(childOwned));

  auto *found = root.getComponentInChildren<CounterComponent>();
  EXPECT_EQ(found, comp.get());
}

TEST(PhNode3dTest, GetComponentInParent) {
  PhNode3d parent;
  auto childOwned = std::make_unique<PhNode3d>("Child");
  auto *child = childOwned.get();
  auto comp = std::make_shared<CounterComponent>();
  parent.addComponent(comp);
  parent.addChild(std::move(childOwned));

  auto *found = child->getComponentInParent<CounterComponent>();
  EXPECT_EQ(found, comp.get());
}

// ============================================================================
// PhNode3d: lifecycle propagation
// ============================================================================

TEST(PhNode3dTest, StartPropagatestoComponents) {
  PhNode3d node;
  auto comp = std::make_shared<CounterComponent>();
  node.addComponent(comp);

  node.startNode();
  EXPECT_EQ(comp->startCount, 1);

  node.stopNode();
  EXPECT_EQ(comp->stopCount, 1);
}

TEST(PhNode3dTest, UpdatePropagates) {
  PhNode3d node;
  auto comp = std::make_shared<CounterComponent>();
  node.addComponent(comp);

  node.startNode();
  node.updateNode(0.016);
  node.updateNode(0.016);
  EXPECT_EQ(comp->updateCount, 2);
  EXPECT_DOUBLE_EQ(comp->lastDelta, 0.016);
  node.stopNode();
}

// Catches a component's transport stop() standing in for the scene's: the
// scene stopped the playback and never the component, so it stayed started and
// the next start skipped onStart().
TEST(PhNode3dTest, AComponentWithATransportStopsAndStartsWithTheScene) {
  PhNode3d node;
  auto animation = std::make_shared<PhAnimationComponent3d>();
  auto timeline = std::make_shared<PhTimelineComponent3d>();
  node.addComponent(animation);
  node.addComponent(timeline);

  for (int round = 0; round < 2; ++round) {
    node.startNode();
    EXPECT_TRUE(animation->isStarted()) << "round " << round;
    EXPECT_TRUE(timeline->isStarted()) << "round " << round;
    node.stopNode();
    EXPECT_FALSE(animation->isStarted()) << "round " << round;
    EXPECT_FALSE(timeline->isStarted()) << "round " << round;
  }
}

TEST(PhNode3dTest, LifecyclePropagatestoChildren) {
  PhNode3d root;
  auto childOwned = std::make_unique<PhNode3d>("Child");
  auto *child = childOwned.get();
  auto comp = std::make_shared<CounterComponent>();
  child->addComponent(comp);
  root.addChild(std::move(childOwned));

  root.startNode();
  root.updateNode(0.1);
  root.stopNode();

  EXPECT_EQ(comp->startCount, 1);
  EXPECT_EQ(comp->updateCount, 1);
  EXPECT_EQ(comp->stopCount, 1);
}

TEST(PhNode3dTest, AddChildLoadsAndStartsWhenParentIsStarted) {
  PhNode3d root;
  root.loadNode();
  root.startNode();

  auto childOwned = std::make_unique<PhNode3d>("Child");
  auto *child = childOwned.get();
  auto comp = std::make_shared<CounterComponent>();
  child->addComponent(comp);

  root.addChild(std::move(childOwned));

  EXPECT_EQ(comp->loadCount, 1);
  EXPECT_EQ(comp->startCount, 1);
  EXPECT_TRUE(child->isLoaded());
  EXPECT_TRUE(child->isStarted());
}

TEST(PhNode3dTest, RemoveChildStopsAndUnloadsDetachedSubtree) {
  PhNode3d root;
  auto childOwned = std::make_unique<PhNode3d>("Child");
  auto *child = childOwned.get();
  auto comp = std::make_shared<CounterComponent>();
  child->addComponent(comp);
  root.addChild(std::move(childOwned));
  root.loadNode();
  root.startNode();

  childOwned = root.takeChild(child);

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_FALSE(child->isStarted());
  EXPECT_FALSE(child->isLoaded());
}

TEST(PhNode3dTest, ReparentToDifferentRunningSceneRestartsSubtree) {
  PhScene3d sceneA;
  PhScene3d sceneB;
  auto nodeOwned = std::make_unique<PhNode3d>("Moved");
  auto *node = nodeOwned.get();
  auto comp = std::make_shared<CounterComponent>();
  node->addComponent(comp);
  sceneA.rootNode()->addChild(std::move(nodeOwned));

  sceneA.start();
  sceneB.start();
  ASSERT_EQ(comp->loadCount, 1);
  ASSERT_EQ(comp->startCount, 1);

  node->moveTo(*sceneB.rootNode());

  EXPECT_EQ(comp->stopCount, 1);
  EXPECT_EQ(comp->unloadCount, 1);
  EXPECT_EQ(comp->loadCount, 2);
  EXPECT_EQ(comp->startCount, 2);
  EXPECT_EQ(node->scene(), &sceneB);
  EXPECT_TRUE(node->isLoaded());
  EXPECT_TRUE(node->isStarted());
}

TEST(PhNode3dTest, InactiveNodeSkipsUpdate) {
  PhNode3d node;
  auto comp = std::make_shared<CounterComponent>();
  node.addComponent(comp);
  node.startNode();

  node.setActive(false);
  node.updateNode(0.016);
  EXPECT_EQ(comp->updateCount, 0);

  node.stopNode();
}

// Catches a node made active while playing leaving what is under it unstarted:
// it was inactive when the scene started, so nothing below it had started, and
// becoming active only told the components, which then never updated.
TEST(PhNode3dTest, ANodeMadeActiveWhilePlayingStartsWhatIsUnderIt) {
  PhNode3d root;
  auto ownedNode = std::make_unique<PhNode3d>("Node");
  PhNode3d *node = ownedNode.get();
  auto ownedChild = std::make_unique<PhNode3d>("Child");
  PhNode3d *child = ownedChild.get();
  node->addChild(std::move(ownedChild));
  root.addChild(std::move(ownedNode));
  auto onNode = std::make_shared<CounterComponent>();
  auto onChild = std::make_shared<CounterComponent>();
  node->addComponent(onNode);
  child->addComponent(onChild);
  node->setActive(false);

  root.loadNode();
  root.startNode();
  EXPECT_FALSE(onNode->isStarted());
  EXPECT_FALSE(onChild->isStarted());

  node->setActive(true);
  EXPECT_EQ(onNode->startCount, 1);
  EXPECT_EQ(onChild->startCount, 1);
  root.updateNode(0.016);
  EXPECT_EQ(onNode->updateCount, 1);
  EXPECT_EQ(onChild->updateCount, 1);

  // Inactive again: paused, not stopped, and not started twice on return.
  node->setActive(false);
  EXPECT_TRUE(onNode->isStarted());
  root.updateNode(0.016);
  EXPECT_EQ(onNode->updateCount, 1);
  node->setActive(true);
  EXPECT_EQ(onNode->startCount, 1);

  root.stopNode();
  EXPECT_EQ(onNode->stopCount, 1);
  EXPECT_EQ(onChild->stopCount, 1);
}

// The same for a node switched on with `enabled`.
TEST(PhNode3dTest, ANodeEnabledWhilePlayingStartsItsComponents) {
  PhNode3d node;
  auto comp = std::make_shared<CounterComponent>();
  node.addComponent(comp);
  node.setEnabled(false);
  node.startNode();
  EXPECT_FALSE(comp->isStarted());

  node.setEnabled(true);
  EXPECT_EQ(comp->startCount, 1);
  node.stopNode();
  EXPECT_EQ(comp->stopCount, 1);
}

// ============================================================================
// PhNode3d: tag and layer
// ============================================================================

TEST(PhNode3dTest, TagAndLayer) {
  PhNode3d node;
  node.setTag("Enemy");
  EXPECT_EQ(node.tag(), "Enemy");

  node.setLayer(0x02);
  EXPECT_EQ(node.layer(), 0x02u);
}

TEST(PhNode3dTest, Flags) {
  PhNode3d node;

  EXPECT_EQ(node.flags(), 0u);
  EXPECT_FALSE(node.hasFlag(PhNodeFlag::EditorOnly));

  node.setFlag(PhNodeFlag::EditorOnly);
  node.setFlag(PhNodeFlag::HiddenInHierarchy);
  EXPECT_TRUE(node.hasFlag(PhNodeFlag::EditorOnly));
  EXPECT_TRUE(node.hasFlag(PhNodeFlag::HiddenInHierarchy));

  node.setFlag(PhNodeFlag::EditorOnly, false);
  EXPECT_FALSE(node.hasFlag(PhNodeFlag::EditorOnly));
  EXPECT_TRUE(node.hasFlag(PhNodeFlag::HiddenInHierarchy));

  node.setFlags(static_cast<uint32_t>(PhNodeFlag::NotSerializable));
  EXPECT_TRUE(node.hasFlag(PhNodeFlag::NotSerializable));
  EXPECT_FALSE(node.hasFlag(PhNodeFlag::HiddenInHierarchy));
}

// ============================================================================
// PhNode3d: transform
// ============================================================================

TEST(PhNode3dTest, TransformAccess) {
  PhNode3d node;
  auto &t = node.transform();

  t.setPosition(PhVector3f(1.f, 2.f, 3.f));
  EXPECT_FLOAT_EQ(node.transform().position().x(), 1.f);
  EXPECT_FLOAT_EQ(node.transform().position().y(), 2.f);
  EXPECT_FLOAT_EQ(node.transform().position().z(), 3.f);
}

TEST(PhNode3dTest, WorldMatrix) {
  PhNode3d node;
  auto mat = node.worldMatrix();
  // With identity transform, world matrix should be identity
  EXPECT_FLOAT_EQ(mat(0, 0), 1.f);
  EXPECT_FLOAT_EQ(mat(1, 1), 1.f);
  EXPECT_FLOAT_EQ(mat(2, 2), 1.f);
  EXPECT_FLOAT_EQ(mat(3, 3), 1.f);
}

TEST(PhCameraComponent3dTest, ViewMatrixConvertsWorldForwardToNegativeViewZ) {
  PhNode3d cameraNode("Camera");
  cameraNode.transform().setPosition({0.0f, 0.0f, 0.0f});
  cameraNode.transform().lookAt({0.0f, 0.0f, 10.0f});

  auto camera = std::make_shared<PhCameraComponent3d>();
  cameraNode.addComponent(camera);

  PhVector3f viewPoint = camera->viewMatrix() * PhVector3f(0.0f, 0.0f, 10.0f);
  EXPECT_TRUE(viewPoint.isApprox({0.0f, 0.0f, -10.0f}, 1e-6f));
}

TEST(PhCameraComponent3dTest,
     PerspectiveProjectionMapsNearAndFarToZeroOneDepth) {
  PhCameraComponent3d camera;
  camera.setResolution({512, 512});
  camera.setPerspective(60.0f, 0.1f, 100.0f);

  PhMatrix4f projection = camera.projectionMatrix();
  PhVector4f nearClip =
      PhVector4f(projection * PhVector4f(0.0f, 0.0f, -0.1f, 1.0f));
  PhVector4f farClip =
      PhVector4f(projection * PhVector4f(0.0f, 0.0f, -100.0f, 1.0f));

  EXPECT_NEAR(nearClip.z() / nearClip.w(), 0.0f, 1e-5f);
  EXPECT_NEAR(farClip.z() / farClip.w(), 1.0f, 1e-5f);
}

TEST(PhCameraComponent3dTest,
     OrthographicProjectionMapsNearAndFarToZeroOneDepth) {
  PhCameraComponent3d camera;
  camera.setOrthographic(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 100.0f);

  PhMatrix4f projection = camera.projectionMatrix();
  PhVector4f nearClip =
      PhVector4f(projection * PhVector4f(0.0f, 0.0f, -0.1f, 1.0f));
  PhVector4f farClip =
      PhVector4f(projection * PhVector4f(0.0f, 0.0f, -100.0f, 1.0f));

  EXPECT_NEAR(nearClip.z(), 0.0f, 1e-5f);
  EXPECT_NEAR(farClip.z(), 1.0f, 1e-5f);
}

// A camera's shape is its resolution's, as a projector's is.
TEST(PhCameraComponent3dTest, DerivesAspectRatioFromResolution) {
  PhCameraComponent3d camera;

  EXPECT_EQ(camera.resolution(), PhVector2i(1920, 1080));
  EXPECT_FLOAT_EQ(camera.aspectRatio(), 16.0f / 9.0f);

  camera.setResolution({1440, 1080});
  EXPECT_FLOAT_EQ(camera.aspectRatio(), 4.0f / 3.0f);

  const PhMatrix4f projection = camera.projectionMatrix();
  const float tanHalfFov =
      std::tan(camera.fieldOfView() * (std::numbers::pi_v<float> / 360.0f));
  EXPECT_NEAR(projection(0, 0), 1.0f / ((4.0f / 3.0f) * tanHalfFov), 1e-5f);

  camera.setResolution({0, 0});
  EXPECT_EQ(camera.resolution(), PhVector2i(1, 1));
  EXPECT_FLOAT_EQ(camera.aspectRatio(), 1.0f);
}

// ⚠️ A picture of another shape is the middle of the camera's frame: cropped,
// never widened past what the camera sees and never stretched.
TEST(PhCameraComponent3dTest, APictureOfAnotherShapeIsTheMiddleOfTheFrame) {
  PhCameraComponent3d camera;
  camera.setResolution({200, 100});
  camera.setPerspective(60.0f, 0.1f, 100.0f);
  camera.setLensShift({0.2f, -0.1f});

  const auto ndc = [](const PhMatrix4f &viewProjection) {
    const PhVector4f clip(viewProjection * PhVector4f(0.3f, 0.2f, -5.0f, 1.0f));
    return PhVector2f(clip.x() / clip.w(), clip.y() / clip.w());
  };
  const PhVector2f own = ndc(camera.viewProjectionMatrix());

  // Square: the frame's sides go, so what is left is twice as wide on screen.
  const PhVector2f square = ndc(camera.getViewProjectionMatrix(1.0f));
  EXPECT_NEAR(square.x(), own.x() * 2.0f, 1e-5f);
  EXPECT_NEAR(square.y(), own.y(), 1e-5f);

  // Wider still: its top and bottom go.
  const PhVector2f wide = ndc(camera.getViewProjectionMatrix(4.0f));
  EXPECT_NEAR(wide.x(), own.x(), 1e-5f);
  EXPECT_NEAR(wide.y(), own.y() * 2.0f, 1e-5f);

  // Its own shape is its own frame, and asking changes nothing about it.
  EXPECT_TRUE(camera.getViewProjectionMatrix(2.0f).isApprox(
      camera.viewProjectionMatrix()));
  EXPECT_EQ(camera.resolution(), PhVector2i(200, 100));
}

TEST(PhProjection3dTest, MatchesCameraPerspectiveProjection) {
  PhProjection3d projectionData;
  projectionData.setPerspective(45.0f, 16.0f / 9.0f, 0.25f, 250.0f);
  projectionData.setLensShift({0.1f, -0.2f});

  PhCameraComponent3d camera;
  camera.setPerspective(45.0f, 0.25f, 250.0f);
  camera.setLensShift({0.1f, -0.2f});

  EXPECT_TRUE(projectionData.matrix().isApprox(camera.projectionMatrix()));
}

TEST(PhProjectorComponent3dTest, UsesSharedProjectionMath) {
  PhProjectorComponent3d projector;
  projector.setPerspective(60.0f, 0.1f, 100.0f);

  PhMatrix4f projection = projector.projectionMatrix();
  PhVector4f nearClip =
      PhVector4f(projection * PhVector4f(0.0f, 0.0f, -0.1f, 1.0f));
  PhVector4f farClip =
      PhVector4f(projection * PhVector4f(0.0f, 0.0f, -100.0f, 1.0f));

  EXPECT_NEAR(nearClip.z() / nearClip.w(), 0.0f, 1e-5f);
  EXPECT_NEAR(farClip.z() / farClip.w(), 1.0f, 1e-5f);
}

// The editor camera's view presets and projection switch.
namespace {

// A node carrying a camera + controller, framed 5 units in front of the origin
// like the editor's default vantage.
std::unique_ptr<PhNode3d>
makeControlledCamera(std::shared_ptr<PhCameraControllerComponent3d> &outCtrl) {
  auto node = std::make_unique<PhNode3d>("EditorCamera");
  node->transform().setPosition(PhVector3f(0.0f, 0.0f, -5.0f));
  node->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
  auto cam = std::make_shared<PhCameraComponent3d>();
  cam->setPerspective(60.0f, 0.1f, 1000.0f);
  node->addComponent(cam);
  outCtrl = std::make_shared<PhCameraControllerComponent3d>();
  node->addComponent(outCtrl);
  outCtrl->setTarget(PhVector3f(0.0f, 0.0f, 0.0f));
  return node;
}

} // namespace

// The near plane is derived from the orbit distance, and it used to be
// re-derived on zoom alone. So a restored session opened with whatever near
// plane the camera had been built with -- at the editor's closer vantages that
// clips the foreground away, and the first scroll silently put it right, which
// is why it read as "the near part is cut off until you touch the wheel".
TEST(PhCameraControllerComponent3dTest, TheNearPlaneFollowsARestoredVantage) {
  std::shared_ptr<PhCameraControllerComponent3d> ctrl;
  auto node = makeControlledCamera(ctrl);
  auto *cam = node->getComponent<PhCameraComponent3d>();
  ASSERT_NE(cam, nullptr);

  // Exactly what the editor does when it restores a viewport: place the camera,
  // aim it, hand the controller the pivot. No zoom anywhere.
  const auto restore = [&](const PhVector3f &position,
                           const PhVector3f &target) {
    cam->setNearPlane(0.1f); // the value a freshly built camera carries
    node->transform().setPosition(position);
    node->transform().lookAt(target);
    ctrl->setTarget(target);
  };

  restore(PhVector3f(0.0f, 0.0f, -5.0f), PhVector3f::Zero());
  EXPECT_NEAR(cam->nearPlane(), 0.05f, 1e-6f);

  // Closer in, where a 0.1 near plane reaches a third of the way to the pivot.
  restore(PhVector3f(0.0f, 0.0f, -0.3f), PhVector3f::Zero());
  EXPECT_NEAR(cam->nearPlane(), 0.003f, 1e-6f);
}

// Going to an axis view and back used to restore the near plane saved on the
// way in. Nothing needs saving: it is derived, so it should come back from the
// distance the camera is at now rather than the one it left.
TEST(PhCameraControllerComponent3dTest,
     ReturningFromAnAxisViewDerivesTheNearPlaneAfresh) {
  std::shared_ptr<PhCameraControllerComponent3d> ctrl;
  auto node = makeControlledCamera(ctrl);
  auto *cam = node->getComponent<PhCameraComponent3d>();
  ASSERT_NE(cam, nullptr);

  ctrl->setProjectionType(PhCameraComponent3d::ProjectionType::Orthographic);
  // Move in close while orthographic, which has no near plane of its own.
  node->transform().setPosition(PhVector3f(0.0f, 0.0f, -0.4f));
  ctrl->setTarget(PhVector3f::Zero());

  ctrl->setProjectionType(PhCameraComponent3d::ProjectionType::Perspective);
  EXPECT_NEAR(cam->nearPlane(), 0.004f, 1e-6f)
      << "the near plane came back from where the camera used to be";
}

TEST(PhCameraControllerComponent3dTest, ViewPresetsKeepPivotAndDistance) {
  std::shared_ptr<PhCameraControllerComponent3d> ctrl;
  auto node = makeControlledCamera(ctrl);

  struct Case {
    PhCameraControllerComponent3d::ViewPreset preset;
    PhVector3f expectedPosition;
  };
  const Case cases[] = {
      {PhCameraControllerComponent3d::ViewPreset::Front, {0, 0, -5}},
      {PhCameraControllerComponent3d::ViewPreset::Back, {0, 0, 5}},
      {PhCameraControllerComponent3d::ViewPreset::Right, {5, 0, 0}},
      {PhCameraControllerComponent3d::ViewPreset::Left, {-5, 0, 0}},
      {PhCameraControllerComponent3d::ViewPreset::Top, {0, 5, 0}},
      {PhCameraControllerComponent3d::ViewPreset::Bottom, {0, -5, 0}},
  };
  for (const auto &c : cases) {
    ctrl->setViewPreset(c.preset);
    const PhVector3f pos = node->transform().position();
    EXPECT_TRUE(pos.isApprox(c.expectedPosition, 1e-4f))
        << "got " << pos.x() << "," << pos.y() << "," << pos.z();
    // Whatever the vantage, the camera keeps looking at the pivot.
    const PhVector3f forward = node->transform().forward().normalized();
    const PhVector3f toPivot = (ctrl->target() - pos).normalized();
    EXPECT_TRUE(forward.isApprox(toPivot, 1e-4f));
  }
}

TEST(PhCameraControllerComponent3dTest,
     OrthographicExtentsFollowOrbitDistance) {
  std::shared_ptr<PhCameraControllerComponent3d> ctrl;
  auto node = makeControlledCamera(ctrl);
  auto *cam = node->getComponent<PhCameraComponent3d>();

  ctrl->setProjectionType(PhCameraComponent3d::ProjectionType::Orthographic);
  EXPECT_EQ(cam->projectionType(),
            PhCameraComponent3d::ProjectionType::Orthographic);

  // Extents match what the perspective camera frames at the pivot, so the
  // toggle preserves the framing.
  const float expectedHalfHeight =
      5.0f * std::tan(60.0f * (std::numbers::pi_v<float> / 360.0f));
  EXPECT_NEAR(cam->projectionMatrix()(1, 1), 1.0f / expectedHalfHeight, 1e-4f);
  EXPECT_NEAR(cam->projectionMatrix()(0, 0),
              1.0f / (expectedHalfHeight * 16.0f / 9.0f), 1e-4f);

  // Dollying in halves the distance, so it halves the extents: zoom works in
  // orthographic even though the projection has no perspective divide.
  node->transform().setPosition(PhVector3f(0.0f, 0.0f, -2.5f));
  ctrl->setViewPreset(PhCameraControllerComponent3d::ViewPreset::Front);
  EXPECT_NEAR(cam->projectionMatrix()(1, 1), 2.0f / expectedHalfHeight, 1e-4f);
}

TEST(PhCameraControllerComponent3dTest, RestoresNearPlaneLeavingOrthographic) {
  std::shared_ptr<PhCameraControllerComponent3d> ctrl;
  auto node = makeControlledCamera(ctrl);
  auto *cam = node->getComponent<PhCameraComponent3d>();
  const float perspectiveNear = cam->nearPlane();

  // Orthographic borrows the near plane to extend behind the camera...
  ctrl->setProjectionType(PhCameraComponent3d::ProjectionType::Orthographic);
  EXPECT_LT(cam->nearPlane(), 0.0f);

  // ...and toggling back must not leave the perspective frustum inverted.
  ctrl->toggleProjectionType();
  EXPECT_EQ(cam->projectionType(),
            PhCameraComponent3d::ProjectionType::Perspective);
  EXPECT_FLOAT_EQ(cam->nearPlane(), perspectiveNear);
}

// The hand tool is a grab: whatever sat under the cursor at the pivot's depth
// has to stay under it, so a pixel of drag is exactly a pixel of travel there.
TEST(PhCameraControllerComponent3dTest, PanningCarriesThePivotWithTheCursor) {
  std::shared_ptr<PhCameraControllerComponent3d> ctrl;
  auto node = makeControlledCamera(ctrl);
  ctrl->onEvent(PhViewportResizeEvent{.width = 1600, .height = 900});

  const PhVector3f startPos = node->transform().position();
  const PhQuaternionf startRot = node->transform().rotation();
  const PhVector3f right = startRot * PhVector3f(1, 0, 0);
  const PhVector3f up = startRot * PhVector3f(0, 1, 0);
  // What one pixel covers 5 units away through a 60 degree lens 900 px tall.
  const float worldPerPixel =
      2.0f * 5.0f * std::tan(60.0f * (std::numbers::pi_v<float> / 360.0f)) /
      900.0f;

  ctrl->beginGesture();
  ctrl->panBy(120.0f, -45.0f);

  // Dragging right and up slides the camera left and down by the same
  // on-screen amount, and takes the pivot along: nothing turns.
  const PhVector3f moved = node->transform().position() - startPos;
  EXPECT_NEAR(moved.dot(right), -120.0f * worldPerPixel, 1e-4f);
  EXPECT_NEAR(moved.dot(up), -45.0f * worldPerPixel, 1e-4f);
  EXPECT_TRUE((ctrl->target() - PhVector3f::Zero()).isApprox(moved, 1e-4f));
  EXPECT_TRUE(node->transform().rotation().isApprox(startRot, 1e-5f));

  // Each call is measured from the gesture's start, not from the last call:
  // coming back to the press point comes back to the starting pose.
  ctrl->panBy(0.0f, 0.0f);
  EXPECT_TRUE(node->transform().position().isApprox(startPos, 1e-5f));
}

TEST(PhCameraControllerComponent3dTest, DraggingUpZoomsInAndDownZoomsOut) {
  std::shared_ptr<PhCameraControllerComponent3d> ctrl;
  auto node = makeControlledCamera(ctrl);
  const auto distance = [&] {
    return (node->transform().position() - ctrl->target()).norm();
  };

  ctrl->beginGesture();
  ctrl->zoomBy(-100.0f);
  const float closer = distance();
  EXPECT_LT(closer, 5.0f);
  // The pivot and the direction to it are what a dolly leaves alone.
  EXPECT_TRUE(ctrl->target().isApprox(PhVector3f::Zero(), 1e-6f));
  EXPECT_NEAR(node->transform().position().x(), 0.0f, 1e-5f);
  EXPECT_NEAR(node->transform().position().y(), 0.0f, 1e-5f);

  // The same drag the other way undoes it exactly: equal drags are equal
  // ratios, and both are measured from where the gesture began.
  ctrl->zoomBy(100.0f);
  EXPECT_NEAR(distance() * closer, 25.0f, 1e-3f);
  ctrl->zoomBy(0.0f);
  EXPECT_NEAR(distance(), 5.0f, 1e-5f);
}

// An orthographic view has no perspective divide, so a dolly only shows if the
// extents follow it. Dragging has to zoom there too.
TEST(PhCameraControllerComponent3dTest, DragZoomScalesAnOrthographicView) {
  std::shared_ptr<PhCameraControllerComponent3d> ctrl;
  auto node = makeControlledCamera(ctrl);
  auto *cam = node->getComponent<PhCameraComponent3d>();
  ctrl->setProjectionType(PhCameraComponent3d::ProjectionType::Orthographic);
  const float before = cam->projectionMatrix()(1, 1);

  ctrl->beginGesture();
  ctrl->zoomBy(-100.0f);
  EXPECT_GT(cam->projectionMatrix()(1, 1), before);
}

// A pinch or a two-finger scroll moves the view wherever in it the pointer is:
// over the axis gizmo and the buttons too, where the view itself is not
// hovered.
TEST(PhCameraControllerComponent3dTest, GesturesNeedNoHover) {
  std::shared_ptr<PhCameraControllerComponent3d> ctrl;
  auto node = makeControlledCamera(ctrl);

  PhMouseScrollEvent pinch;
  pinch.gesture = PhMouseScrollEvent::Gesture::Zoom;
  pinch.dy = 0.1f;
  EXPECT_TRUE(ctrl->onEvent(pinch));
  EXPECT_LT((node->transform().position() - ctrl->target()).norm(), 5.0f);

  // The pointer leaving the view takes nothing from the gestures after it.
  ctrl->resetDrag();
  const PhQuaternionf before = node->transform().rotation();
  PhMouseScrollEvent scroll;
  scroll.source = PhMouseScrollEvent::Source::Touchpad;
  scroll.dx = 40.0f;
  EXPECT_TRUE(ctrl->onEvent(scroll));
  EXPECT_FALSE(node->transform().rotation().isApprox(before, 1e-3f));
}

TEST(PhCameraControllerComponent3dTest, AResetDragIsOverWithoutARelease) {
  std::shared_ptr<PhCameraControllerComponent3d> ctrl;
  auto node = makeControlledCamera(ctrl);

  ctrl->onEvent(PhMouseButtonEvent{.button = PhMouseButtonEvent::Button::Middle,
                                   .action = PhMouseButtonEvent::Action::Press,
                                   .x = 100.0f,
                                   .y = 100.0f});
  EXPECT_TRUE(ctrl->onEvent(PhMouseMoveEvent{140.0f, 100.0f, 0.0f, 0.0f}));

  ctrl->resetDrag();
  const PhQuaternionf left = node->transform().rotation();
  EXPECT_FALSE(ctrl->onEvent(PhMouseMoveEvent{300.0f, 100.0f, 0.0f, 0.0f}));
  EXPECT_TRUE(node->transform().rotation().isApprox(left, 1e-6f));
}

TEST(PhProjectorComponent3dTest, DerivesAspectRatioFromResolution) {
  PhProjectorComponent3d projector;

  EXPECT_EQ(projector.resolution(), PhVector2i(1920, 1080));
  EXPECT_FLOAT_EQ(projector.aspectRatio(), 16.0f / 9.0f);

  projector.setResolution({1920, 1200});
  EXPECT_FLOAT_EQ(projector.aspectRatio(), 16.0f / 10.0f);

  const PhMatrix4f projection = projector.projectionMatrix();
  const float tanHalfFov =
      std::tan(projector.fieldOfView() * (std::numbers::pi_v<float> / 360.0f));
  EXPECT_NEAR(projection(0, 0), 1.0f / ((16.0f / 10.0f) * tanHalfFov), 1e-5f);

  projector.setResolution({0, 0});
  EXPECT_EQ(projector.resolution(), PhVector2i(1, 1));
  EXPECT_FLOAT_EQ(projector.aspectRatio(), 1.0f);
}

TEST(PhProjectorComponent3dTest, StoresProjectionMaskControls) {
  PhProjectorComponent3d projector;

  projector.setFadeStartAngle(60.0f);
  projector.setFadeEndAngle(80.0f);
  projector.setOcclusionBias(0.005f);

  EXPECT_FLOAT_EQ(projector.fadeStartAngle(), 60.0f);
  EXPECT_FLOAT_EQ(projector.fadeEndAngle(), 80.0f);
  EXPECT_FLOAT_EQ(projector.occlusionBias(), 0.005f);
}

TEST(PhScene3dTest, PickNodeSelectsCameraVisualization) {
  PhScene3d scene;

  PhNode3d viewNode("ViewCamera");
  viewNode.transform().setPosition({0.0f, 0.0f, -5.0f});
  viewNode.transform().lookAt({0.0f, 0.0f, 0.0f});
  auto viewCamera = std::make_shared<PhCameraComponent3d>();
  viewCamera->setResolution({640, 480});
  viewCamera->setPerspective(60.0f, 0.1f, 100.0f);
  viewNode.addComponent(viewCamera);

  auto cameraNodeOwned = std::make_unique<PhNode3d>("Camera");
  auto *cameraNode = cameraNodeOwned.get();
  cameraNode->addComponent(std::make_shared<PhCameraComponent3d>());
  scene.rootNode()->addChild(std::move(cameraNodeOwned));

  EXPECT_EQ(scene.pickNode(400.0f, 300.0f, *viewCamera, 800, 600), cameraNode);
}

namespace {

// A view from z = -5 towards the origin, 800x600: one unit at the origin is
// about 104 pixels, and +y is up on screen.
struct MarqueeFixture {
  PhScene3d scene;
  PhNode3d viewNode{"ViewCamera"};
  std::shared_ptr<PhCameraComponent3d> view =
      std::make_shared<PhCameraComponent3d>();
  PhNode3d *upper = nullptr;
  PhNode3d *lower = nullptr;
  PhNode3d *behind = nullptr;
  PhNode3d *light = nullptr;

  MarqueeFixture() {
    viewNode.transform().setPosition({0.0f, 0.0f, -5.0f});
    viewNode.transform().lookAt({0.0f, 0.0f, 0.0f});
    view->setResolution({640, 480});
    view->setPerspective(60.0f, 0.1f, 100.0f);
    viewNode.addComponent(view);
    upper = addBox("Upper", {0.0f, 1.5f, 0.0f});
    lower = addBox("Lower", {0.0f, -1.5f, 0.0f});
    behind = addBox("Behind", {0.0f, 0.0f, -8.0f});
    light = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Light"));
    light->transform().setPosition({2.0f, 0.0f, 0.0f});
    light->addComponent(std::make_shared<PhLightComponent3d>());
  }

  PhNode3d *addBox(const char *name, const PhVector3f &position) {
    auto box = std::make_shared<PhBoxMesh3dResource>();
    box->load();
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(box));
    auto nodeOwned = std::make_unique<PhNode3d>(name);
    auto *node = nodeOwned.get();
    node->transform().setPosition(position);
    node->addComponent(mesh);
    scene.rootNode()->addChild(std::move(nodeOwned));
    return node;
  }

  std::vector<PhNode3d *> pick(float x0, float y0, float x1, float y1) {
    return scene.pickNodesInRect({x0, y0}, {x1, y1}, *view, 800, 600);
  }
};

} // namespace

TEST(PhScene3dTest, AMarqueeTakesWhatItTouches) {
  MarqueeFixture f;
  // The upper box spans roughly y 96..196 on screen; the corner just reaches.
  EXPECT_EQ(f.pick(0.0f, 0.0f, 800.0f, 120.0f),
            (std::vector<PhNode3d *>{f.upper}));
  // Either way round: the corners may be dragged out in any direction.
  EXPECT_EQ(f.pick(800.0f, 600.0f, 0.0f, 480.0f),
            (std::vector<PhNode3d *>{f.lower}));
  // The light is taken by its marker, at its origin.
  EXPECT_EQ(f.pick(0.0f, 290.0f, 800.0f, 310.0f),
            (std::vector<PhNode3d *>{f.light}));
  EXPECT_TRUE(f.pick(390.0f, 250.0f, 410.0f, 260.0f).empty());
}

TEST(PhScene3dTest, AMarqueeNeverTakesWhatIsBehindTheCamera) {
  MarqueeFixture f;
  const auto all = f.pick(0.0f, 0.0f, 800.0f, 600.0f);
  EXPECT_EQ(all, (std::vector<PhNode3d *>{f.upper, f.lower, f.light}));
}

TEST(PhScene3dTest, AMarqueeTakesAMeshCutByTheCameraPlane) {
  MarqueeFixture f;
  // Long enough to reach from in front of the camera to behind it.
  auto *slab = f.addBox("Slab", {0.0f, -2.0f, -5.0f});
  auto box = std::make_shared<PhBoxMesh3dResource>();
  box->setSize({1.0f, 0.2f, 8.0f});
  box->load();
  slab->getComponent<PhMeshComponent3d>()->setMesh(
      PhRef<PhMesh3dResource>(box));
  const auto hits = f.pick(0.0f, 560.0f, 800.0f, 600.0f);
  EXPECT_NE(std::find(hits.begin(), hits.end(), slab), hits.end());
}

TEST(PhScene3dTest, AMarqueeRespectsNotSelectable) {
  MarqueeFixture f;
  f.upper->setFlag(PhNodeFlag::NotSelectable);
  EXPECT_TRUE(
      f.scene
          .pickNodesInRect({0.0f, 0.0f}, {800.0f, 120.0f}, *f.view, 800, 600,
                           static_cast<uint32_t>(PhNodeFlag::NotSelectable))
          .empty());
}

TEST(PhScene3dTest, APlacementLandsOnTheSurfaceUnderTheCursor) {
  MarqueeFixture f;
  // The upper box's middle on screen: the ray meets its front face.
  const PhVector3f p =
      f.scene.placementPoint(400.0f, 144.0f, *f.view, 800, 600, 10.0f);
  EXPECT_NEAR(p.z(), -0.5f, 1e-3f);
  EXPECT_NEAR(p.x(), 0.0f, 1e-3f);
  EXPECT_GT(p.y(), 1.0f);
  EXPECT_LT(p.y(), 2.0f);
}

TEST(PhScene3dTest, APlacementIgnoresMarkersAndTheNotSelectable) {
  MarqueeFixture f;
  f.upper->setFlag(PhNodeFlag::NotSelectable);
  // Through the upper box, which may not be aimed at, and level: nothing is
  // under the cursor and the ground is never reached, so it goes out along
  // the ray as far as it was told.
  const PhVector3f p =
      f.scene.placementPoint(400.0f, 300.0f, *f.view, 800, 600, 10.0f,
                             static_cast<uint32_t>(PhNodeFlag::NotSelectable));
  EXPECT_NEAR(p.x(), 0.0f, 1e-3f);
  EXPECT_NEAR(p.y(), 0.0f, 1e-3f);
  EXPECT_NEAR(p.z(), 5.1f, 1e-2f) << "10 from the near plane at z = -4.9";
}

TEST(PhScene3dTest, APlacementSkipsAnExcludedSubtree) {
  MarqueeFixture f;
  // The upper box moved under an unselectable parent: what is being placed
  // (a drop preview) is never a surface for itself.
  auto previewOwned = std::make_unique<PhNode3d>("Preview");
  auto *preview = previewOwned.get();
  preview->setFlag(PhNodeFlag::NotSelectable);
  f.upper->moveTo(*preview);
  f.scene.rootNode()->addChild(std::move(previewOwned));
  const PhVector3f p =
      f.scene.placementPoint(400.0f, 144.0f, *f.view, 800, 600, 10.0f,
                             static_cast<uint32_t>(PhNodeFlag::NotSelectable));
  EXPECT_GT(p.z(), 0.0f) << "went past the box, not onto it";
}

TEST(PhScene3dTest, APlacementOffEverySurfaceLandsOnTheGround) {
  PhScene3d scene;
  PhNode3d viewNode("ViewCamera");
  viewNode.transform().setPosition({0.0f, 5.0f, -5.0f});
  viewNode.transform().lookAt({0.0f, 0.0f, 0.0f});
  auto view = std::make_shared<PhCameraComponent3d>();
  view->setResolution({640, 480});
  view->setPerspective(60.0f, 0.1f, 100.0f);
  viewNode.addComponent(view);

  const PhVector3f p =
      scene.placementPoint(400.0f, 300.0f, *view, 800, 600, 1.0f);
  // Straight at the origin, on the ground.
  EXPECT_LT(p.norm(), 1e-3f) << p.x() << ", " << p.y() << ", " << p.z();
}

namespace {

PhVector2f toScreen(const PhCameraComponent3d &camera,
                    const PhVector3f &world) {
  const auto clip = camera.viewProjectionMatrix() *
                    PhVector4f(world.x(), world.y(), world.z(), 1.0f);
  return {(clip(0) / clip(3) * 0.5f + 0.5f) * 800.0f,
          (0.5f - clip(1) / clip(3) * 0.5f) * 600.0f};
}

// Press the X handle `along` pixels from the pivot (the arrow runs one way or
// the other across the screen) and drag it `further` on. Says which way it ran.
float dragXHandle(PhTransformGizmoComponent3d &gizmo,
                  const PhCameraComponent3d &camera, float along,
                  float further) {
  const PhVector2f pivot = toScreen(camera, gizmo.pivot());
  auto press = [&](float side) {
    return gizmo.onEvent(PhMouseButtonEvent{
        PhMouseButtonEvent::Button::Left, PhMouseButtonEvent::Action::Press,
        pivot.x() + side * along, pivot.y(), PhModNone});
  };
  float side = 1.0f;
  if (!press(side)) {
    side = -1.0f;
    if (!press(side))
      return 0.0f;
  }
  gizmo.onEvent(PhMouseMoveEvent{.x = pivot.x() + side * (along + further),
                                 .y = pivot.y(),
                                 .dx = 0.0f,
                                 .dy = 0.0f});
  return side;
}

} // namespace

TEST(PhTransformGizmoComponent3dTest, ADragMovesTheWholeSelection) {
  MarqueeFixture f;
  auto *lead = f.addBox("Lead", {0.0f, 0.0f, 0.0f});
  auto childOwned = std::make_unique<PhNode3d>("Child");
  auto *child = childOwned.get();
  child->transform().setPosition({0.0f, 0.5f, 0.0f});
  lead->addChild(std::move(childOwned));
  auto gizmo = std::make_shared<PhTransformGizmoComponent3d>();
  lead->addComponent(gizmo);
  gizmo->setView(f.view.get(), 800, 600);
  gizmo->setSelection({lead->id(), f.upper->id(), f.lower->id(), child->id()});

  ASSERT_NE(dragXHandle(*gizmo, *f.view, 40.0f, 40.0f), 0.0f);
  const float moved = lead->transform().position().x();
  EXPECT_GT(std::abs(moved), 0.1f);
  EXPECT_NEAR(f.upper->transform().position().x(), moved, 1e-4f);
  EXPECT_NEAR(f.lower->transform().position().x(), moved, 1e-4f);
  EXPECT_NEAR(f.upper->transform().position().y(), 1.5f, 1e-4f);
  // Carried by its parent, not moved a second time.
  EXPECT_NEAR(child->transform().position().x(), 0.0f, 1e-4f);
  EXPECT_NEAR(f.behind->transform().position().x(), 0.0f, 1e-4f);
}

// The handles stand at the middle of the selection, and a stretch is about it
// -- not about whichever node the gizmo happens to sit on.
TEST(PhTransformGizmoComponent3dTest, AStretchIsAboutTheMiddleOfTheSelection) {
  MarqueeFixture f;
  auto *left = f.addBox("Left", {-1.0f, 0.0f, 0.0f});
  auto *right = f.addBox("Right", {1.0f, 0.0f, 0.0f});
  auto gizmo = std::make_shared<PhTransformGizmoComponent3d>();
  left->addComponent(gizmo);
  gizmo->setView(f.view.get(), 800, 600);
  EXPECT_TRUE(gizmo->pivot().isApprox(PhVector3f(-1.0f, 0.0f, 0.0f)));

  gizmo->setSelection({left->id(), right->id()});
  EXPECT_TRUE(gizmo->pivot().isApprox(PhVector3f(0.0f, 0.0f, 0.0f)));

  gizmo->setMode(PhTransformGizmoMode::Scale);
  // The scale handle sits at nine tenths of the 90px arrow.
  ASSERT_NE(dragXHandle(*gizmo, *f.view, 81.0f, 60.0f), 0.0f);
  const float l = left->transform().position().x();
  const float r = right->transform().position().x();
  EXPECT_LT(l, -1.1f) << "pushed away from the middle";
  EXPECT_NEAR(l, -r, 1e-4f) << "symmetrically about it";
  EXPECT_GT(left->transform().scale().x(), 1.1f);
  EXPECT_NEAR(left->transform().scale().y(), 1.0f, 1e-4f);
}

namespace {

// Two quads side by side in the plane z = 0, facing the marquee fixture's
// view: the one at -x drawn with slot 0, the one at +x with slot 2.
std::shared_ptr<PhMesh3dResource> twoPartMesh() {
  using Vertex = PhMesh3d::Vertex;
  std::vector<Vertex> vertices;
  auto corner = [&](float x, float y) {
    Vertex v;
    v.position = {x, y, 0.0f};
    vertices.push_back(v);
  };
  for (const float x0 : {-2.0f, 0.5f}) {
    corner(x0, -0.5f);
    corner(x0 + 1.5f, -0.5f);
    corner(x0 + 1.5f, 0.5f);
    corner(x0, 0.5f);
  }
  // Each part's indices are relative to its own vertexOffset.
  const std::vector<uint32_t> indices = {0, 1, 2, 0, 2, 3, 0, 1, 2, 0, 2, 3};
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  mesh->addSubMesh({.firstIndex = 0,
                    .indexCount = 6,
                    .vertexOffset = 0,
                    .materialSlotIndex = 0});
  mesh->addSubMesh({.firstIndex = 6,
                    .indexCount = 6,
                    .vertexOffset = 4,
                    .materialSlotIndex = 2});
  auto resource = std::make_shared<PhMesh3dResource>(std::move(mesh));
  return resource;
}

} // namespace

TEST(PhScene3dTest, AMaterialLandsOnTheSlotOfThePartUnderTheCursor) {
  MarqueeFixture f;
  auto nodeOwned = std::make_unique<PhNode3d>("TwoPart");
  auto *node = nodeOwned.get();
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(twoPartMesh()));
  node->addComponent(mesh);
  node->addComponent(std::make_shared<PhMeshRendererComponent3d>());
  f.scene.rootNode()->addChild(std::move(nodeOwned));

  auto at = [&](const PhVector3f &world) {
    const PhVector2f p = toScreen(*f.view, world);
    return f.scene.pickMaterialSlot(p.x(), p.y(), *f.view, 800, 600);
  };
  const auto left = at({-1.25f, 0.0f, 0.0f});
  EXPECT_EQ(left.node, node);
  EXPECT_EQ(left.slot, 0u);
  const auto right = at({1.25f, 0.0f, 0.0f});
  EXPECT_EQ(right.node, node);
  EXPECT_EQ(right.slot, 2u);
  // Between the parts there is nothing to put it on.
  EXPECT_EQ(at({0.0f, 0.0f, 0.0f}).node, nullptr);
}

TEST(PhScene3dTest, AMaterialNeedsARendererAndIsStoppedByWhatIsInFront) {
  MarqueeFixture f;
  // On the line of sight through the upper box, further back.
  auto *back = f.addBox("Back", {0.0f, 2.4f, 3.0f});
  back->addComponent(std::make_shared<PhMeshRendererComponent3d>());
  const PhVector2f p = toScreen(*f.view, {0.0f, 1.5f, 0.0f});
  auto pick = [&](uint32_t excludeFlags) {
    return f.scene
        .pickMaterialSlot(p.x(), p.y(), *f.view, 800, 600, excludeFlags)
        .node;
  };
  // The upper box has no renderer to take it, and hides the one behind.
  EXPECT_EQ(pick(0), nullptr);
  // Unselectable, it lets the drop through.
  f.upper->setFlag(PhNodeFlag::NotSelectable);
  EXPECT_EQ(pick(static_cast<uint32_t>(PhNodeFlag::NotSelectable)), back);
}

TEST(PhScene3dTest, CameraVisualizationPickingRespectsNotSelectable) {
  PhScene3d scene;

  PhNode3d viewNode("ViewCamera");
  viewNode.transform().setPosition({0.0f, 0.0f, -5.0f});
  viewNode.transform().lookAt({0.0f, 0.0f, 0.0f});
  auto viewCamera = std::make_shared<PhCameraComponent3d>();
  viewCamera->setResolution({640, 480});
  viewCamera->setPerspective(60.0f, 0.1f, 100.0f);
  viewNode.addComponent(viewCamera);

  auto cameraNodeOwned = std::make_unique<PhNode3d>("Camera");
  auto *cameraNode = cameraNodeOwned.get();
  cameraNode->setFlag(PhNodeFlag::NotSelectable);
  cameraNode->addComponent(std::make_shared<PhCameraComponent3d>());
  scene.rootNode()->addChild(std::move(cameraNodeOwned));

  EXPECT_EQ(scene.pickNode(400.0f, 300.0f, *viewCamera, 800, 600,
                           static_cast<uint32_t>(PhNodeFlag::NotSelectable)),
            nullptr);
}

TEST(PhScene3dTest, PickNodeSelectsProjectorVisualization) {
  PhScene3d scene;

  PhNode3d viewNode("ViewCamera");
  viewNode.transform().setPosition({0.0f, 0.0f, -5.0f});
  viewNode.transform().lookAt({0.0f, 0.0f, 0.0f});
  auto viewCamera = std::make_shared<PhCameraComponent3d>();
  viewCamera->setResolution({640, 480});
  viewCamera->setPerspective(60.0f, 0.1f, 100.0f);
  viewNode.addComponent(viewCamera);

  auto projectorNodeOwned = std::make_unique<PhNode3d>("Projector");
  auto *projectorNode = projectorNodeOwned.get();
  projectorNode->addComponent(std::make_shared<PhProjectorComponent3d>());
  scene.rootNode()->addChild(std::move(projectorNodeOwned));

  EXPECT_EQ(scene.pickNode(400.0f, 300.0f, *viewCamera, 800, 600),
            projectorNode);
}

TEST(PhScene3dTest, RuntimeCameraRejectsEditorOnlyCamera) {
  PhScene3d scene;

  auto runtimeNodeOwned = std::make_unique<PhNode3d>("RuntimeCamera");
  auto *runtimeNode = runtimeNodeOwned.get();
  auto runtimeCamera = std::make_shared<PhCameraComponent3d>();
  runtimeNode->addComponent(runtimeCamera);
  scene.rootNode()->addChild(std::move(runtimeNodeOwned));
  scene.setRuntimeCamera(runtimeCamera.get());
  EXPECT_EQ(scene.runtimeCamera(), runtimeCamera.get());

  auto editorNodeOwned = std::make_unique<PhNode3d>("EditorCamera");
  auto *editorNode = editorNodeOwned.get();
  editorNode->setFlag(PhNodeFlag::EditorOnly);
  auto editorCamera = std::make_shared<PhCameraComponent3d>();
  editorCamera->setFlag(PhComponentFlag::EditorOnly);
  editorNode->addComponent(editorCamera);
  scene.rootNode()->addChild(std::move(editorNodeOwned));

  scene.setRuntimeCamera(editorCamera.get());
  EXPECT_EQ(scene.runtimeCamera(), runtimeCamera.get());

  scene.setRuntimeCamera(nullptr);
  scene.setRuntimeCamera(editorCamera.get());
  EXPECT_EQ(scene.runtimeCamera(), nullptr);
}

TEST(PhScene3dTest, SceneObjectDirectoryListsEditableProperties) {
  PhScene3d scene;
  auto nodeOwned = std::make_unique<PhNode3d>("DirectoryNode");
  auto *node = nodeOwned.get();
  node->setActive(false);
  node->setTag("enemy");
  auto visibleComponent = std::make_shared<PhCameraComponent3d>();
  visibleComponent->setEnabled(false);
  node->addComponent(visibleComponent);
  // A second camera would be rejected (PhMeta::Unique); any other component
  // serves, the directory only distinguishes them by the EditorOnly flag.
  auto editorComponent = std::make_shared<PhProjectorComponent3d>();
  editorComponent->setFlag(PhComponentFlag::EditorOnly);
  node->addComponent(editorComponent);
  auto childOwned = std::make_unique<PhNode3d>("DirectoryChild");
  auto *child = childOwned.get();
  child->setFlag(PhNodeFlag::HiddenInHierarchy);
  node->addChild(std::move(childOwned));
  scene.rootNode()->addChild(std::move(nodeOwned));

  const auto directory = buildSceneObjectDirectory(scene);

  const PhSceneObjectDirectoryEntry *entry = nullptr;
  const PhSceneObjectDirectoryEntry *childEntry = nullptr;
  const PhSceneObjectDirectoryEntry *visibleComponentEntry = nullptr;
  const PhSceneObjectDirectoryEntry *editorComponentEntry = nullptr;
  for (const auto &candidate : directory.objects) {
    if (candidate.id == node->id())
      entry = &candidate;
    else if (candidate.id == child->id())
      childEntry = &candidate;
    else if (candidate.id == visibleComponent->id())
      visibleComponentEntry = &candidate;
    else if (candidate.id == editorComponent->id())
      editorComponentEntry = &candidate;
  }

  EXPECT_EQ(directory.rootObjectId, scene.rootNode()->id());
  EXPECT_EQ(directory.rootObjectKind, PhSceneObjectKind::Node);

  ASSERT_NE(entry, nullptr);
  EXPECT_EQ(directory.findObject(node->id()), entry);
  EXPECT_EQ(directory.findObject("missing"), nullptr);
  EXPECT_EQ(entry->name, "DirectoryNode");
  EXPECT_EQ(entry->objectKind, PhSceneObjectKind::Node);
  EXPECT_EQ(entry->typeName, "Node3d");
  EXPECT_EQ(entry->parentId, scene.rootNode()->id());
  EXPECT_EQ(entry->siblingIndex, 0);
  EXPECT_FALSE(entry->active);
  EXPECT_EQ(entry->tag, "enemy");
  EXPECT_FALSE(entry->propertyValues.at("active").toBool());
  EXPECT_EQ(entry->propertyValues.at("tag").toString(), "enemy");
  EXPECT_FALSE(entry->hiddenInHierarchy);
  EXPECT_NE(std::find(entry->editableProperties.begin(),
                      entry->editableProperties.end(), "active"),
            entry->editableProperties.end());
  EXPECT_EQ(std::find(entry->editableProperties.begin(),
                      entry->editableProperties.end(), "childCount"),
            entry->editableProperties.end());

  ASSERT_NE(childEntry, nullptr);
  EXPECT_EQ(childEntry->parentId, node->id());
  EXPECT_EQ(childEntry->siblingIndex, 0);
  EXPECT_TRUE(childEntry->hiddenInHierarchy);

  ASSERT_NE(visibleComponentEntry, nullptr);
  EXPECT_EQ(visibleComponentEntry->objectKind, PhSceneObjectKind::Component);
  EXPECT_EQ(visibleComponentEntry->parentId, node->id());
  EXPECT_EQ(visibleComponentEntry->siblingIndex, 0);
  EXPECT_FALSE(visibleComponentEntry->active);
  EXPECT_FALSE(visibleComponentEntry->hiddenInHierarchy);

  ASSERT_NE(editorComponentEntry, nullptr);
  EXPECT_EQ(editorComponentEntry->objectKind, PhSceneObjectKind::Component);
  EXPECT_EQ(editorComponentEntry->parentId, node->id());
  EXPECT_EQ(editorComponentEntry->siblingIndex, 1);
  EXPECT_TRUE(editorComponentEntry->active);
  EXPECT_TRUE(editorComponentEntry->hiddenInHierarchy);

  const auto rootChildren =
      directory.childObjects(scene.rootNode()->id(), PhSceneObjectKind::Node);
  ASSERT_EQ(rootChildren.size(), 1u);
  EXPECT_EQ(rootChildren.front(), entry);
  EXPECT_TRUE(
      directory.childObjects(node->id(), PhSceneObjectKind::Node).empty());
  const auto allNodeChildren =
      directory.childObjects(node->id(), PhSceneObjectKind::Node, true);
  ASSERT_EQ(allNodeChildren.size(), 1u);
  EXPECT_EQ(allNodeChildren.front(), childEntry);

  const auto visibleComponents =
      directory.childObjects(node->id(), PhSceneObjectKind::Component);
  ASSERT_EQ(visibleComponents.size(), 1u);
  EXPECT_EQ(visibleComponents.front(), visibleComponentEntry);
  const auto allComponents =
      directory.childObjects(node->id(), PhSceneObjectKind::Component, true);
  ASSERT_EQ(allComponents.size(), 2u);
  EXPECT_EQ(allComponents[0], visibleComponentEntry);
  EXPECT_EQ(allComponents[1], editorComponentEntry);
}

TEST(PhScene3dTest, SceneObjectDirectoryListsResourceReferences) {
  auto scene = std::make_shared<PhScene3d>();
  auto nodeOwned = std::make_unique<PhNode3d>("ResourceNode");
  auto *node = nodeOwned.get();
  auto meshComp = std::make_shared<PhMeshComponent3d>();
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  auto projector = std::make_shared<PhProjectorComponent3d>();
  auto mesh = std::make_shared<PhMesh3dResource>();
  auto materialA = std::make_shared<PhUnlitMaterial3dResource>();
  auto materialB = std::make_shared<PhUnlitMaterial3dResource>();
  auto texture = std::make_shared<PhImageTextureResource>();
  mesh->setName("Mesh Resource");
  mesh->setId("mesh-resource");
  materialA->setName("Material A");
  materialA->setId("material-a");
  materialB->setId("material-b");
  texture->setName("Projector Texture");
  texture->setId("projector-texture");
  meshComp->setMesh(PhRef<PhMesh3dResource>(mesh));
  renderer->setMaterials({materialA, materialA, nullptr, materialB});
  projector->setTexture(PhRef<PhTextureResource>(texture));
  node->addComponent(meshComp);
  node->addComponent(renderer);
  node->addComponent(projector);
  scene->rootNode()->addChild(std::move(nodeOwned));

  const auto directory = buildSceneObjectDirectory(*scene);
  const auto *meshEntry = directory.findObject(meshComp->id());
  const auto *entry = directory.findObject(renderer->id());
  const auto *projectorEntry = directory.findObject(projector->id());

  // Geometry reference lives on the mesh component; materials on the renderer.
  ASSERT_NE(meshEntry, nullptr);
  ASSERT_EQ(meshEntry->resourceReferences.size(), 1u);
  EXPECT_EQ(meshEntry->resourceReferences[0].propertyName, "mesh");
  EXPECT_EQ(meshEntry->resourceReferences[0].resourceId, "mesh-resource");
  EXPECT_EQ(meshEntry->resourceReferences[0].resourceName, "Mesh Resource");

  ASSERT_NE(entry, nullptr);
  ASSERT_EQ(entry->resourceReferences.size(), 3u);

  const auto hasRef = [&](const std::string &property, int index,
                          const std::string &id, const std::string &name) {
    return std::any_of(
        entry->resourceReferences.begin(), entry->resourceReferences.end(),
        [&](const PhSceneResourceReference &ref) {
          return ref.propertyName == property && ref.elementIndex == index &&
                 ref.resourceId == id && ref.resourceName == name;
        });
  };

  EXPECT_TRUE(hasRef("materials", 0, "material-a", "Material A"));
  EXPECT_TRUE(hasRef("materials", 1, "material-a", "Material A"));
  EXPECT_TRUE(hasRef("materials", 3, "material-b", "material-b"));

  ASSERT_NE(projectorEntry, nullptr);
  ASSERT_EQ(projectorEntry->resourceReferences.size(), 1u);
  EXPECT_EQ(projectorEntry->resourceReferences[0].propertyName, "texture");
  EXPECT_EQ(projectorEntry->resourceReferences[0].resourceId,
            "projector-texture");
  EXPECT_EQ(projectorEntry->resourceReferences[0].resourceName,
            "Projector Texture");

  PhSceneRuntime runtime(scene);
  const auto runtimeDirectory = runtime.latestObjectDirectory();
  ASSERT_NE(runtimeDirectory, nullptr);
  const auto *runtimeEntry = runtimeDirectory->findObject(renderer->id());
  ASSERT_NE(runtimeEntry, nullptr);
  EXPECT_EQ(runtimeEntry->resourceReferences.size(), 3u);
  const auto *runtimeProjectorEntry =
      runtimeDirectory->findObject(projector->id());
  ASSERT_NE(runtimeProjectorEntry, nullptr);
  ASSERT_EQ(runtimeProjectorEntry->resourceReferences.size(), 1u);
}

namespace {
// By what it holds and not by where: a vector is held in an object of its own.
bool isSameValue(const PhVariant &a, const PhVariant &b) {
  if (a.typeIndex() != b.typeIndex())
    return false;
  if (const auto vector = a.getAs<PhVector3f>())
    return vector->isApprox(*b.getAs<PhVector3f>());
  if (const auto turn = a.getAs<PhQuaternionf>())
    return turn->isApprox(*b.getAs<PhQuaternionf>());
  return a.isObjectRef() || a.isRawRef() || a.toString() == b.toString();
}

// What two directories say that differs, or nothing: every object, by all that
// is read of it.
std::string differenceBetween(const PhSceneObjectDirectory &one,
                              const PhSceneObjectDirectory &other) {
  if (one.objects.size() != other.objects.size())
    return "count";
  for (size_t i = 0; i < one.objects.size(); ++i) {
    const auto &a = one.objects[i];
    const auto &b = other.objects[i];
    if (a.id != b.id || a.parentId != b.parentId || a.name != b.name ||
        a.typeName != b.typeName || a.tag != b.tag ||
        a.siblingIndex != b.siblingIndex || a.active != b.active ||
        a.hiddenInHierarchy != b.hiddenInHierarchy || a.ofModel != b.ofModel ||
        a.locked != b.locked || a.lockedInHierarchy != b.lockedInHierarchy ||
        a.transformLocked != b.transformLocked ||
        a.scriptClass != b.scriptClass ||
        a.expressions.size() != b.expressions.size() ||
        a.propertyValues.size() != b.propertyValues.size() ||
        a.resourceReferences.size() != b.resourceReferences.size())
      return a.name + " (" + a.typeName + ")";
    for (const auto &[name, value] : a.propertyValues) {
      const auto found = b.propertyValues.find(name);
      if (found == b.propertyValues.end())
        return a.name + "." + name;
      if (!isSameValue(value, found->second))
        return a.name + "." + name;
    }
    for (size_t at = 0; at < a.resourceReferences.size(); ++at)
      if (a.resourceReferences[at].resourceId !=
              b.resourceReferences[at].resourceId ||
          a.resourceReferences[at].resourceName !=
              b.resourceReferences[at].resourceName)
        return a.name + " refers";
    if (one.findObject(a.id) != &a || other.findObject(b.id) != &b)
      return a.name + " is not found";
  }
  for (const auto &entry : one.objects) {
    const auto here = one.childObjects(entry.id, PhSceneObjectKind::Node, true);
    const auto there =
        other.childObjects(entry.id, PhSceneObjectKind::Node, true);
    if (!std::ranges::equal(here, there, {}, &PhSceneObjectDirectoryEntry::id,
                            &PhSceneObjectDirectoryEntry::id))
      return entry.name + "'s children";
  }
  return {};
}
} // namespace

// A describer that goes on from what it said before says what one that looks
// at everything does, whatever was changed in between, and keeps what was not.
TEST(PhScene3dTest, WhatIsDescribedAgainIsAsDescribedAnew) {
  auto scene = std::make_shared<PhScene3d>();
  const auto add = [](PhNode3d &to, const char *name) {
    return to.addChild(std::make_unique<PhNode3d>(name));
  };
  auto *first = add(*scene->rootNode(), "First");
  auto *second = add(*scene->rootNode(), "Second");
  auto *below = add(*first, "Below");
  auto mesh = std::make_shared<PhMesh3dResource>();
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  auto meshComp = std::make_shared<PhMeshComponent3d>();
  meshComp->setMesh(PhRef<PhMesh3dResource>(mesh));
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  renderer->setMaterials({material});
  below->addComponent(meshComp);
  below->addComponent(renderer);

  PhSceneObjectDescriber describer;
  PhSceneObjectDirectory before = describer.describe(*scene);
  const auto isKept = [&](const PhSceneObjectDirectory &now,
                          const PhObject &object) {
    return before.findObject(object.id()) == now.findObject(object.id());
  };
  const auto change = [&](const char *what, const std::function<void()> &how,
                          std::vector<const PhObject *> kept = {}) {
    SCOPED_TRACE(what);
    how();
    PhSceneObjectDirectory now = describer.describe(*scene);
    EXPECT_EQ(differenceBetween(now, buildSceneObjectDirectory(*scene)), "");
    for (const PhObject *object : kept)
      EXPECT_TRUE(isKept(now, *object)) << object->name();
    before = std::move(now);
  };

  change("nothing", [] {}, {first, second, below, meshComp.get()});
  change("moved", [&] { first->transform().setPosition({1, 2, 3}); },
         {second, below, meshComp.get(), renderer.get()});
  EXPECT_FLOAT_EQ(before.findObject(first->id())
                      ->propertyValues.at("position")
                      .getAs<PhVector3f>()
                      ->y(),
                  2.0f);
  change("moved by a copy",
         [&] { first->transform() = PhTransformf(PhVector3f(4, 5, 6)); });
  EXPECT_FLOAT_EQ(before.findObject(first->id())
                      ->propertyValues.at("position")
                      .getAs<PhVector3f>()
                      ->y(),
                  5.0f);
  change("renamed", [&] { below->setName("Renamed"); });
  change("switched off above", [&] { first->setActive(false); }, {second});
  EXPECT_FALSE(before.findObject(below->id())
                   ->propertyValues.at("activeInHierarchy")
                   .toBool());
  change("and on", [&] { first->setActive(true); });
  change("a component off", [&] { renderer->setEnabled(false); },
         {first, second, meshComp.get()});
  change("two at once", [&] {
    renderer->setEnabled(true);
    second->transform().setPosition({7, 8, 9});
    second->setName("Moved");
  });
  change("another id", [&] { first->setId(first->id() + "-new"); }, {second});
  EXPECT_EQ(before.findObject(below->id())->parentId, first->id());
  change("locked above", [&] { first->setLocked(true); }, {second});
  EXPECT_TRUE(before.findObject(renderer->id())->lockedInHierarchy);
  change("a resource renamed", [&] { material->setName("Leaves"); },
         {meshComp.get(), first});
  EXPECT_EQ(before.findObject(renderer->id())
                ->resourceReferences.front()
                .resourceName,
            "Leaves");
  change("another resource",
         [&] { meshComp->setMesh(PhRef<PhMesh3dResource>()); });
  change("hidden", [&] { below->setFlag(PhNodeFlag::HiddenInHierarchy); });
  change("a component hidden",
         [&] { renderer->setFlag(PhComponentFlag::Hidden); });
  change("one put before", [&] {
    scene->rootNode()->insertChild(std::make_unique<PhNode3d>("Zeroth"), 0);
  });
  EXPECT_EQ(before.findObject(first->id())->siblingIndex, 1);
  change("the order", [&] { second->moveTo(*scene->rootNode(), 0); });
  change("another parent", [&] { below->moveTo(*second, 0); });
  EXPECT_EQ(before.findObject(below->id())->parentId, second->id());
  change("the components' order",
         [&] { below->moveComponent(renderer.get(), 0); });
  change("one less", [&] { first->takeChildNode(below); });
  change("one less at the top",
         [&] { (void)scene->rootNode()->takeChildNode(first); });
  // Under the id one had that is gone, as an undo and a model read again do.
  const std::string id = second->id();
  change("another in its place", [&] {
    (void)scene->rootNode()->takeChildNode(second);
    auto again = std::make_unique<PhNode3d>("Second");
    again->setId(id);
    again->setTag("again");
    scene->rootNode()->addChild(std::move(again));
  });
  EXPECT_EQ(before.findObject(id)->tag, "again");
}

// What one component does to those updated after it counts at once, however far
// above them it does it.
TEST(PhScene3dTest, WhatIsSwitchedOffWhileUpdatedIsUpdatedNoMore) {
  struct Counting : PhComponent3d {
    int updates = 0;
    int contents = 0;
    std::function<void()> then;
    void onUpdate(double) override {
      ++updates;
      if (then)
        then();
    }
    void onUpdateContent() override {
      ++contents;
      if (then)
        then();
    }
  };
  PhScene3d scene;
  auto *top = scene.createNode("Top");
  auto *middle = top->createChild("Middle");
  auto first = std::make_shared<Counting>();
  auto second = std::make_shared<Counting>();
  auto below = std::make_shared<Counting>();
  middle->addComponent(first);
  middle->addComponent(second);
  middle->createChild("Below")->addComponent(below);
  scene.start();
  scene.update(0.1);
  scene.updateContent();
  EXPECT_EQ(below->updates, 1);
  EXPECT_EQ(below->contents, 1);

  first->then = [&] { top->setActive(false); };
  scene.update(0.1);
  EXPECT_EQ(first->updates, 2);
  EXPECT_EQ(below->updates, 1);
  top->setActive(true);
  scene.updateContent();
  EXPECT_EQ(first->contents, 2);
  EXPECT_EQ(below->contents, 1);
  scene.stop();
}

// More changes than are kept: everything is looked at instead.
TEST(PhScene3dTest, WhatIsDescribedAgainSurvivesManyChanges) {
  PhScene3d scene;
  auto *still = scene.createNode("Still");
  auto *busy = scene.createNode("Busy");
  PhSceneObjectDescriber describer;
  const auto before = describer.describe(scene);
  still->setTag("early");
  busy->transform().setPosition({1, 0, 0});
  for (size_t i = 0; i <= PhObjectChanges::kKept; ++i)
    PhObjectChanges::add(busy->serial());
  const auto now = describer.describe(scene);
  EXPECT_EQ(now.findObject(still->id())->tag, "early");
  EXPECT_EQ(differenceBetween(now, buildSceneObjectDirectory(scene)), "");
}

TEST(PhScene3dTest, WhichObjectsChangedIsKnown) {
  PhNode3d one("One"), other("Other");
  uint64_t after = PhObjectChanges::now();
  std::vector<uint64_t> changed;
  one.setName("Another name");
  other.setTag("tagged");
  one.setActive(false);
  ASSERT_TRUE(PhObjectChanges::since(after, changed));
  EXPECT_EQ(std::ranges::count(changed, one.serial()), 1) << "told of once";
  EXPECT_EQ(std::ranges::count(changed, other.serial()), 1);
  changed.clear();
  ASSERT_TRUE(PhObjectChanges::since(after, changed));
  EXPECT_EQ(std::ranges::count(changed, one.serial()), 0);
}

// Each who asks hears of every object that changed since it asked before,
// however often it did and whoever asked meanwhile.
TEST(PhScene3dTest, WhoeverAsksHearsOfEveryChange) {
  PhNode3d one("One");
  const auto hears = [&](uint64_t &after) {
    std::vector<uint64_t> changed;
    EXPECT_TRUE(PhObjectChanges::since(after, changed));
    return std::ranges::count(changed, one.serial()) > 0;
  };
  uint64_t early = PhObjectChanges::now();
  one.setTag("a");
  uint64_t late = PhObjectChanges::now(); // begins after that
  one.setTag("b");
  EXPECT_TRUE(hears(late));
  EXPECT_FALSE(hears(late));
  one.setTag("c");
  EXPECT_TRUE(hears(late));
  EXPECT_TRUE(hears(early));
  EXPECT_FALSE(hears(early));
  EXPECT_FALSE(hears(late));
  one.setTag("d");
  one.setTag("e");
  EXPECT_TRUE(hears(early));
  EXPECT_TRUE(hears(late));

  // What moves in every step does not push the others out.
  PhNode3d other("Other");
  one.setTag("f");
  for (size_t i = 0; i <= 2 * PhObjectChanges::kKept; ++i)
    other.transform().setPosition({static_cast<float>(i + 1), 0, 0});
  EXPECT_TRUE(hears(late));
}

// While one thread changes things another asks: the last it hears of an object
// is no earlier than what that last became.
TEST(PhScene3dTest, NoChangeIsMissedOnAnotherThread) {
  PhNode3d one("One");
  std::atomic<int> value{0};
  uint64_t after = PhObjectChanges::now();
  constexpr int kChanges = 200'000;
  std::thread changes([&] {
    for (int i = 1; i <= kChanges; ++i) {
      value.store(i, std::memory_order_relaxed);
      one.transform().setPosition({static_cast<float>(i), 0, 0});
    }
  });
  int seen = 0;
  std::vector<uint64_t> changed;
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (seen < kChanges && std::chrono::steady_clock::now() < until) {
    changed.clear();
    if (!PhObjectChanges::since(after, changed) ||
        std::ranges::count(changed, one.serial()) > 0)
      seen = value.load(std::memory_order_relaxed);
  }
  changes.join();
  EXPECT_EQ(seen, kChanges);
}
// ============================================================================
// PhObjectPresetRegistry: reflection-driven node presets
// ============================================================================

// A scene keeps what it found in its tree for as long as nothing comes or goes.
TEST(PhScene3dTest, WhatIsFoundInASceneFollowsItsTree) {
  using Lights = std::vector<PhLightComponent3d *>;
  PhScene3d scene;
  EXPECT_TRUE(scene.lights().empty());

  auto *first = scene.createNode("First");
  auto *second = scene.createNode("Second");
  auto onSecond = std::make_shared<PhLightComponent3d>();
  second->addComponent(onSecond);
  EXPECT_EQ(scene.lights(), Lights{onSecond.get()});

  // In document order, wherever the later one is put.
  auto *deep = first->createChild("Deep");
  auto onDeep = std::make_shared<PhLightComponent3d>();
  deep->addComponent(onDeep);
  EXPECT_EQ(scene.lights(), (Lights{onDeep.get(), onSecond.get()}));
  deep->moveTo(*second);
  EXPECT_EQ(scene.lights(), (Lights{onSecond.get(), onDeep.get()}));

  // Whether one takes part is asked each time.
  second->setActive(false);
  EXPECT_TRUE(scene.lights().empty());
  second->setActive(true);
  onDeep->setEnabled(false);
  EXPECT_EQ(scene.lights(), Lights{onSecond.get()});
  onDeep->setEnabled(true);
  deep->setFlag(PhNodeFlag::EditorOnly);
  EXPECT_EQ(scene.lights(), Lights{onSecond.get()});
  deep->setFlag(PhNodeFlag::EditorOnly, false);

  EXPECT_EQ(scene.findObjectById(deep->id()), deep);
  EXPECT_EQ(scene.findObjectById(onDeep->id()), onDeep.get());
  EXPECT_EQ(scene.findObjectById(scene.rootNode()->id()), nullptr);

  const std::string id = deep->id();
  auto taken = second->takeChild(deep);
  EXPECT_EQ(scene.lights(), Lights{onSecond.get()});
  EXPECT_EQ(scene.findObjectById(id), nullptr);
  first->addChild(std::move(taken));
  EXPECT_EQ(scene.lights(), (Lights{onDeep.get(), onSecond.get()}));
  second->removeComponent(onSecond.get());
  EXPECT_EQ(scene.lights(), Lights{onDeep.get()});
  scene.removeNodeSafe(first);
  scene.flushPendingDeletions();
  EXPECT_TRUE(scene.lights().empty());
}

// Another scene can hold an object of the same id: a copy made to look at.
TEST(PhScene3dTest, AnIdIsLookedUpInTheSceneThatIsAsked) {
  PhScene3d scene;
  auto *node = scene.createNode("Here");
  PhScene3d other;
  auto *copy = other.createNode("There");
  copy->setId(node->id());
  EXPECT_EQ(scene.findObjectById(node->id()), node);
  EXPECT_EQ(other.findObjectById(node->id()), copy);
}

TEST(PhObjectPresetRegistryTest, EnumeratesTaggedComponentTypes) {
  const auto presets = PhObjectPresetRegistry::presets(PhSceneKind::Scene3d);

  const PhObjectPreset *camera = nullptr;
  const PhObjectPreset *projector = nullptr;
  for (const auto &preset : presets) {
    if (preset.id == "CameraComponent3d")
      camera = &preset;
    else if (preset.id == "ProjectorComponent3d")
      projector = &preset;
  }

  ASSERT_NE(camera, nullptr);
  EXPECT_EQ(camera->displayName, "Camera");
  EXPECT_EQ(camera->category, "Rendering");
  ASSERT_NE(projector, nullptr);
  EXPECT_EQ(projector->displayName, "Projector");
  EXPECT_EQ(projector->category, "Rendering");
}

TEST(PhObjectPresetRegistryTest, UntaggedComponentsAreExcluded) {
  for (const auto &preset :
       PhObjectPresetRegistry::presets(PhSceneKind::Scene3d))
    EXPECT_FALSE(preset.displayName.empty());
}

TEST(PhObjectPresetRegistryTest, CreatesComponentInstanceByTypeName) {
  auto component =
      phCreateComponentInstance<PhComponent3d>("CameraComponent3d");
  ASSERT_NE(component, nullptr);
  EXPECT_NE(dynamic_cast<PhCameraComponent3d *>(component.get()), nullptr);
}

TEST(PhObjectPresetRegistryTest, CreateRejectsUnknownType) {
  EXPECT_EQ(phCreateComponentInstance<PhComponent3d>("NotARealType"), nullptr);
}

TEST(PhScene3dTest, TendonReferencesSurviveSerialization) {
  PhScene3d scene;
  auto *node = scene.createNode("Tendon");
  auto tendon = std::make_shared<PhTendonComponent3d>();
  tendon->setAttachments({{"bodyA", {0.1f, 0.2f, 0.3f}},
                          {"waypoint", {0.0f, 0.5f, 0.0f}},
                          {"bodyB", {0.0f, 0.0f, 0.0f}}});
  tendon->setMinLength(0.0f);
  tendon->setMaxLength(0.6f);
  node->addComponent(std::move(tendon));

  const auto archive = PhScene3dArchive::saveScene(scene);
  PhScene3d loaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(loaded, archive, nullptr, nullptr));

  // The whole routed path (body ids and anchors) and the range survive the
  // round trip, waypoints included.
  PhTendonComponent3d *restored = nullptr;
  for (auto *child : loaded.rootNode()->children())
    if (auto *t = child->getComponent<PhTendonComponent3d>())
      restored = t;
  ASSERT_NE(restored, nullptr);
  ASSERT_EQ(restored->attachments().size(), 3u);
  EXPECT_EQ(restored->attachments()[0].bodyId, "bodyA");
  EXPECT_EQ(restored->attachments()[1].bodyId, "waypoint");
  EXPECT_EQ(restored->attachments()[2].bodyId, "bodyB");
  EXPECT_NEAR(restored->maxLength(), 0.6f, 1e-5f);
  EXPECT_NEAR(restored->attachments()[0].localAnchor.x(), 0.1f, 1e-5f);
  EXPECT_NEAR(restored->attachments()[1].localAnchor.y(), 0.5f, 1e-5f);
}

TEST(PhScene3dTest, PhysicsWriteBackPreservesParentLink) {
  PhScene3d scene;
  auto *parent = scene.createNode("Parent");
  // A non-identity parent rotation (like an imported model's Y-up<->Z-up root).
  parent->transform().setRotation({0.70710678f, -0.70710678f, 0.0f, 0.0f});
  auto *child = parent->createChild("Child");
  child->setId("child");

  PhPhysicsWriteBack writeBack;
  PhPhysicsBodyWriteBack update;
  update.nodeId = "child";
  update.hasTransform = true;
  update.transformIsWorld = true;
  update.worldTransform.setPosition({1.0f, 2.0f, 3.0f});
  writeBack.bodies.push_back(update);

  // Apply twice: if the parent link were severed, the child's world would drift
  // to parentInverse*world on the first apply and never match the command.
  for (int i = 0; i < 2; ++i) {
    scene.applyPhysicsWriteBack(writeBack);
    const auto world = PhTransformf(child->worldMatrix()).position();
    EXPECT_NEAR(world.x(), 1.0f, 1e-4f);
    EXPECT_NEAR(world.y(), 2.0f, 1e-4f);
    EXPECT_NEAR(world.z(), 3.0f, 1e-4f);
  }
}

// A kinematic body goes where its node says: the pose back from the backend,
// rounded, must not walk the node away (and leave the scene forever unsaved).
TEST(PhScene3dTest, PhysicsWriteBackLeavesAKinematicBodysNodeAlone) {
  PhScene3d scene;
  auto *node = scene.createNode("Link");
  node->setId("link");
  node->transform().setPosition({1.0f, 2.0f, 3.0f});
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Dynamic);
  node->addComponent(body);

  PhPhysicsWriteBack writeBack;
  PhPhysicsBodyWriteBack update;
  update.nodeId = "link";
  update.hasTransform = true;
  update.transformIsWorld = true;
  update.worldTransform.setPosition({1.0f, 2.5f, 3.0f});
  update.hasVelocity = true;
  update.linearVelocity = {0.0f, 1.0f, 0.0f};
  writeBack.bodies.push_back(update);

  body->setPosedFromOutside(true);
  scene.applyPhysicsWriteBack(writeBack);
  EXPECT_FLOAT_EQ(node->transform().position().y(), 2.0f);
  EXPECT_FLOAT_EQ(body->linearVelocity().y(), 0.0f) << "a speed is saved too";
  EXPECT_EQ(body->motionType(), PhPhysicsBodyMotion::Dynamic)
      << "posed from outside for now, not authored so";

  body->setPosedFromOutside(false);
  body->setMotionType(PhPhysicsBodyMotion::Kinematic);
  scene.applyPhysicsWriteBack(writeBack);
  EXPECT_FLOAT_EQ(node->transform().position().y(), 2.0f);

  body->setMotionType(PhPhysicsBodyMotion::Dynamic);
  scene.applyPhysicsWriteBack(writeBack);
  EXPECT_FLOAT_EQ(node->transform().position().y(), 2.5f) << "simulated";
}

TEST(PhScene3dTest, PhysicsWriteBackAppliesArticulatedBodiesParentFirst) {
  PhScene3d scene;
  auto *gripper = scene.createNode("Gripper");
  gripper->setId("gripper");
  gripper->transform().setPosition({0.0f, 0.5f, 0.0f});
  auto *right = gripper->createChild("RightFinger");
  right->setId("right");
  right->transform().setPosition({0.1f, -0.1f, 0.0f});
  auto *left = gripper->createChild("LeftFinger");
  left->setId("left");
  left->transform().setPosition({-0.1f, -0.1f, 0.0f});

  const auto worldUpdate = [](const char *nodeId, const PhVector3f &position) {
    PhPhysicsBodyWriteBack body;
    body.nodeId = nodeId;
    body.hasTransform = true;
    body.transformIsWorld = true;
    body.worldTransform.setPosition(position);
    return body;
  };

  PhPhysicsWriteBack writeBack;
  // Backends publish from hash maps, so a child can precede its parent.
  writeBack.bodies.push_back(worldUpdate("right", {0.1f, 0.1f, 0.0f}));
  writeBack.bodies.push_back(worldUpdate("gripper", {0.0f, 0.2f, 0.0f}));
  writeBack.bodies.push_back(worldUpdate("left", {-0.1f, 0.1f, 0.0f}));
  scene.applyPhysicsWriteBack(writeBack);

  EXPECT_TRUE(PhTransformf(gripper->worldMatrix())
                  .position()
                  .isApprox({0.0f, 0.2f, 0.0f}, 1.0e-5f));
  EXPECT_TRUE(PhTransformf(right->worldMatrix())
                  .position()
                  .isApprox({0.1f, 0.1f, 0.0f}, 1.0e-5f));
  EXPECT_TRUE(PhTransformf(left->worldMatrix())
                  .position()
                  .isApprox({-0.1f, 0.1f, 0.0f}, 1.0e-5f));
}

TEST(PhNode3dTest, CreateComponentPullsInCompanions) {
  auto node = std::make_unique<PhNode3d>("MeshNode");
  // A mesh component declares the renderer as a companion, so creating it
  // yields a drawable node with both components (Unity
  // MeshFilter/MeshRenderer).
  auto *mesh = node->createComponent("MeshComponent3d");
  ASSERT_NE(mesh, nullptr);
  EXPECT_NE(node->getComponent<PhMeshComponent3d>(), nullptr);
  EXPECT_NE(node->getComponent<PhMeshRendererComponent3d>(), nullptr);
  EXPECT_EQ(node->componentCount(), 2u);

  // Companions already present are not duplicated.
  node->createComponent("MeshComponent3d");
  EXPECT_EQ(node->getComponents<PhMeshRendererComponent3d>().size(), 1u);
}

// ============================================================================
// Play-session restore (PhScene3dArchive::restoreScene)
// ============================================================================

TEST(PhScene3dRestoreTest, RevertsStateWithoutReplacingObjects) {
  PhScene3d scene;
  auto *node = scene.createNode("Body");
  node->transform().setPosition({0.0f, 5.0f, 0.0f});

  const auto baseline = PhScene3dArchive::saveScene(scene);

  // Stand in for a physics write-back during play.
  node->transform().setPosition({0.0f, 0.0f, 0.0f});
  node->setName("Renamed");

  ASSERT_TRUE(
      PhScene3dArchive::restoreScene(scene, baseline, nullptr, nullptr));

  // Same instance, same id: editor selection and PhRef stay valid.
  ASSERT_EQ(scene.rootNode()->childCount(), 1u);
  EXPECT_EQ(scene.rootNode()->getChild(0), node);
  EXPECT_EQ(node->name(), "Body");
  EXPECT_NEAR(node->transform().position().y(), 5.0f, 1e-5f);
}

TEST(PhScene3dRestoreTest, RemovesNodesSpawnedDuringPlay) {
  PhScene3d scene;
  auto *kept = scene.createNode("Kept");

  const auto baseline = PhScene3dArchive::saveScene(scene);
  scene.createNode("SpawnedDuringPlay");

  ASSERT_TRUE(
      PhScene3dArchive::restoreScene(scene, baseline, nullptr, nullptr));

  ASSERT_EQ(scene.rootNode()->childCount(), 1u);
  EXPECT_EQ(scene.rootNode()->getChild(0), kept);
}

TEST(PhScene3dRestoreTest, RecreatesNodesDestroyedDuringPlay) {
  PhScene3d scene;
  auto *doomed = scene.createNode("Doomed");
  const std::string doomedId = doomed->id();

  const auto baseline = PhScene3dArchive::saveScene(scene);

  scene.rootNode()->takeChild(doomed);
  ASSERT_EQ(scene.rootNode()->childCount(), 0u);

  ASSERT_TRUE(
      PhScene3dArchive::restoreScene(scene, baseline, nullptr, nullptr));

  ASSERT_EQ(scene.rootNode()->childCount(), 1u);
  // The id is restored too, so references recorded elsewhere reconnect.
  EXPECT_EQ(scene.rootNode()->getChild(0)->id(), doomedId);
}

TEST(PhScene3dRestoreTest, LeavesNonSerializableNodesAlone) {
  PhScene3d scene;
  // The editor camera / grid pattern: present in the scene, absent from saves.
  auto *editorOnly = scene.createNode("EditorCamera");
  editorOnly->setFlag(PhNodeFlag::NotSerializable);
  editorOnly->transform().setPosition({1.0f, 2.0f, 3.0f});

  const auto baseline = PhScene3dArchive::saveScene(scene);
  editorOnly->transform().setPosition({9.0f, 9.0f, 9.0f});

  ASSERT_TRUE(
      PhScene3dArchive::restoreScene(scene, baseline, nullptr, nullptr));

  // Neither deleted as an extra, nor rewound: the editor owns this node.
  ASSERT_EQ(scene.rootNode()->childCount(), 1u);
  EXPECT_EQ(scene.rootNode()->getChild(0), editorOnly);
  EXPECT_NEAR(editorOnly->transform().position().x(), 9.0f, 1e-5f);
}

TEST(PhScene3dRestoreTest, RestoresComponentsInPlace) {
  PhScene3d scene;
  auto *node = scene.createNode("Tendon");
  auto tendon = std::make_shared<PhTendonComponent3d>();
  tendon->setMaxLength(0.6f);
  node->addComponent(tendon);

  const auto baseline = PhScene3dArchive::saveScene(scene);
  tendon->setMaxLength(99.0f);

  ASSERT_TRUE(
      PhScene3dArchive::restoreScene(scene, baseline, nullptr, nullptr));

  ASSERT_EQ(node->getComponents<PhTendonComponent3d>().size(), 1u);
  EXPECT_EQ(node->getComponent<PhTendonComponent3d>(), tendon.get());
  EXPECT_NEAR(tendon->maxLength(), 0.6f, 1e-5f);
}

TEST(PhScene3dRestoreTest, ReleasesRuntimeCameraWithItsNode) {
  PhScene3d scene;
  const auto baseline = PhScene3dArchive::saveScene(scene);

  auto *node = scene.createNode("PlayCamera");
  auto camera = std::make_shared<PhCameraComponent3d>();
  node->addComponent(camera);
  scene.setRuntimeCamera(camera.get());

  // The node only exists in the play session, so restore deletes it. The
  // runtime camera must not be left dangling.
  ASSERT_TRUE(
      PhScene3dArchive::restoreScene(scene, baseline, nullptr, nullptr));

  EXPECT_EQ(scene.rootNode()->childCount(), 0u);
  EXPECT_EQ(scene.runtimeCamera(), nullptr);
}

TEST(PhScene3dRestoreTest, ReconnectsUnpublishedResourceReferences) {
  // What an importer builds: mesh and material live only in memory, never
  // published to the ResourceServer, so id lookup cannot find them. The
  // materials list is the sharp case -- it is rebuilt wholesale on load, so an
  // unresolvable element silently disappears and the node stops drawing.
  PhScene3d scene;
  auto *node = scene.createNode("Visual");
  auto meshComp = std::make_shared<PhMeshComponent3d>();
  auto mesh = std::make_shared<PhMesh3dResource>();
  meshComp->setMesh(PhRef<PhMesh3dResource>(mesh));
  node->addComponent(meshComp);

  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  renderer->setMaterials({material});
  node->addComponent(renderer);

  PhArchiveRefTable refs;
  const auto baseline = PhScene3dArchive::saveScene(scene, &refs);
  ASSERT_TRUE(PhScene3dArchive::restoreScene(scene, baseline, &refs));

  ASSERT_EQ(renderer->materials().size(), 1u);
  EXPECT_EQ(renderer->materials()[0].get(), material.get());
  EXPECT_EQ(meshComp->mesh().get(), mesh.get());
}

namespace {

// A component type deliberately absent from the reflection registry, standing
// in for anything a plugin or the editor attaches without registering.
class UnregisteredComponent3d : public PhComponent3d {
public:
  int loadCount = 0;
  void onLoad() override { ++loadCount; }
};

} // namespace

TEST(PhScene3dRestoreTest, KeepsComponentsOfUnregisteredTypes) {
  PhScene3d scene;
  auto *node = scene.createNode("Node");
  auto stray = std::make_shared<UnregisteredComponent3d>();
  node->addComponent(stray);

  const auto baseline = PhScene3dArchive::saveScene(scene);
  ASSERT_TRUE(PhScene3dArchive::restoreScene(scene, baseline));

  // saveScene cannot represent it, so restore must not read its absence from
  // the archive as "deleted during play".
  EXPECT_EQ(node->getComponents<UnregisteredComponent3d>().size(), 1u);
}

namespace {

// A scene that holds a component of a plugin that is not loaded, ahead of one
// of the engine's: its type is named in the file, and no type of that name is
// registered.
PhArchive sceneWithAnAbsentPluginsComponent() {
  PhScene3d scene;
  scene.createNode("Node")->addComponent(
      std::make_shared<PhTimelineComponent3d>());
  PhArchive archive = PhScene3dArchive::saveScene(scene);
  auto &components = archive["nodes"][0]["components"].elements();
  components.insert(
      components.begin(),
      PhArchive::object(
          {{"__type", "PhAbsentPluginComponent3d"},
           {"id", "absent-component"},
           {"gain", 0.25},
           {"source",
            PhArchive::object({{"path", "plugin://Absent/a.bin"}})}}));
  return archive;
}

const PhArchive *componentsOf(const PhArchive &scene) {
  const PhArchive *nodes = scene.find("nodes");
  if (!nodes || !nodes->isArray() || nodes->size() == 0)
    return nullptr;
  const PhArchive *components = nodes->elements()[0].find("components");
  return components && components->isArray() ? components : nullptr;
}

const PhArchive *componentNamed(const PhArchive &scene, const std::string &id) {
  if (const PhArchive *components = componentsOf(scene))
    for (const auto &component : components->elements())
      if (component.value("id", std::string()) == id)
        return &component;
  return nullptr;
}

// What a plugin that is turned on registers under the absent type's name.
class AbsentPluginComponent3d : public PhComponent3d {
public:
  double gain = 0.0;
};

} // namespace

// A project that turns a plugin off still has its components in its scenes;
// opening the scene without it and saving must hand them back as they were.
TEST(PhScene3dArchiveTest, AComponentOfAnAbsentPluginSurvivesASave) {
  const PhArchive written = sceneWithAnAbsentPluginsComponent();
  ASSERT_EQ(PhTypeRegistry::findType("PhAbsentPluginComponent3d"), nullptr);

  PhScene3d scene;
  ASSERT_TRUE(PhScene3dArchive::loadScene(scene, written, nullptr, nullptr));
  const PhArchive saved = PhScene3dArchive::saveScene(scene);

  const PhArchive *before = componentNamed(written, "absent-component");
  const PhArchive *after = componentNamed(saved, "absent-component");
  ASSERT_NE(before, nullptr);
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(*after, *before);
  // In its place, ahead of the engine's own.
  ASSERT_EQ(componentsOf(saved)->size(), 2u);
  EXPECT_EQ(componentsOf(saved)->elements()[0], *before);
}

// A duplicate or a paste of the node carries it too, under a fresh id.
TEST(PhScene3dArchiveTest, AComponentOfAnAbsentPluginGoesWithACopy) {
  PhScene3d scene;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      scene, sceneWithAnAbsentPluginsComponent(), nullptr, nullptr));
  auto copy = PhScene3dArchive::instantiateNode(
      PhScene3dArchive::saveNode(*scene.rootNode()->getChild(0)));
  ASSERT_NE(copy, nullptr);
  ASSERT_EQ(copy->absentComponents().size(), 1u);
  const PhArchive &absent = copy->absentComponents()[0].archive;
  EXPECT_EQ(absent.value("__type", std::string()), "PhAbsentPluginComponent3d");
  EXPECT_NE(absent.value("id", std::string()), "absent-component");
  EXPECT_DOUBLE_EQ(absent.value("gain", 0.0), 0.25);
}

// The panel reads a node from the scene's directory: what the node keeps for an
// absent plugin is there, to be shown for what it is.
TEST(PhScene3dArchiveTest, AComponentOfAnAbsentPluginIsInTheDirectory) {
  PhScene3d scene;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      scene, sceneWithAnAbsentPluginsComponent(), nullptr, nullptr));
  const PhSceneObjectDirectory directory = buildSceneObjectDirectory(scene);
  const auto *entry = directory.findObject(scene.rootNode()->getChild(0)->id());
  ASSERT_NE(entry, nullptr);
  ASSERT_EQ(entry->absentComponents.size(), 1u);
  EXPECT_EQ(entry->absentComponents[0].typeName, "PhAbsentPluginComponent3d");
  EXPECT_EQ(entry->absentComponents[0].id, "absent-component");
  EXPECT_EQ(entry->absentComponents[0].index, 0);
}

// Turned on while the scene is open, the plugin gets its component back, in
// the place the file had it.
TEST(PhScene3dArchiveTest, AComponentOfAPluginTurnedOnComesBack) {
  auto scene = std::make_unique<PhScene3d>();
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      *scene, sceneWithAnAbsentPluginsComponent(), nullptr, nullptr));
  PhNode3d *node = scene->rootNode()->getChild(0);
  ASSERT_EQ(node->absentComponents().size(), 1u);
  EXPECT_EQ(PhSceneNodeArchive::reviveAbsentComponents(*scene->rootNode()), 0u);

  {
    PhRegistrationBlock::Scope scope("AbsentPlugin");
    const PhRegistrationBlock registration([] {
      PhType<AbsentPluginComponent3d>("PhAbsentPluginComponent3d")
          .constructor<>()
          .base<PhComponent3d>()
          .property("gain", &AbsentPluginComponent3d::gain);
    });
    ASSERT_EQ(PhRegistrationBlock::run("AbsentPlugin"), "");
  }
  EXPECT_EQ(PhSceneNodeArchive::reviveAbsentComponents(*scene->rootNode()), 1u);
  EXPECT_TRUE(node->absentComponents().empty());
  ASSERT_EQ(node->componentCount(), 2u);
  auto *revived =
      dynamic_cast<AbsentPluginComponent3d *>(node->allComponents()[0]);
  ASSERT_NE(revived, nullptr);
  EXPECT_EQ(revived->id(), "absent-component");
  EXPECT_DOUBLE_EQ(revived->gain, 0.25);

  // Its objects go before the type they are made of.
  scene.reset();
  PhRegistrationBlock::withdraw("AbsentPlugin");
}

// Undo and the end of play put a scene back from an archive of it; that too
// must not lose what it cannot build.
TEST(PhScene3dRestoreTest, AComponentOfAnAbsentPluginSurvivesARestore) {
  const PhArchive written = sceneWithAnAbsentPluginsComponent();
  PhScene3d scene;
  ASSERT_TRUE(PhScene3dArchive::loadScene(scene, written, nullptr, nullptr));

  const PhArchive baseline = PhScene3dArchive::saveScene(scene);
  ASSERT_TRUE(PhScene3dArchive::restoreScene(scene, baseline));
  ASSERT_TRUE(PhScene3dArchive::restoreScene(scene, baseline));

  const PhArchive saved = PhScene3dArchive::saveScene(scene);
  const PhArchive *after = componentNamed(saved, "absent-component");
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(*after, *componentNamed(written, "absent-component"));
}

namespace {

// What a plugin's physics engine keeps in a world it runs, the plugin off.
const PhArchive &absentPhysicsSettings() {
  static const PhArchive settings = PhArchive::object(
      {{"__type", "PhAbsentPluginPhysicsSettings"}, {"iterations", 42}});
  return settings;
}

// A scene with one physics world, run by a plugin that is not loaded.
PhArchive sceneWithAWorldOfAnAbsentPlugin() {
  PhScene3d scene;
  scene.createNode("World")->addComponent(
      std::make_shared<PhPhysicsWorldComponent3d>());
  PhArchive written = PhScene3dArchive::saveScene(scene);
  written["nodes"][0]["components"].elements()[0]["settings"] =
      absentPhysicsSettings();
  return written;
}

// The world's settings as a saved scene has them; null when it has none.
const PhArchive *worldSettingsIn(const PhArchive &scene) {
  const PhArchive *components = componentsOf(scene);
  if (!components || components->size() != 1)
    return nullptr;
  return components->elements()[0].find("settings");
}

} // namespace

// An engine component can own an object a plugin makes: a physics world keeps
// the settings of the engine that runs it inline. With the plugin off, the
// component loads and its settings cannot; saving must not drop them.
TEST(PhScene3dArchiveTest, AnAbsentPluginsObjectInsideAComponentSurvivesASave) {
  const PhArchive written = sceneWithAWorldOfAnAbsentPlugin();
  ASSERT_EQ(PhTypeRegistry::findType("PhAbsentPluginPhysicsSettings"), nullptr);

  PhScene3d loaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(loaded, written, nullptr, nullptr));
  const PhArchive saved = PhScene3dArchive::saveScene(loaded);
  const PhArchive *kept = worldSettingsIn(saved);
  ASSERT_NE(kept, nullptr);
  EXPECT_EQ(*kept, absentPhysicsSettings());

  // Through undo and the end of play too.
  ASSERT_TRUE(PhScene3dArchive::restoreScene(loaded, saved));
  const PhArchive restored = PhScene3dArchive::saveScene(loaded);
  kept = worldSettingsIn(restored);
  ASSERT_NE(kept, nullptr);
  EXPECT_EQ(*kept, absentPhysicsSettings());
}

// A duplicate or a paste of the node carries it too.
TEST(PhScene3dArchiveTest, AnAbsentPluginsObjectInsideAComponentGoesWithACopy) {
  PhScene3d scene;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      scene, sceneWithAWorldOfAnAbsentPlugin(), nullptr, nullptr));
  auto copy = PhScene3dArchive::instantiateNode(
      PhScene3dArchive::saveNode(*scene.rootNode()->getChild(0)));
  ASSERT_NE(copy, nullptr);
  auto worlds = copy->getComponents<PhPhysicsWorldComponent3d>();
  ASSERT_EQ(worlds.size(), 1u);
  const PhArchive *kept = PhAbsentValues::find(*worlds[0], "settings");
  ASSERT_NE(kept, nullptr);
  EXPECT_EQ(*kept, absentPhysicsSettings());
}

// Settings put in their place are what is saved from then on.
TEST(PhScene3dArchiveTest, AValueSetOverAnAbsentPluginsObjectIsSaved) {
  PhScene3d scene;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      scene, sceneWithAWorldOfAnAbsentPlugin(), nullptr, nullptr));
  auto worlds =
      scene.rootNode()->getChild(0)->getComponents<PhPhysicsWorldComponent3d>();
  ASSERT_EQ(worlds.size(), 1u);
  worlds[0]->setSettings(PhRef<PhPhysicsSettingsResource>(
      std::make_shared<PhPhysicsSettingsResource>()));

  const PhArchive saved = PhScene3dArchive::saveScene(scene);
  const PhArchive *settings = worldSettingsIn(saved);
  EXPECT_TRUE(!settings || *settings != absentPhysicsSettings());
}

// A reference is an asset's id. One nothing opens now -- its type is a
// plugin's that is not loaded -- must still be named by the file saved.
TEST(PhScene3dArchiveTest, AReferenceNothingAnswersToSurvivesASave) {
  PhScene3d scene;
  scene.createNode("Node")->addComponent(std::make_shared<PhMeshComponent3d>());
  PhArchive written = PhScene3dArchive::saveScene(scene);
  written["nodes"][0]["components"].elements()[0]["mesh"] = "absent-asset";

  PhScene3d loaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(loaded, written, nullptr, nullptr));
  const PhArchive saved = PhScene3dArchive::saveScene(loaded);
  const PhArchive *components = componentsOf(saved);
  ASSERT_NE(components, nullptr);
  EXPECT_EQ(components->elements()[0].value("mesh", std::string()),
            "absent-asset");

  // Once something is it, the scene has it, and names it as before.
  EXPECT_EQ(PhSceneNodeArchive::reviveAbsentValues(loaded, *loaded.rootNode()),
            0u);
  auto mesh = std::make_shared<PhBoxMesh3dResource>();
  mesh->setId("absent-asset");
  EXPECT_EQ(PhSceneNodeArchive::reviveAbsentValues(loaded, *loaded.rootNode()),
            1u);
  auto meshes =
      loaded.rootNode()->getChild(0)->getComponents<PhMeshComponent3d>();
  ASSERT_EQ(meshes.size(), 1u);
  EXPECT_EQ(meshes[0]->mesh().get(), mesh.get());
  EXPECT_EQ(PhAbsentValues::find(*meshes[0], "mesh"), nullptr);
  EXPECT_EQ(PhScene3dArchive::saveScene(loaded), saved);

  // Taken away, it is gone: what the file had is not remembered any more.
  meshes[0]->setMesh(nullptr);
  const PhArchive cleared = PhScene3dArchive::saveScene(loaded);
  EXPECT_EQ(componentsOf(cleared)->elements()[0].value("mesh", std::string()),
            "");
}

namespace {

// What a plugin that is turned on registers under the absent settings' name.
class AbsentPluginPhysicsSettings : public PhPhysicsSettingsResource {
public:
  int iterations = 0;
};

} // namespace

// Turned on while the scene is open, the plugin gets the objects it had inside
// the engine's components back; one replaced since stays replaced.
TEST(PhScene3dArchiveTest, AnObjectOfAPluginTurnedOnComesBackInsideAComponent) {
  auto scene = std::make_unique<PhScene3d>();
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      *scene, sceneWithAWorldOfAnAbsentPlugin(), nullptr, nullptr));
  auto replaced = std::make_unique<PhScene3d>();
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      *replaced, sceneWithAWorldOfAnAbsentPlugin(), nullptr, nullptr));
  const auto worldOf = [](PhScene3d &in) {
    return in.rootNode()
        ->getChild(0)
        ->getComponents<PhPhysicsWorldComponent3d>()
        .at(0);
  };
  auto other = std::make_shared<PhPhysicsSettingsResource>();
  worldOf(*replaced)->setSettings(PhRef<PhPhysicsSettingsResource>(other));
  EXPECT_EQ(PhSceneNodeArchive::reviveAbsentValues(*scene, *scene->rootNode()),
            0u);

  {
    PhRegistrationBlock::Scope scope("AbsentPlugin");
    const PhRegistrationBlock registration([] {
      PhType<AbsentPluginPhysicsSettings>("PhAbsentPluginPhysicsSettings")
          .constructor<>()
          .base<PhPhysicsSettingsResource>()
          .property("iterations", &AbsentPluginPhysicsSettings::iterations);
    });
    ASSERT_EQ(PhRegistrationBlock::run("AbsentPlugin"), "");
  }
  EXPECT_EQ(PhSceneNodeArchive::reviveAbsentValues(*scene, *scene->rootNode()),
            1u);
  const auto *settings = dynamic_cast<AbsentPluginPhysicsSettings *>(
      worldOf(*scene)->settings().get());
  ASSERT_NE(settings, nullptr);
  EXPECT_EQ(settings->iterations, 42);
  EXPECT_EQ(PhAbsentValues::find(*worldOf(*scene), "settings"), nullptr);

  EXPECT_EQ(
      PhSceneNodeArchive::reviveAbsentValues(*replaced, *replaced->rootNode()),
      0u);
  EXPECT_EQ(worldOf(*replaced)->settings().get(), other.get());

  // Its objects go before the type they are made of.
  scene.reset();
  replaced.reset();
  PhRegistrationBlock::withdraw("AbsentPlugin");
}
TEST(PhScene3dRestoreTest, RecreatedNodesAreLoadedAndStarted) {
  PhScene3d scene;
  auto *doomed = scene.createNode("Doomed");
  doomed->addComponent(std::make_shared<UnregisteredComponent3d>());
  scene.load();
  scene.start();

  const auto baseline = PhScene3dArchive::saveScene(scene);
  scene.rootNode()->takeChild(doomed);

  ASSERT_TRUE(PhScene3dArchive::restoreScene(scene, baseline));

  ASSERT_EQ(scene.rootNode()->childCount(), 1u);
  auto *restored = scene.rootNode()->getChild(0);
  EXPECT_TRUE(restored->isLoaded());
  EXPECT_TRUE(restored->isStarted());
}

TEST(PhScene3dArchiveTest, ThrowawaySceneCopyDoesNotStealLiveObjectIds) {
  // Thumbnail and preview renders load the same scene file a second time. With
  // the stored ids kept, both copies register under the same keys and the
  // copy's destruction unregisters the live objects along with its own -- after
  // which anything resolving by id (a tendon finding its bodies, say) silently
  // stops working.
  PhScene3d live;
  auto *node = live.createNode("Body");
  node->setId("live-body");
  const auto archive = PhScene3dArchive::saveScene(live);
  ASSERT_EQ(PhObjectRegistry::find("live-body").get(), node);

  {
    PhScene3d preview;
    ASSERT_TRUE(PhScene3dArchive::instantiateScene(preview, archive));
    // The copy is its own set of objects, not a second claim on these ids.
    EXPECT_EQ(PhObjectRegistry::find("live-body").get(), node);
  }

  EXPECT_EQ(PhObjectRegistry::find("live-body").get(), node)
      << "the live object lost its registry entry when the copy went away";
}

TEST(PhNode3dTest, WorldDirectionComesBackThroughTheParent) {
  // A gizmo drag along a global axis is computed in world space but written to
  // a local transform. An imported MuJoCo model's root carries a basis change
  // (Rx(-90)), so without this conversion dragging along world +Y walks the
  // object along the parent's rotated axis instead.
  PhScene3d scene;
  auto *root = scene.createNode("ImportRoot");
  constexpr float kSqrt1_2 = 0.70710678118654752440f;
  root->transform().setRotation({kSqrt1_2, -kSqrt1_2, 0.0f, 0.0f});
  auto *child = root->createChild("Body");

  // World +Y, seen from a parent rotated -90 degrees about X, is the parent's
  // +Z: moving the child along local +Z is what moves it up in the world.
  const PhVector3f local = child->worldDirectionToParent({0.0f, 1.0f, 0.0f});
  EXPECT_NEAR(local.x(), 0.0f, 1e-5f);
  EXPECT_NEAR(local.y(), 0.0f, 1e-5f);
  EXPECT_NEAR(local.z(), 1.0f, 1e-5f);

  // Applying it puts the child where the drag asked for, in world terms.
  child->transform().setPosition(local * 2.0f);
  const PhVector3f world = PhTransformf(child->worldMatrix()).position();
  EXPECT_NEAR(world.x(), 0.0f, 1e-4f);
  EXPECT_NEAR(world.y(), 2.0f, 1e-4f);
  EXPECT_NEAR(world.z(), 0.0f, 1e-4f);
}

TEST(PhNode3dTest, WorldDirectionIsUnchangedWithoutAParentTransform) {
  PhScene3d scene;
  auto *node = scene.createNode("Node");
  const PhVector3f direction = node->worldDirectionToParent({1.0f, 2.0f, 3.0f});
  EXPECT_NEAR(direction.x(), 1.0f, 1e-5f);
  EXPECT_NEAR(direction.y(), 2.0f, 1e-5f);
  EXPECT_NEAR(direction.z(), 3.0f, 1e-5f);
}

// ============================================================================
// Node / component factories and the component-type catalog. Same reflection
// surface as the 2D side, asserted through a plain component rather than any
// one feature's type.
// ============================================================================

TEST(PhScene3dFactoryTest, CreatesNodesAndComponentsByTypeName) {
  PhScene3d scene;
  auto *node = scene.createNode("Light Node");
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->parent(), scene.rootNode());

  auto *component = dynamic_cast<PhLightComponent3d *>(
      node->createComponent("LightComponent3d"));
  ASSERT_NE(component, nullptr);
  EXPECT_EQ(node->findComponent("LightComponent3d"), component);
  EXPECT_EQ(scene.findObjectById(node->id()), node);
  EXPECT_EQ(scene.findObjectById(component->id()), component);

  auto *preset = scene.createNodeWithComponent("LightComponent3d", "Lamp");
  ASSERT_NE(preset, nullptr);
  EXPECT_EQ(preset->name(), "Lamp");
  EXPECT_NE(preset->findComponent("LightComponent3d"), nullptr);

  auto *configured = scene.createNodeWithComponentProperties(
      "LightComponent3d", {{"intensity", 2.5f}, {"castShadows", true}},
      "Configured");
  ASSERT_NE(configured, nullptr);
  EXPECT_EQ(configured->name(), "Configured");
  auto *configuredComponent = dynamic_cast<PhLightComponent3d *>(
      configured->findComponent("LightComponent3d"));
  ASSERT_NE(configuredComponent, nullptr);
  EXPECT_FLOAT_EQ(configuredComponent->intensity(), 2.5f);
  EXPECT_TRUE(configuredComponent->castShadows());

  // An unknown property fails the whole creation rather than leaving a
  // half-configured node behind.
  EXPECT_EQ(scene.createNodeWithComponentProperties(
                "LightComponent3d", {{"__missing_property__", true}}, "Bad"),
            nullptr);

  auto *sceneType = PhTypeRegistry::findType("Scene3d");
  ASSERT_NE(sceneType, nullptr);
  EXPECT_NE(sceneType->findMethod("createNode"), nullptr);
  EXPECT_NE(sceneType->findMethod("createNodeWithComponent"), nullptr);
  EXPECT_NE(sceneType->findMethod("createNodeWithComponentProperties"),
            nullptr);

  auto *nodeType = PhTypeRegistry::findType("Node3d");
  ASSERT_NE(nodeType, nullptr);
  EXPECT_NE(nodeType->findMethod("createChild"), nullptr);
  EXPECT_NE(nodeType->findMethod("createComponent"), nullptr);
  EXPECT_NE(nodeType->findMethod("createComponentWithProperties"), nullptr);
}

TEST(PhScene3dFactoryTest, ComponentCatalogDescribesConstructibleTypes) {
  PhScene3d scene;
  const auto names = scene.componentTypeNames();
  EXPECT_NE(std::find(names.begin(), names.end(), "LightComponent3d"),
            names.end());
  EXPECT_TRUE(std::is_sorted(names.begin(), names.end()));

  const auto described = scene.describeComponentType("LightComponent3d");
  EXPECT_EQ(described.at("typeName").toString(), "LightComponent3d");
  EXPECT_EQ(described.at("displayName").toString(), "Light");
  EXPECT_EQ(described.at("category").toString(), "Rendering");
  EXPECT_TRUE(described.at("constructible").toBool());
  auto properties = described.at("properties").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(properties);
  EXPECT_FALSE(properties->empty());

  EXPECT_TRUE(scene.describeComponentType("__missing_component__").empty());
  EXPECT_FALSE(scene.componentTypeCatalog().empty());

  auto *sceneType = PhTypeRegistry::findType("Scene3d");
  ASSERT_NE(sceneType, nullptr);
  EXPECT_NE(sceneType->findProperty("componentTypeNames"), nullptr);
  EXPECT_NE(sceneType->findProperty("componentTypeCatalog"), nullptr);
  EXPECT_NE(sceneType->findMethod("describeComponentType"), nullptr);
}

namespace {

// A source that only counts. What is under test is how often it is asked, which
// is the whole difference between a picture that plays and one that stutters.
struct CountingMediaSource : PhMediaSource {
  int acquires = 0;
  bool open() override { return true; }
  void close() override {}
  bool isOpen() const override { return true; }
  uint64_t frameCount() const override {
    return static_cast<uint64_t>(acquires);
  }
  PhVideoFrame acquireFrame() override {
    ++acquires;
    return {};
  }
};

struct CountingMediaResource : public PhDeviceResource {
public:
  CountingMediaResource() {
    setServices(
        {std::make_shared<PhMediaService>([this] { return openSource(); })});
  }
  std::shared_ptr<CountingMediaSource> source =
      std::make_shared<CountingMediaSource>();
  std::shared_ptr<PhMediaSource> openSource() { return source; }
};

} // namespace

// A scene is drawn once per view -- a 3D panel has a main view and a camera
// preview, and an output adds more -- while a source with a playhead advances
// every time it is asked. So taking frames must happen in the content phase,
// once per step, not while drawing: this pins that split, which is invisible
// until a second view appears and halves the frame rate of every video.
TEST(PhScene3dContentTest, FramesAreTakenOncePerStepNotOncePerView) {
  PhScene3d scene;
  auto *node = scene.createNode("Media");
  auto *media = static_cast<PhMediaPlayerComponent3d *>(
      node->createComponent("MediaPlayerComponent3d"));
  ASSERT_NE(media, nullptr);

  auto resource = std::make_shared<CountingMediaResource>();
  media->setSource(std::static_pointer_cast<PhResource>(resource));
  scene.load();

  scene.updateContent();
  EXPECT_EQ(resource->source->acquires, 1);

  scene.updateContent();
  EXPECT_EQ(resource->source->acquires, 2);

  // One call, one frame: the runtime makes exactly one of these per step, so
  // the number of views cannot change how fast a source is consumed. (That
  // render3d takes nothing is not asserted here -- it needs a GPU command
  // buffer, and a test that fabricates one proves less than it costs.)
}

// The pair has to agree: an object whose content is live but never updated
// leaves the viewport redrawing an unchanging picture forever.
TEST(PhScene3dContentTest, AMediaPlayerWithASourceReportsLiveContent) {
  PhScene3d scene;
  auto *node = scene.createNode("Media");
  auto *media = static_cast<PhMediaPlayerComponent3d *>(
      node->createComponent("MediaPlayerComponent3d"));
  ASSERT_NE(media, nullptr);
  scene.load();
  EXPECT_FALSE(scene.hasLiveContent());

  auto resource = std::make_shared<CountingMediaResource>();
  media->setSource(std::static_pointer_cast<PhResource>(resource));
  EXPECT_TRUE(scene.hasLiveContent());

  // Nor live where it is not updated: under a node that is not active.
  node->setActive(false);
  EXPECT_FALSE(scene.hasLiveContent());
}

// The preview camera is held as a quaternion, so a drag carries it on over the
// top of the shape and down the far side -- a yaw/pitch pair had to stop short
// of straight up, where the view locked.
TEST(PhPreviewOrbit3d, TurnsOverThePoleStillLookingAtTheCentre) {
  constexpr float kPi = std::numbers::pi_v<float>;
  const PhVector3f center(1.0f, 2.0f, 3.0f);
  PhPreviewOrbit3d orbit;
  orbit.frame(center, 5.0f, PhVector3f(0.0f, 0.0f, 1.0f));
  PhNode3d camera("Camera");

  PhVector3f offset;
  float highest = -1.0f;
  for (int i = 0; i < 100; ++i) {
    orbit.rotate(0.0f, kPi / 100.0f);
    orbit.apply(camera);
    offset = camera.transform().position() - center;
    highest = std::max(highest, offset.y());
    ASSERT_NEAR(offset.norm(), 5.0f, 1e-3f) << "step " << i;
    const PhVector3f forward =
        camera.transform().rotation() * PhVector3f::UnitZ();
    ASSERT_NEAR(forward.dot(-offset.normalized()), 1.0f, 1e-4f) << "step " << i;
  }
  EXPECT_NEAR(highest, 5.0f, 1e-2f) << "never reached straight up";
  // Half a turn up: on the far side, the right way round no longer.
  EXPECT_NEAR(offset.z(), -5.0f, 1e-2f);

  orbit.reset();
  orbit.apply(camera);
  const PhVector3f home = camera.transform().position() - center;
  EXPECT_NEAR((home - PhVector3f(0.0f, 0.0f, 5.0f)).norm(), 0.0f, 1e-4f);
}

// A scene that refers to a resource something else already loaded holds it:
// a weak pointer taken from the reference lives as long as the resource does.
// Resources are in the object registry too, and the loader used to ask it
// first and get them back unowned -- a webcam the Body Tracker had opened
// reached its Media Player with its weak half already expired.
TEST(PhScene3dTest, AReferenceToALoadedResourceHoldsIt) {
  auto &engine = PhEngine::instance();
  if (!engine.initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";
  auto *rs = engine.findSubsystem<PhResourceServer>();
  ASSERT_NE(rs, nullptr);
  {
    auto box = rs->create<PhBoxMesh3dResource>("scene3d-held-box");
    ASSERT_NE(box, nullptr);

    PhNode3d node("Box");
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(box));
    node.addComponent(mesh);
    const PhArchive saved = PhScene3dArchive::saveNode(node);

    std::unique_ptr<PhNode3d> loaded(PhScene3dArchive::instantiateNode(saved));
    ASSERT_NE(loaded, nullptr);
    auto *loadedMesh = loaded->getComponent<PhMeshComponent3d>();
    ASSERT_NE(loadedMesh, nullptr);
    const std::shared_ptr<PhMesh3dResource> held = loadedMesh->mesh().shared();
    ASSERT_EQ(held.get(), box.get());
    EXPECT_GT(held.use_count(), 0);
    EXPECT_FALSE(std::weak_ptr<PhMesh3dResource>(held).expired());
  }
  rs->destroy("scene3d-held-box");
  // Not left to the static destructor: plugins' globals are gone by then.
  engine.finalize();
}
