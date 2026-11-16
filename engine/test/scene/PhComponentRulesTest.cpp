#include <reflection/PhMeta.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <scene/PhComponentRules.hpp>
#include <scene/PhObjectPreset.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhMaterialProvider2d.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeEditLayerComponent.hpp>
#include <scene/composite/components/PhShapeProvider2d.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextureProvider2d.hpp>
#include <scene/composite/components/PhVectorShapeLayerComponent.hpp>
#include <scene/composite/components/PhWarpLayerComponent.hpp>

#include <memory>
#include <string>
#include <utility>

#include <gtest/gtest.h>

// A node resolves one component per provider interface (getComponent<T> returns
// the first match), so a second one must be rejected rather than sit on the
// node being silently ignored.
TEST(PhComponentRulesTest, ShapeProvidersExcludeEachOther) {
  PhLayer node("Node");
  node.addComponent(std::make_shared<PhWarpLayerComponent>());
  ASSERT_EQ(node.getComponentCount(), 1u);

  EXPECT_EQ(node.componentConflict("VectorShapeLayerComponent"),
            "WarpLayerComponent");
  node.addComponent(std::make_shared<PhVectorShapeLayerComponent>());
  EXPECT_EQ(node.getComponentCount(), 1u);
  EXPECT_NE(node.getComponent<PhWarpLayerComponent>(), nullptr);
  EXPECT_EQ(node.getComponent<PhVectorShapeLayerComponent>(), nullptr);

  // Text is a shape provider too, so it is refused for the same reason.
  EXPECT_EQ(node.componentConflict("TextLayerComponent"), "WarpLayerComponent");
}

TEST(PhComponentRulesTest, TextureProvidersExcludeEachOther) {
  PhLayer node("Node");
  node.addComponent(std::make_shared<PhSpriteLayerComponent>());

  EXPECT_EQ(node.componentConflict("MediaPlayerLayerComponent"),
            "SpriteLayerComponent");
  node.addComponent(std::make_shared<PhMediaPlayerLayerComponent>());
  EXPECT_EQ(node.getComponentCount(), 1u);
}

// A sprite (texture) under a warp (shape) is the intended composition: they
// answer different lookups, so they must still coexist.
TEST(PhComponentRulesTest, DifferentRolesCoexist) {
  PhLayer node("Node");
  node.addComponent(std::make_shared<PhSpriteLayerComponent>());
  node.addComponent(std::make_shared<PhWarpLayerComponent>());
  node.addComponent(std::make_shared<PhRendererLayerComponent>());

  EXPECT_EQ(node.getComponentCount(), 3u);
  EXPECT_NE(node.getComponent<PhTextureProvider2d>(), nullptr);
  EXPECT_NE(node.getComponent<PhShapeProvider2d>(), nullptr);
}

TEST(PhComponentRulesTest, UniqueRejectsASecondOfTheSameType) {
  PhNode3d node("Node");
  node.addComponent(std::make_shared<PhCameraComponent3d>());

  EXPECT_EQ(node.componentConflict("CameraComponent3d"), "CameraComponent3d");
  node.addComponent(std::make_shared<PhCameraComponent3d>());
  EXPECT_EQ(node.getComponentCount(), 1u);
}

TEST(PhComponentRulesTest, UnconstrainedComponentsStack) {
  PhNode3d node("Node");
  node.addComponent(std::make_shared<PhProjectorComponent3d>());
  node.addComponent(std::make_shared<PhProjectorComponent3d>());

  EXPECT_TRUE(node.componentConflict("ProjectorComponent3d").empty());
  EXPECT_EQ(node.getComponentCount(), 2u);
}

// The viewport's Edit mode resolves its overlay from the node instead of from
// the chosen tool, so every editable shape provider has to name one and that
// name has to build something the viewport can drive.
TEST(PhComponentRulesTest, ShapeProvidersNameTheirEditor) {
  for (const auto &[provider, editor] :
       std::vector<std::pair<std::string, std::string>>{
           {"WarpLayerComponent", "WarpEditLayerComponent"},
           {"VectorShapeLayerComponent", "VectorShapeEditLayerComponent"}}) {
    auto *providerType = PhTypeRegistry::getTypeByName(provider);
    ASSERT_NE(providerType, nullptr) << provider;
    EXPECT_EQ(phEditComponentFor(providerType), editor);

    auto instance = std::dynamic_pointer_cast<PhShapeEditLayerComponent>(
        phCreateComponentInstance<PhLayerComponent>(editor));
    ASSERT_NE(instance, nullptr) << editor;
    // Detached from any node it has nothing to edit and stays inert.
    EXPECT_FALSE(instance->hasTarget());
    EXPECT_FALSE(instance->isDragging());
  }

  // A provider with no viewport editing declares none.
  EXPECT_TRUE(
      phEditComponentFor(PhTypeRegistry::getTypeByName("SpriteLayerComponent"))
          .empty());
  EXPECT_TRUE(phEditComponentFor(nullptr).empty());
}

// Overlays are reflected so Edit mode can build them by name, but they must
// never show up as something the user adds by hand.
TEST(PhComponentRulesTest, EditorOverlaysAreNotUserAddable) {
  for (const char *name :
       {"WarpEditLayerComponent", "VectorShapeEditLayerComponent"}) {
    auto *type = PhTypeRegistry::getTypeByName(name);
    ASSERT_NE(type, nullptr) << name;
    EXPECT_GT(type->getConstructorCount(), 0u) << name;
    EXPECT_TRUE(type->metaBool(PhMeta::EditorOnly)) << name;
  }
  EXPECT_FALSE(PhTypeRegistry::getTypeByName("WarpLayerComponent")
                   ->metaBool(PhMeta::EditorOnly));
}

// The editor attaches one overlay at a time, so it must be able to sit on the
// same node as the shape it edits without tripping the exclusivity rules.
TEST(PhComponentRulesTest, AnEditorOverlayAttachesToItsTarget) {
  PhLayer node("Node");
  node.addComponent(std::make_shared<PhWarpLayerComponent>());

  auto editor = std::dynamic_pointer_cast<PhShapeEditLayerComponent>(
      phCreateComponentInstance<PhLayerComponent>(phEditComponentFor(
          PhTypeRegistry::getTypeByName("WarpLayerComponent"))));
  ASSERT_NE(editor, nullptr);
  node.addComponent(editor);

  EXPECT_EQ(node.getComponentCount(), 2u);
  EXPECT_TRUE(editor->hasTarget());
}

TEST(PhComponentRulesTest, RolesComeFromTheProviderConstants) {
  auto *vectorShape =
      PhTypeRegistry::getTypeByName("VectorShapeLayerComponent");
  ASSERT_NE(vectorShape, nullptr);

  // A component filling several roles declares them all, and conflicts on any.
  const auto roles = phComponentRoles(vectorShape);
  EXPECT_NE(std::find(roles.begin(), roles.end(), PhShapeProvider2d::Role),
            roles.end());
  EXPECT_NE(std::find(roles.begin(), roles.end(), PhMaterialProvider2d::Role),
            roles.end());

  // An unconstrained type declares none.
  EXPECT_TRUE(
      phComponentRoles(PhTypeRegistry::getTypeByName("RendererLayerComponent"))
          .empty());
  EXPECT_TRUE(phComponentRoles(nullptr).empty());
}
