#include <math/PhProjection3d.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhTransform.hpp>
#include <reflection/PhEnumInfo.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <render/PhLightBuffer.hpp>
#include <render/PhLighting3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <memory>
#include <numbers>
#include <random>
#include <span>
#include <vector>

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

TEST(PhLighting3dTest, PacksALight) {
  PhLightRenderData spot;
  spot.kind = PhLightKind::Spot;
  spot.position = PhVector3f(1.0f, 2.0f, 3.0f);
  spot.direction = PhVector3f(0.0f, -1.0f, 0.0f);
  spot.color = PhColor(0.5f, 0.6f, 0.7f, 1.0f);
  spot.intensity = 4.0f;
  spot.range = 12.0f;
  spot.cosOuter = 0.5f;
  spot.cosInner = 0.9f;

  const PhPackedLight packed = phPackLight(spot);
  EXPECT_FLOAT_EQ(packed.positionRange[0], 1.0f);
  EXPECT_FLOAT_EQ(packed.positionRange[3], 12.0f);
  EXPECT_FLOAT_EQ(packed.directionKind[1], -1.0f);
  EXPECT_FLOAT_EQ(packed.directionKind[3],
                  static_cast<float>(PhLightKind::Spot));
  EXPECT_FLOAT_EQ(packed.colorIntensity[3], 4.0f);
  EXPECT_FLOAT_EQ(packed.spot[0], 0.5f);
  EXPECT_FLOAT_EQ(packed.spot[1], 0.9f);
}

// Each point of a surface has its share of the intensity.
TEST(PhLighting3dTest, PacksTheSurfaceOfAnAreaLight) {
  PhLightRenderData panel;
  panel.kind = PhLightKind::Rectangle;
  panel.direction = PhVector3f(0.0f, -1.0f, 0.0f);
  panel.halfAcross = PhVector3f(2.0f, 0.0f, 0.0f);
  panel.halfUp = PhVector3f(0.0f, 0.0f, 1.5f);
  panel.intensity = 24.0f;
  panel.twoSided = true;
  const PhPackedLight packed = phPackLight(panel);
  EXPECT_FLOAT_EQ(packed.colorIntensity[3], 2.0f);
  EXPECT_FLOAT_EQ(packed.spot[0], 1.0f);
  EXPECT_FLOAT_EQ(packed.spot[1], 2.5f);
  EXPECT_FLOAT_EQ(packed.frustum[0], 2.0f);
  EXPECT_FLOAT_EQ(packed.frustum[6], 1.5f);
}

// No shader looks for a light that is not in the buffer, however many are said
// to be there.
TEST(PhLighting3dTest, PacksTheLightsThatReach) {
  const std::vector<PhLightRenderData> lights(PhFrameLighting::MaxLights + 4);
  int there = 0; // told apart from none, never read
  PhFrameLighting lighting;
  lighting.lights = std::span(lights).first(40);
  PhLightUniformBlock block{};
  phPackLighting(&lighting, block);
  EXPECT_EQ(block.count[0], 0);
  EXPECT_EQ(block.reaching[0][0], 0u);

  lighting.lightBuffer = reinterpret_cast<PhGpuBuffer *>(&there);
  lighting.reaching[0] = 0xfffffffeu;
  phPackLighting(&lighting, block);
  EXPECT_EQ(block.count[0], 40);
  EXPECT_EQ(block.count[1], 2);
  EXPECT_EQ(block.count[2], 40 * int(sizeof(PhPackedLight)));
  EXPECT_EQ(block.count[3], 0);
  EXPECT_EQ(block.reaching[0][0], 0xfffffffeu);
  EXPECT_EQ(block.reaching[0][1], 0xffu);
  EXPECT_EQ(block.reaching[0][2], 0u);

  lighting.lights = lights;
  phPackLighting(&lighting, block);
  EXPECT_EQ(block.count[0], static_cast<int32_t>(PhFrameLighting::MaxLights));
  EXPECT_EQ(block.reaching[1][3], 0xffffffffu);
}

namespace {

bool holds(const PhLightMask &mask, size_t i) {
  return (mask[i / 32] >> (i % 32)) & 1u;
}

int countOf(const PhLightMask &mask) {
  int count = 0;
  for (const uint32_t word : mask)
    count += std::popcount(word);
  return count;
}

} // namespace

// Nothing lights beyond its reach, and a cone's ball is no larger than its
// range.
TEST(PhLighting3dTest, WhatALightReachesIsInItsBall) {
  std::mt19937 random(7);
  std::uniform_real_distribution<float> any(-1.0f, 1.0f);
  for (const float degrees : {5.0f, 30.0f, 44.0f, 46.0f, 70.0f, 89.0f}) {
    PhLightRenderData spot;
    spot.kind = PhLightKind::Spot;
    spot.position = {1.0f, 2.0f, 3.0f};
    spot.direction = PhVector3f(0.3f, -1.0f, 0.2f).normalized();
    spot.range = 8.0f;
    spot.cosOuter = std::cos(degrees * std::numbers::pi_v<float> / 180.0f);
    const PhLightReach reach = phLightReach(spot);
    EXPECT_LE(reach.radius, 8.0f);
    int inside = 0;
    for (int i = 0; i < 20000; ++i) {
      const PhVector3f off(any(random) * 8.0f, any(random) * 8.0f,
                           any(random) * 8.0f);
      if (off.norm() > 8.0f ||
          off.normalized().dot(spot.direction) < spot.cosOuter)
        continue;
      ++inside;
      ASSERT_LE((spot.position + off - reach.middle).norm(),
                reach.radius * 1.0001f)
          << degrees;
    }
    EXPECT_GT(inside, 5);
  }
  EXPECT_LT(phLightReach({}).radius, 0.0f) << "a directional one has no end";
}

// Whatever the view: no light is missed where it shines, and most are not asked
// where they do not.
TEST(PhLighting3dTest, TheGridFindsTheLightsOfAPlace) {
  std::mt19937 random(11);
  std::uniform_real_distribution<float> any(-1.0f, 1.0f);
  std::vector<PhLightRenderData> lights(PhFrameLighting::MaxLights);
  for (size_t i = 0; i < lights.size(); ++i) {
    PhLightRenderData &light = lights[i];
    light.kind = i == 5       ? PhLightKind::Directional
                 : i % 3 == 0 ? PhLightKind::Spot
                 : i % 7 == 0 ? PhLightKind::Rectangle
                              : PhLightKind::Point;
    light.position = {any(random) * 30.0f, any(random) * 10.0f,
                      any(random) * 30.0f};
    light.direction =
        PhVector3f(any(random), any(random), any(random)).normalized();
    light.range = 1.0f + 2.0f * (any(random) + 1.0f);
    light.cosOuter = 0.5f + 0.45f * any(random);
  }
  PhTransformf eye;
  eye.setPosition({4.0f, 3.0f, -20.0f});
  eye.setRotation(PhQuaternionf::lookAt(
      PhVector3f(0.1f, -0.2f, 1.0f).normalized(), PhVector3f(0, 1, 0)));
  const PhMatrix4f view = PhProjection3d::getGpuViewMatrix(eye.toMatrix());
  PhProjection3d projections[2];
  projections[0].setPerspective(60.0f, 1.6f, 0.05f, 500.0f);
  projections[1].setOrthographic(-12.0f, 12.0f, -8.0f, 8.0f, 0.05f, 200.0f);
  for (const PhProjection3d &projection : projections) {
    const PhMatrix4f seenBy = projection.matrix() * view;
    const PhLightGrid grid(lights, seenBy);
    ASSERT_EQ(grid.masks().size(), 3 * PhLightGrid::Parts);
    int places = 0;
    double asked = 0.0;
    for (int n = 0; n < 200000; ++n) {
      const PhVector3f place(any(random) * 35.0f, any(random) * 14.0f,
                             any(random) * 35.0f);
      const auto clip =
          seenBy * PhVector4f(place.x(), place.y(), place.z(), 1.0f);
      if (clip(3) <= 0.0f || std::abs(clip(0)) >= clip(3) ||
          std::abs(clip(1)) >= clip(3) || clip(2) < 0.0f)
        continue;
      ++places;
      const PhLightMask found = grid.at(place);
      asked += countOf(found);
      for (size_t i = 0; i < lights.size(); ++i) {
        const PhLightReach reach = phLightReach(lights[i]);
        if (reach.radius < 0.0f ||
            (place - reach.middle).norm() < reach.radius) {
          ASSERT_TRUE(holds(found, i)) << "light " << i << " at place " << n;
        }
      }
    }
    EXPECT_GT(places, 5000);
    EXPECT_LT(asked / places, 60.0);
  }
}

// Of those behind the eye none is asked, and one it stands in is by all.
TEST(PhLighting3dTest, TheGridKnowsWhatIsBehindTheEye) {
  std::vector<PhLightRenderData> lights(2);
  for (PhLightRenderData &light : lights) {
    light.kind = PhLightKind::Point;
    light.range = 2.0f;
  }
  lights[0].position = {0.0f, 0.0f, -5.0f};
  lights[1].position = {0.0f, 0.0f, -0.5f};
  PhProjection3d projection;
  projection.setPerspective(60.0f, 1.0f, 0.05f, 100.0f);
  const PhLightGrid grid(
      lights, projection.matrix() *
                  PhProjection3d::getGpuViewMatrix(PhMatrix4f::Identity()));
  const PhLightMask here = grid.at({0.0f, 0.0f, 0.5f});
  EXPECT_FALSE(holds(here, 0));
  EXPECT_TRUE(holds(here, 1));
  EXPECT_FALSE(holds(grid.at({0.0f, 0.0f, 50.0f}), 0));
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

// ============================================================================
// Cascades
// ============================================================================

namespace {

struct CascadeCase {
  PhMatrix4f whole;
  PhMatrix4f seen;
};

CascadeCase cascadesFrom(const PhVector3f &eye, const PhVector3f &ahead,
                         float bounds = 200.0f) {
  CascadeCase out;
  PhLightRenderData sun;
  sun.kind = PhLightKind::Directional;
  sun.direction = PhVector3f(0.4f, -1.0f, 0.3f).normalized();
  PhAABB all;
  all.expand(PhVector3f(-bounds, -2.0f, -bounds));
  all.expand(PhVector3f(bounds, 30.0f, bounds));
  EXPECT_TRUE(phLightViewProjection(sun, all, out.whole));
  PhTransformf from;
  from.setPosition(eye);
  from.setRotation(PhQuaternionf::lookAt(ahead, PhVector3f(0.0f, 1.0f, 0.0f)));
  PhProjection3d lens;
  lens.setPerspective(50.0f, 1.6f, 0.1f, 500.0f);
  out.seen = lens.matrix() * PhProjection3d::getGpuViewMatrix(from.toMatrix());
  return out;
}

} // namespace

// All that is seen, up to where the shadows end, is in one of them, and what is
// near in a finer one.
TEST(PhLighting3dTest, CascadesCoverWhatIsSeen) {
  const PhVector3f eye(3.0f, 1.7f, -8.0f);
  const PhVector3f ahead = PhVector3f(0.3f, -0.1f, 1.0f).normalized();
  const CascadeCase at = cascadesFrom(eye, ahead);
  std::vector<PhMatrix4f> views;
  const PhShadowCascades parts =
      phShadowCascades(at.whole, at.seen, 4, 60.0f, 1024, views);
  ASSERT_EQ(parts.count, 4);
  ASSERT_EQ(views.size(), 4u);
  for (int k = 1; k < 4; ++k)
    EXPECT_LT(parts.parts[k].z(), parts.parts[k - 1].z());
  // Much finer than one map of all, and by far more so near the eye.
  EXPECT_GT(parts.parts[3].z(), 2.5f);
  EXPECT_GT(parts.parts[0].z(), 30.0f);

  const PhMatrix4f back = at.seen.inverse();
  std::mt19937 random(5);
  std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
  for (int i = 0; i < 2000; ++i) {
    const PhVector4f far =
        PhVector4f(back * PhVector4f(unit(random), unit(random), 1.0f, 1.0f));
    const PhVector3f way =
        (PhVector3f(far.x(), far.y(), far.z()) / far.w() - eye);
    const float metres = 0.11f + 59.8f * std::abs(unit(random));
    const PhVector3f place = eye + way * (metres / way.dot(ahead));
    bool isIn = false;
    for (int k = 0; k < 4 && !isIn; ++k) {
      const PhVector4f there = PhVector4f(
          views[k] * PhVector4f(place.x(), place.y(), place.z(), 1.0f));
      isIn = std::abs(there.x()) <= 1.0f && std::abs(there.y()) <= 1.0f;
      // As the shader has it, out of the map of all.
      const PhVector4f all = PhVector4f(
          at.whole * PhVector4f(place.x(), place.y(), place.z(), 1.0f));
      EXPECT_NEAR(all.x() * parts.parts[k].z() + parts.parts[k].x(), there.x(),
                  1e-3f);
      EXPECT_NEAR(all.z(), there.z(), 1e-5f);
    }
    EXPECT_TRUE(isIn) << metres;
  }
}

// What stands still is at the same place within a pixel of its map, wherever
// the eye goes, however it turns and whatever else is in the scene.
TEST(PhLighting3dTest, CascadesMoveByWholePixels) {
  const PhVector4f place(1.234f, 0.5f, 6.789f, 1.0f);
  std::vector<PhMatrix4f> views;
  const auto within = [&](const CascadeCase &at, int k) {
    phShadowCascades(at.whole, at.seen, 3, 40.0f, 1024, views);
    const PhVector4f there = PhVector4f(views[static_cast<size_t>(k)] * place);
    const float x = (there.x() * 0.5f + 0.5f) * 1024.0f;
    const float y = (there.y() * 0.5f + 0.5f) * 1024.0f;
    return PhVector2f(x - std::floor(x), y - std::floor(y));
  };
  const auto apart = [](float a, float b) {
    const float off = std::abs(a - b);
    return std::min(off, 1.0f - off);
  };
  const PhVector3f ahead(0.0f, 0.0f, 1.0f);
  for (int k = 0; k < 3; ++k) {
    const PhVector2f first =
        within(cascadesFrom(PhVector3f(0.0f, 1.0f, 0.0f), ahead), k);
    for (int i = 1; i < 20; ++i) {
      const float t = static_cast<float>(i);
      const PhVector2f moved =
          within(cascadesFrom(PhVector3f(0.0137f * t, 1.0f, 0.21f * t),
                              PhVector3f(0.01f * t, 0.0f, 1.0f).normalized(),
                              200.0f + 3.0f * t),
                 k);
      EXPECT_LT(apart(first.x(), moved.x()), 0.05f) << k << " " << i;
      EXPECT_LT(apart(first.y(), moved.y()), 0.05f) << k << " " << i;
    }
  }
}

// Seen from nowhere there is nothing to part: one map, of all.
TEST(PhLighting3dTest, CascadesOfNoViewAreOfAll) {
  const CascadeCase at =
      cascadesFrom(PhVector3f(0.0f, 1.0f, 0.0f), PhVector3f(0.0f, 0.0f, 1.0f));
  std::vector<PhMatrix4f> views;
  const PhShadowCascades parts = phShadowCascades(
      at.whole, PhMatrix4f(Eigen::Matrix4f::Zero()), 4, 40.0f, 1024, views);
  EXPECT_EQ(parts.count, 1);
  ASSERT_EQ(views.size(), 1u);
  EXPECT_EQ(views[0], at.whole);
}

// Lumens are all of a lamp's light: what the shader has of it, summed over
// every way it goes.
TEST(PhLighting3dTest, LumensAreAllTheLightThereIs) {
  constexpr float kPi = std::numbers::pi_v<float>;
  PhScene3d scene;
  auto *light =
      addLight(scene.createNode("Lamp"), PhLightComponent3d::LightType::Spot);
  light->setUnit(PhLightComponent3d::LightUnit::Lumen);
  light->setIntensity(800.0f);
  light->setSpotAngle(40.0f);
  light->setInnerSpotAngle(25.0f);
  PhLightRenderData data;
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_TRUE(data.isInUnits);
  double lumens = 0.0;
  constexpr int kSteps = 20000;
  for (int i = 0; i < kSteps; ++i) {
    const double angle = (i + 0.5) / kSteps * kPi / 2;
    const double cone = std::clamp((std::cos(angle) - data.cosOuter) /
                                       (data.cosInner - data.cosOuter),
                                   0.0, 1.0);
    lumens += data.intensity * cone * cone * 2.0 * kPi * std::sin(angle) *
              (kPi / 2 / kSteps);
  }
  EXPECT_NEAR(lumens, 800.0, 1.0);

  light->setLightType(PhLightComponent3d::LightType::Point);
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_NEAR(data.intensity, 800.0f / (4.0f * kPi), 1e-3f);
  // A matt surface, and one that shines both ways.
  light->setLightType(PhLightComponent3d::LightType::Rectangle);
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_NEAR(data.intensity, 800.0f / kPi, 1e-3f);
  light->setTwoSided(true);
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_NEAR(data.intensity, 400.0f / kPi, 1e-3f);
  // There is no end to the sun's.
  light->setLightType(PhLightComponent3d::LightType::Directional);
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_FLOAT_EQ(data.intensity, 800.0f);
}

TEST(PhLighting3dTest, WhatIsHotterIsBluer) {
  const auto bright = [](const PhColor &color) {
    return 0.2126f * color.r + 0.7152f * color.g + 0.0722f * color.b;
  };
  float last = 100.0f;
  for (const float kelvin : {1667.0f, 1900.0f, 2700.0f, 3999.0f, 4001.0f,
                             5800.0f, 6500.0f, 10000.0f, 25000.0f}) {
    const PhColor color = phColorOfTemperature(kelvin);
    EXPECT_NEAR(bright(color), 1.0f, 1e-4f) << kelvin;
    EXPECT_GE(color.b, 0.0f) << kelvin;
    const float warmth = color.r / (color.b + 0.01f);
    EXPECT_LT(warmth, last * 1.001f + (last >= 100.0f ? 1e6f : 0.0f)) << kelvin;
    last = warmth;
  }
  // Next to white by day.
  const PhColor day = phColorOfTemperature(6500.0f);
  EXPECT_NEAR(day.r, 1.0f, 0.06f);
  EXPECT_NEAR(day.g, 1.0f, 0.06f);
  EXPECT_NEAR(day.b, 1.0f, 0.06f);

  PhScene3d scene;
  auto *light =
      addLight(scene.createNode("Bulb"), PhLightComponent3d::LightType::Point);
  light->setColor(PhColor(0.5f, 1.0f, 1.0f, 1.0f));
  light->setColorTemperature(2700.0f);
  PhLightRenderData data;
  ASSERT_TRUE(light->getLightData(data));
  EXPECT_EQ(data.color, light->color());
  light->setUseColorTemperature(true);
  ASSERT_TRUE(light->getLightData(data));
  const PhColor glow = phColorOfTemperature(2700.0f);
  EXPECT_FLOAT_EQ(data.color.r, 0.5f * glow.r);
  EXPECT_FLOAT_EQ(data.color.b, glow.b);
}
