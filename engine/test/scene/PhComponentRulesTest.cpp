#include <PhCameraComponent3d.hpp>
#include <PhComponentRules.hpp>
#include <PhMaterialProvider2d.hpp>
#include <PhMediaPlayerComponent2d.hpp>
#include <PhNode2d.hpp>
#include <PhNode3d.hpp>
#include <PhProjectorComponent3d.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhShapeProvider2d.hpp>
#include <PhSpriteComponent2d.hpp>
#include <PhTextComponent2d.hpp>
#include <PhTextureProvider2d.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVectorShapeComponent2d.hpp>
#include <PhWarpComponent2d.hpp>
#include <gtest/gtest.h>
#include <memory>

// A node resolves one component per provider interface (getComponent<T> returns
// the first match), so a second one must be rejected rather than sit on the
// node being silently ignored.
TEST(PhComponentRulesTest, ShapeProvidersExcludeEachOther) {
  PhNode2d node("Node");
  node.addComponent(std::make_shared<PhWarpComponent2d>());
  ASSERT_EQ(node.getComponentCount(), 1u);

  EXPECT_EQ(node.componentConflict("PhVectorShapeComponent2d"),
            "PhWarpComponent2d");
  node.addComponent(std::make_shared<PhVectorShapeComponent2d>());
  EXPECT_EQ(node.getComponentCount(), 1u);
  EXPECT_NE(node.getComponent<PhWarpComponent2d>(), nullptr);
  EXPECT_EQ(node.getComponent<PhVectorShapeComponent2d>(), nullptr);

  // Text is a shape provider too, so it is refused for the same reason.
  EXPECT_EQ(node.componentConflict("PhTextComponent2d"), "PhWarpComponent2d");
}

TEST(PhComponentRulesTest, TextureProvidersExcludeEachOther) {
  PhNode2d node("Node");
  node.addComponent(std::make_shared<PhSpriteComponent2d>());

  EXPECT_EQ(node.componentConflict("PhMediaPlayerComponent2d"),
            "PhSpriteComponent2d");
  node.addComponent(std::make_shared<PhMediaPlayerComponent2d>());
  EXPECT_EQ(node.getComponentCount(), 1u);
}

// A sprite (texture) under a warp (shape) is the intended composition: they
// answer different lookups, so they must still coexist.
TEST(PhComponentRulesTest, DifferentRolesCoexist) {
  PhNode2d node("Node");
  node.addComponent(std::make_shared<PhSpriteComponent2d>());
  node.addComponent(std::make_shared<PhWarpComponent2d>());
  node.addComponent(std::make_shared<PhRendererComponent2d>());

  EXPECT_EQ(node.getComponentCount(), 3u);
  EXPECT_NE(node.getComponent<PhTextureProvider2d>(), nullptr);
  EXPECT_NE(node.getComponent<PhShapeProvider2d>(), nullptr);
}

TEST(PhComponentRulesTest, UniqueRejectsASecondOfTheSameType) {
  PhNode3d node("Node");
  node.addComponent(std::make_shared<PhCameraComponent3d>());

  EXPECT_EQ(node.componentConflict("PhCameraComponent3d"),
            "PhCameraComponent3d");
  node.addComponent(std::make_shared<PhCameraComponent3d>());
  EXPECT_EQ(node.getComponentCount(), 1u);
}

TEST(PhComponentRulesTest, UnconstrainedComponentsStack) {
  PhNode3d node("Node");
  node.addComponent(std::make_shared<PhProjectorComponent3d>());
  node.addComponent(std::make_shared<PhProjectorComponent3d>());

  EXPECT_TRUE(node.componentConflict("PhProjectorComponent3d").empty());
  EXPECT_EQ(node.getComponentCount(), 2u);
}

TEST(PhComponentRulesTest, RolesComeFromTheProviderConstants) {
  auto *vectorShape = PhTypeRegistry::getTypeByName("PhVectorShapeComponent2d");
  ASSERT_NE(vectorShape, nullptr);

  // A component filling several roles declares them all, and conflicts on any.
  const auto roles = phComponentRoles(vectorShape);
  EXPECT_NE(std::find(roles.begin(), roles.end(), PhShapeProvider2d::Role),
            roles.end());
  EXPECT_NE(std::find(roles.begin(), roles.end(), PhMaterialProvider2d::Role),
            roles.end());

  // An unconstrained type declares none.
  EXPECT_TRUE(
      phComponentRoles(PhTypeRegistry::getTypeByName("PhRendererComponent2d"))
          .empty());
  EXPECT_TRUE(phComponentRoles(nullptr).empty());
}
