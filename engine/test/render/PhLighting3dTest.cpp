#include <math/PhQuaternion.hpp>
#include <math/PhTransform.hpp>
#include <reflection/PhEnumInfo.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <render/PhLighting3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>

#include <cmath>
#include <memory>
#include <numbers>

#include <gtest/gtest.h>

namespace {

PhLightComponent3d *addLight(PhNode3d *node,
                             PhLightComponent3d::LightType type) {
  auto light = std::make_shared<PhLightComponent3d>();
  light->setLightType(type);
  node->addComponent(light);
  return light.get();
}

} // namespace

// ============================================================================
// Render data
// ============================================================================

TEST(PhLighting3dTest, DirectionalTakesNodeForwardAxis) {
  PhScene3d scene;
  auto *node = scene.createNode("Sun");
  auto *light = addLight(node, PhLightComponent3d::LightType::Directional);
  light->setColor(PhColor(1.0f, 0.5f, 0.25f, 1.0f));
  light->setIntensity(3.0f);

  // Yaw 90 degrees about Y: forward (+Z) swings onto +X.
  node->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitY(), std::numbers::pi_v<float> / 2.0f));

  PhLightRenderData data;
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_EQ(data.kind, PhLightKind::Directional);
  EXPECT_NEAR(data.direction.x(), 1.0f, 1e-4f);
  EXPECT_NEAR(data.direction.y(), 0.0f, 1e-4f);
  EXPECT_NEAR(data.direction.z(), 0.0f, 1e-4f);
  EXPECT_FLOAT_EQ(data.intensity, 3.0f);
  EXPECT_FLOAT_EQ(data.color.g, 0.5f);
}

TEST(PhLighting3dTest, PointTakesWorldPosition) {
  PhScene3d scene;
  auto *parent = scene.createNode("Rig");
  parent->transform().setPosition(PhVector3f(1.0f, 2.0f, 3.0f));
  auto *node = scene.createNode("Bulb");
  node->moveTo(*parent);
  node->transform().setPosition(PhVector3f(0.0f, 1.0f, 0.0f));

  auto *light = addLight(node, PhLightComponent3d::LightType::Point);
  light->setRange(7.5f);

  PhLightRenderData data;
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_EQ(data.kind, PhLightKind::Point);
  EXPECT_NEAR(data.position.x(), 1.0f, 1e-4f);
  EXPECT_NEAR(data.position.y(), 3.0f, 1e-4f);
  EXPECT_NEAR(data.position.z(), 3.0f, 1e-4f);
  EXPECT_FLOAT_EQ(data.range, 7.5f);
}

TEST(PhLighting3dTest, SpotConeConvertsToCosines) {
  PhScene3d scene;
  auto *node = scene.createNode("Spot");
  auto *light = addLight(node, PhLightComponent3d::LightType::Spot);
  light->setSpotAngle(60.0f);
  light->setInnerSpotAngle(30.0f);

  PhLightRenderData data;
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_EQ(data.kind, PhLightKind::Spot);
  EXPECT_NEAR(data.cosOuter, 0.5f, 1e-4f);
  EXPECT_NEAR(data.cosInner, std::sqrt(3.0f) / 2.0f, 1e-4f);
  // A wider inner cone than outer would invert the falloff; it is clamped.
  light->setInnerSpotAngle(80.0f);
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_NEAR(data.cosInner, data.cosOuter, 1e-4f);
}

// Its size is under the node's scale, and the way it shines is square to it.
TEST(PhLighting3dTest, AreaLightsTakeTheirSurfaceFromTheNode) {
  PhScene3d scene;
  auto *node = scene.createNode("Panel");
  node->transform().setScale(PhVector3f(2.0f, 1.0f, 5.0f));
  node->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitY(), std::numbers::pi_v<float> / 2.0f));
  auto *light = addLight(node, PhLightComponent3d::LightType::Rectangle);
  light->setAreaWidth(3.0f);
  light->setAreaHeight(0.5f);
  light->setTwoSided(true);

  PhLightRenderData data;
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_EQ(data.kind, PhLightKind::Rectangle);
  EXPECT_TRUE(data.twoSided);
  EXPECT_NEAR(data.direction.x(), 1.0f, 1e-4f);
  EXPECT_NEAR(data.halfAcross.norm(), 3.0f, 1e-4f);
  EXPECT_NEAR(data.halfAcross.dot(data.direction), 0.0f, 1e-4f);
  EXPECT_NEAR(data.halfUp.y(), 0.25f, 1e-4f);
  EXPECT_NEAR(phLightArea(data), 3.0f, 1e-4f);

  light->setLightType(PhLightComponent3d::LightType::Disk);
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_EQ(data.kind, PhLightKind::Disk);
  EXPECT_NEAR(phLightArea(data), 3.0f * std::numbers::pi_v<float> / 4.0f,
              1e-4f);
  EXPECT_NEAR(phLightRim(data), 3.0f, 1e-4f);
  // It has a map of every way from it, a point light's.
  EXPECT_EQ(light->depthMapCount(), PH_POINT_SHADOW_FACES);
  PhMatrix4f view;
  EXPECT_TRUE(light->getDepthMapMatrix(PhAABB(), 5, view));

  light->setAreaHeight(0.0f);
  EXPECT_FALSE(light->getLightData(data));
}

TEST(PhLighting3dTest, ContributesNothingWhenItCannotLight) {
  PhScene3d scene;
  auto *node = scene.createNode("Dark");
  auto *light = addLight(node, PhLightComponent3d::LightType::Directional);

  PhLightRenderData data;
  light->setIntensity(0.0f);
  EXPECT_FALSE(light->getLightData(data));

  light->setIntensity(1.0f);
  light->setLightType(PhLightComponent3d::LightType::Point);
  light->setRange(0.0f);
  EXPECT_FALSE(light->getLightData(data));
}

// ============================================================================
// Scene collection
// ============================================================================

TEST(PhLighting3dTest, CollectsEnabledLightsInDocumentOrder) {
  PhScene3d scene;
  auto *first = addLight(scene.createNode("A"),
                         PhLightComponent3d::LightType::Directional);
  auto *nested = scene.createNode("B");
  auto *second = addLight(nested, PhLightComponent3d::LightType::Point);

  auto lights = scene.lights();
  ASSERT_EQ(lights.size(), 2u);
  EXPECT_EQ(lights[0], first);
  EXPECT_EQ(lights[1], second);

  // A disabled component and an inactive node both drop out.
  second->setEnabled(false);
  EXPECT_EQ(scene.lights().size(), 1u);
  second->setEnabled(true);
  nested->setActive(false);
  EXPECT_EQ(scene.lights().size(), 1u);
}

TEST(PhLighting3dTest, EditorOnlyLightsStayOutOfRuntime) {
  PhScene3d scene;
  auto *node = scene.createNode("Helper");
  node->setFlag(PhNodeFlag::EditorOnly, true);
  addLight(node, PhLightComponent3d::LightType::Directional);

  EXPECT_TRUE(scene.lights().empty());
}

// ============================================================================
// Editor surface
// ============================================================================

// The property panel shows a dropdown for a property that holds an enum.
TEST(PhLighting3dTest, LightTypeIsExposedAsAnEnum) {
  auto *type = PhTypeRegistry::findType("LightComponent3d");
  ASSERT_NE(type, nullptr);
  auto *property = type->findProperty("lightType");
  ASSERT_NE(property, nullptr);

  auto *enumInfo = property->enumInfo();
  ASSERT_NE(enumInfo, nullptr)
      << "without this the panel renders lightType as a plain integer";

  // The names the dropdown will list, and the values they map to.
  EXPECT_EQ(enumInfo->fromString("Directional"),
            static_cast<int64_t>(PhLightComponent3d::LightType::Directional));
  EXPECT_EQ(enumInfo->fromString("Point"),
            static_cast<int64_t>(PhLightComponent3d::LightType::Point));
  EXPECT_EQ(enumInfo->fromString("Spot"),
            static_cast<int64_t>(PhLightComponent3d::LightType::Spot));
  EXPECT_EQ(enumInfo->fromString("Rectangle"),
            static_cast<int64_t>(PhLightComponent3d::LightType::Rectangle));
  EXPECT_EQ(enumInfo->fromString("Disk"),
            static_cast<int64_t>(PhLightComponent3d::LightType::Disk));
}

// ============================================================================
// Uniform packing
// ============================================================================

TEST(PhLighting3dTest, PacksLightsIntoUniformBlock) {
  PhFrameLighting lighting;
  lighting.ambient = PhColor(0.1f, 0.2f, 0.3f, 1.0f);

  PhLightRenderData spot;
  spot.kind = PhLightKind::Spot;
  spot.position = PhVector3f(1.0f, 2.0f, 3.0f);
  spot.direction = PhVector3f(0.0f, -1.0f, 0.0f);
  spot.color = PhColor(0.5f, 0.6f, 0.7f, 1.0f);
  spot.intensity = 4.0f;
  spot.range = 12.0f;
  spot.cosOuter = 0.5f;
  spot.cosInner = 0.9f;
  lighting.lights.push_back(spot);

  PhLightUniformBlock block{};
  phPackLighting(&lighting, block);

  EXPECT_EQ(block.count[0], 1);
  EXPECT_FLOAT_EQ(block.ambient[2], 0.3f);
  EXPECT_FLOAT_EQ(block.positionRange[0][0], 1.0f);
  EXPECT_FLOAT_EQ(block.positionRange[0][3], 12.0f);
  EXPECT_FLOAT_EQ(block.directionKind[0][1], -1.0f);
  EXPECT_FLOAT_EQ(block.directionKind[0][3],
                  static_cast<float>(PhLightKind::Spot));
  EXPECT_FLOAT_EQ(block.colorIntensity[0][3], 4.0f);
  EXPECT_FLOAT_EQ(block.spot[0][0], 0.5f);
  EXPECT_FLOAT_EQ(block.spot[0][1], 0.9f);
}

// Each point of a surface has its share of the intensity.
TEST(PhLighting3dTest, PacksTheSurfaceOfAnAreaLight) {
  PhFrameLighting lighting;
  PhLightRenderData panel;
  panel.kind = PhLightKind::Rectangle;
  panel.direction = PhVector3f(0.0f, -1.0f, 0.0f);
  panel.halfAcross = PhVector3f(2.0f, 0.0f, 0.0f);
  panel.halfUp = PhVector3f(0.0f, 0.0f, 1.5f);
  panel.intensity = 24.0f;
  panel.twoSided = true;
  lighting.lights.push_back(panel);
  PhLightUniformBlock block{};
  phPackLighting(&lighting, block);
  EXPECT_FLOAT_EQ(block.colorIntensity[0][3], 2.0f);
  EXPECT_FLOAT_EQ(block.spot[0][0], 1.0f);
  EXPECT_FLOAT_EQ(block.spot[0][1], 2.5f);
  EXPECT_FLOAT_EQ(block.frustum[0][0], 2.0f);
  EXPECT_FLOAT_EQ(block.frustum[0][6], 1.5f);
}

TEST(PhLighting3dTest, PackingCapsAtMaxLights) {
  PhFrameLighting lighting;
  lighting.lights.resize(PhFrameLighting::MaxLights + 4);

  PhLightUniformBlock block{};
  phPackLighting(&lighting, block);
  EXPECT_EQ(block.count[0], static_cast<int32_t>(PhFrameLighting::MaxLights));
}

// Without a texture there is none: the shader goes by the size alone.
TEST(PhLighting3dTest, PacksOcclusionOnlyWithItsTexture) {
  PhOcclusionRenderData occlusion;
  occlusion.width = 640;
  occlusion.height = 480;
  PhFrameLighting lighting;
  lighting.occlusion = &occlusion;
  PhLightUniformBlock block{};
  phPackLighting(&lighting, block);
  EXPECT_FLOAT_EQ(block.occlusionParams[0], 0.0f);
}

// A sky has no walls; of a room the shader is told where they are.
TEST(PhLighting3dTest, PacksTheWallsOfARoomOnly) {
  int maps = 0; // told apart from none, never read
  PhEnvironmentRenderData environment;
  environment.irradiance = reinterpret_cast<PhGpuTexture *>(&maps);
  environment.reflection = reinterpret_cast<PhGpuTexture *>(&maps);
  environment.mapSampler = reinterpret_cast<PhGpuSampler *>(&maps);
  environment.toBox(0, 3) = 7.0f;
  environment.takenAt = {1.0f, 2.0f, 3.0f};
  PhFrameLighting lighting;
  lighting.environment = &environment;
  PhLightUniformBlock block{};
  phPackLighting(&lighting, block);
  EXPECT_FLOAT_EQ(block.environment[3], 1.0f);
  EXPECT_FLOAT_EQ(block.environmentRoom[3][3], 0.0f);

  environment.isRoom = true;
  phPackLighting(&lighting, block);
  EXPECT_FLOAT_EQ(block.environmentRoom[0][0], 1.0f);
  EXPECT_FLOAT_EQ(block.environmentRoom[0][3], 7.0f);
  EXPECT_FLOAT_EQ(block.environmentRoom[3][1], 2.0f);
  EXPECT_FLOAT_EQ(block.environmentRoom[3][3], 1.0f);
}

TEST(PhLighting3dTest, NullLightingPacksAsUnlit) {
  PhLightUniformBlock block{};
  block.count[0] = 5;
  block.ambient[0] = 1.0f;

  phPackLighting(nullptr, block);
  EXPECT_EQ(block.count[0], 0);
  EXPECT_FLOAT_EQ(block.ambient[0], 0.0f);
}
