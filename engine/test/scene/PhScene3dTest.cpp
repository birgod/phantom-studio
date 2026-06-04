#include <PhCameraComponent3d.hpp>
#include <PhComponent3d.hpp>
#include <PhNode3d.hpp>
#include <PhNodePreset.hpp>
#include <PhReflection.hpp>
#include <PhTransform.hpp>
#include <PhTypeRegistry.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

// ============================================================================
// Test components
// ============================================================================

class CounterComponent : public PhComponent3d {
public:
  int startCount = 0;
  int stopCount = 0;
  int updateCount = 0;
  double lastDelta = 0.0;

protected:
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

// ============================================================================
// PhNode3d: construction & basic state
// ============================================================================

TEST(PhNode3dTest, DefaultName) {
  PhNode3d node;
  // Name defaults to empty or some value — just check it doesn't crash
  EXPECT_NO_THROW(node.getName());
}

TEST(PhNode3dTest, NamedConstruction) {
  PhNode3d node("Player");
  EXPECT_EQ(node.getName(), "Player");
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
  auto child = std::make_unique<PhNode3d>("Child");

  parent.addChild(child.get());

  EXPECT_EQ(parent.getChildCount(), 1u);
  EXPECT_EQ(parent.getChild(0), child.get());
  EXPECT_EQ(child->getParent(), &parent);
}

TEST(PhNode3dTest, RemoveChild) {
  PhNode3d parent;
  auto child = std::make_unique<PhNode3d>("C");

  parent.addChild(child.get());
  EXPECT_EQ(parent.getChildCount(), 1u);

  parent.removeChild(child.get());
  EXPECT_EQ(parent.getChildCount(), 0u);
  EXPECT_EQ(child->getParent(), nullptr);
}

TEST(PhNode3dTest, MultipleChildren) {
  PhNode3d root;
  auto c1 = std::make_unique<PhNode3d>("C1");
  auto c2 = std::make_unique<PhNode3d>("C2");
  auto c3 = std::make_unique<PhNode3d>("C3");

  root.addChild(c1.get());
  root.addChild(c2.get());
  root.addChild(c3.get());

  EXPECT_EQ(root.getChildCount(), 3u);
  EXPECT_EQ(root.getChildren().size(), 3u);
}

TEST(PhNode3dTest, FindChildByName) {
  PhNode3d root;
  auto child = std::make_unique<PhNode3d>("Target");
  root.addChild(child.get());

  EXPECT_EQ(root.findChild("Target"), child.get());
  EXPECT_EQ(root.findChild("Missing"), nullptr);
}

TEST(PhNode3dTest, FindChildRecursive) {
  PhNode3d root;
  auto mid = std::make_unique<PhNode3d>("Mid");
  auto deep = std::make_unique<PhNode3d>("Deep");

  mid->addChild(deep.get());
  root.addChild(mid.get());

  EXPECT_EQ(root.findChild("Deep", true), deep.get());
  EXPECT_EQ(root.findChild("Deep", false), nullptr);
}

TEST(PhNode3dTest, ActiveInHierarchy) {
  PhNode3d parent;
  auto child = std::make_unique<PhNode3d>("Child");
  parent.addChild(child.get());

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

TEST(PhNode3dTest, GetAllComponents) {
  PhNode3d node;
  node.addComponent(std::make_shared<CounterComponent>());
  node.addComponent(std::make_shared<TaggedComponent>("t"));

  EXPECT_EQ(node.getAllComponents().size(), 2u);
}

TEST(PhNode3dTest, GetComponentInChildren) {
  PhNode3d root;
  auto child = std::make_unique<PhNode3d>("Child");
  auto comp = std::make_shared<CounterComponent>();
  child->addComponent(comp);
  root.addChild(child.get());

  auto *found = root.getComponentInChildren<CounterComponent>();
  EXPECT_EQ(found, comp.get());
}

TEST(PhNode3dTest, GetComponentInParent) {
  PhNode3d parent;
  auto child = std::make_unique<PhNode3d>("Child");
  auto comp = std::make_shared<CounterComponent>();
  parent.addComponent(comp);
  parent.addChild(child.get());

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

  node.start();
  EXPECT_EQ(comp->startCount, 1);

  node.stop();
  EXPECT_EQ(comp->stopCount, 1);
}

TEST(PhNode3dTest, UpdatePropagates) {
  PhNode3d node;
  auto comp = std::make_shared<CounterComponent>();
  node.addComponent(comp);

  node.start();
  node.update(0.016);
  node.update(0.016);
  EXPECT_EQ(comp->updateCount, 2);
  EXPECT_DOUBLE_EQ(comp->lastDelta, 0.016);
  node.stop();
}

TEST(PhNode3dTest, LifecyclePropagatestoChildren) {
  PhNode3d root;
  auto child = std::make_unique<PhNode3d>("Child");
  auto comp = std::make_shared<CounterComponent>();
  child->addComponent(comp);
  root.addChild(child.get());

  root.start();
  root.update(0.1);
  root.stop();

  EXPECT_EQ(comp->startCount, 1);
  EXPECT_EQ(comp->updateCount, 1);
  EXPECT_EQ(comp->stopCount, 1);
}

TEST(PhNode3dTest, InactiveNodeSkipsUpdate) {
  PhNode3d node;
  auto comp = std::make_shared<CounterComponent>();
  node.addComponent(comp);
  node.start();

  node.setActive(false);
  node.update(0.016);
  EXPECT_EQ(comp->updateCount, 0);

  node.stop();
}

// ============================================================================
// PhNode3d: tag and layer
// ============================================================================

TEST(PhNode3dTest, TagAndLayer) {
  PhNode3d node;
  node.setTag("Enemy");
  EXPECT_EQ(node.getTag(), "Enemy");

  node.setLayer(0x02);
  EXPECT_EQ(node.getLayer(), 0x02u);
}

TEST(PhNode3dTest, Flags) {
  PhNode3d node;

  EXPECT_EQ(node.getFlags(), 0u);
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
  auto mat = node.getWorldMatrix();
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

  PhVector3f viewPoint =
      camera->getViewMatrix() * PhVector3f(0.0f, 0.0f, 10.0f);
  EXPECT_TRUE(viewPoint.isApprox({0.0f, 0.0f, -10.0f}, 1e-6f));
}

TEST(PhCameraComponent3dTest,
     PerspectiveProjectionMapsNearAndFarToZeroOneDepth) {
  PhCameraComponent3d camera;
  camera.setPerspective(60.0f, 1.0f, 0.1f, 100.0f);

  PhMatrix4f projection = camera.getProjectionMatrix();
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

  PhMatrix4f projection = camera.getProjectionMatrix();
  PhVector4f nearClip =
      PhVector4f(projection * PhVector4f(0.0f, 0.0f, -0.1f, 1.0f));
  PhVector4f farClip =
      PhVector4f(projection * PhVector4f(0.0f, 0.0f, -100.0f, 1.0f));

  EXPECT_NEAR(nearClip.z(), 0.0f, 1e-5f);
  EXPECT_NEAR(farClip.z(), 1.0f, 1e-5f);
}

// ============================================================================
// PhNodePresetRegistry: reflection-driven node presets
// ============================================================================

TEST(PhNodePresetRegistryTest, EnumeratesTaggedComponentTypes) {
  auto *base = PhTypeRegistry::getType<PhComponent3d>();
  auto presets = PhNodePresetRegistry::presets(base);

  const PhNodePreset *camera = nullptr;
  for (const auto &preset : presets) {
    if (preset.componentTypeName == "PhCameraComponent3d")
      camera = &preset;
  }

  ASSERT_NE(camera, nullptr);
  EXPECT_EQ(camera->displayName, "Camera");
  EXPECT_EQ(camera->category, "Rendering");
}

TEST(PhNodePresetRegistryTest, UntaggedComponentsAreExcluded) {
  auto *base = PhTypeRegistry::getType<PhComponent3d>();
  for (const auto &preset : PhNodePresetRegistry::presets(base))
    EXPECT_FALSE(preset.displayName.empty());
}

TEST(PhNodePresetRegistryTest, CreatesComponentInstanceByTypeName) {
  auto component =
      phCreateComponentInstance<PhComponent3d>("PhCameraComponent3d");
  ASSERT_NE(component, nullptr);
  EXPECT_NE(dynamic_cast<PhCameraComponent3d *>(component.get()), nullptr);
}

TEST(PhNodePresetRegistryTest, CreateRejectsUnknownType) {
  EXPECT_EQ(phCreateComponentInstance<PhComponent3d>("NotARealType"), nullptr);
}
