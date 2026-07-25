#include <PhDropServer.hpp>
#include <PhGraphNode.hpp>
#include <PhImageTextureResource.hpp>
#include <PhNode2d.hpp>
#include <PhNode3d.hpp>
#include <PhReflection.hpp>
#include <gtest/gtest.h>
#include <memory>

namespace {

PhDropPayload assetPayload(const char *path, const char *typeName) {
  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Asset;
  payload.path = path;
  payload.typeName = typeName;
  return payload;
}

class DropTestGraphNode : public PhGraphNode {};

} // namespace

PH_REGISTRATION {
  PhType<DropTestGraphNode>("DropTestGraphNode")
      .constructor<>()
      .base_class<PhGraphNode>();
}

// An empty payload is never acceptable, whatever the target.
TEST(PhDropServerTest, RejectsEmptyPayloads) {
  PhDropServer drops;
  drops.initialize();
  const PhDropPayload empty;
  for (auto target : {PhDropTarget::Scene3d, PhDropTarget::Scene2d,
                      PhDropTarget::SceneGraph, PhDropTarget::PropertySlot})
    EXPECT_FALSE(drops.canAccept(target, empty)) << "target accepted nothing";
}

// A reference slot takes a payload whose type matches (or derives from) the
// slot's declared type, and refuses anything else -- the check the drop UI
// previously did not have at all.
TEST(PhDropServerTest, PropertySlotEnforcesItsType) {
  PhDropServer drops;
  drops.initialize();

  PhDropSlot textureSlot;
  textureSlot.acceptedTypeName = "PhTextureResource";

  // Exact type and a subclass both fit.
  EXPECT_TRUE(drops.canAccept(PhDropTarget::PropertySlot,
                              assetPayload("/p/a.asset", "PhTextureResource"),
                              textureSlot));
  EXPECT_TRUE(drops.canAccept(
      PhDropTarget::PropertySlot,
      assetPayload("/p/a.asset", "PhImageTextureResource"), textureSlot));

  // An unrelated resource does not.
  EXPECT_FALSE(drops.canAccept(PhDropTarget::PropertySlot,
                               assetPayload("/p/a.asset", "PhMesh3dResource"),
                               textureSlot));

  // A slot with no declared type accepts anything.
  EXPECT_TRUE(drops.canAccept(PhDropTarget::PropertySlot,
                              assetPayload("/p/a.asset", "PhMesh3dResource")));
}

// Prefabs and containers are what a 3D scene takes by default.
TEST(PhDropServerTest, Scene3dAcceptsPrefabsAndContainers) {
  PhDropServer drops;
  drops.initialize();

  EXPECT_TRUE(drops.canAccept(PhDropTarget::Scene3d,
                              assetPayload("/p/thing.prefab", "")));
  EXPECT_TRUE(drops.canAccept(
      PhDropTarget::Scene3d,
      assetPayload("/p/model.asset", "PhSceneContainer3dResource")));
  EXPECT_FALSE(
      drops.canAccept(PhDropTarget::Scene3d,
                      assetPayload("/p/tex.asset", "PhImageTextureResource")));
}

// A 2D scene takes textures (they become sprites) and prefabs.
TEST(PhDropServerTest, Scene2dAcceptsTextures) {
  PhDropServer drops;
  drops.initialize();

  EXPECT_TRUE(
      drops.canAccept(PhDropTarget::Scene2d,
                      assetPayload("/p/tex.asset", "PhImageTextureResource")));
  EXPECT_TRUE(drops.canAccept(PhDropTarget::Scene2d,
                              assetPayload("/p/thing.prefab", "")));
  EXPECT_FALSE(drops.canAccept(
      PhDropTarget::Scene2d,
      assetPayload("/p/model.asset", "PhSceneContainer3dResource")));
}

// Registering a factory for a base type makes every subclass droppable, and a
// plugin's registration is what turns a target on.
TEST(PhDropServerTest, RegisteredFactoryEnablesATypeThroughItsBase) {
  PhDropServer drops;
  drops.initialize();

  const PhDropPayload payload =
      assetPayload("/p/mesh.asset", "PhImageTextureResource");
  EXPECT_FALSE(drops.canAccept(PhDropTarget::Scene3d, payload));

  drops.register3d("PhTextureResource",
                   [](const PhDropPayload &, PhDropServer &) -> PhNode3d * {
                     return new PhNode3d("from-factory");
                   });
  EXPECT_TRUE(drops.canAccept(PhDropTarget::Scene3d, payload));

  auto outcome = drops.resolve(PhDropTarget::Scene3d, payload);
  ASSERT_TRUE(static_cast<bool>(outcome));
  ASSERT_NE(outcome.node3d, nullptr);
  EXPECT_EQ(outcome.node3d->getName(), "from-factory");
}

// The graph scene is a target like any other: no built-in handler, so it
// rejects until something registers -- and needs no new API to support.
TEST(PhDropServerTest, GraphTargetIsDrivenByRegistration) {
  PhDropServer drops;
  drops.initialize();

  const PhDropPayload payload =
      assetPayload("/p/thing.asset", "PhImageTextureResource");
  EXPECT_FALSE(drops.canAccept(PhDropTarget::SceneGraph, payload));
  EXPECT_FALSE(
      static_cast<bool>(drops.resolve(PhDropTarget::SceneGraph, payload)));

  drops.registerGraph("PhTextureResource",
                      [](const PhDropPayload &,
                         PhDropServer &) -> std::shared_ptr<PhGraphNode> {
                        return std::make_shared<DropTestGraphNode>();
                      });
  EXPECT_TRUE(drops.canAccept(PhDropTarget::SceneGraph, payload));

  auto outcome = drops.resolve(PhDropTarget::SceneGraph, payload);
  ASSERT_TRUE(static_cast<bool>(outcome));
  EXPECT_NE(outcome.graphNode, nullptr);
}

// A file-extension importer claims raw files for the 3D scene.
TEST(PhDropServerTest, FileImporterClaimsAnExtension) {
  PhDropServer drops;
  drops.initialize();

  const PhDropPayload payload = assetPayload("/p/robot.mjcf", "");
  EXPECT_FALSE(drops.canAccept(PhDropTarget::Scene3d, payload));
  EXPECT_FALSE(drops.hasFileImporter3d("mjcf"));

  drops.registerFileImporter3d(
      "MJCF", [](const PhDropPayload &, PhDropServer &) -> PhNode3d * {
        return new PhNode3d("imported");
      });
  // Registration and lookup are both case-insensitive.
  EXPECT_TRUE(drops.hasFileImporter3d("mjcf"));
  EXPECT_TRUE(drops.canAccept(PhDropTarget::Scene3d, payload));

  drops.unregisterFileImporter3d("mjcf");
  EXPECT_FALSE(drops.hasFileImporter3d("mjcf"));
  EXPECT_FALSE(drops.canAccept(PhDropTarget::Scene3d, payload));
}

// Outcomes own what they produce, so a caller cannot leak a node by ignoring
// the result.
TEST(PhDropServerTest, OutcomeOwnsTheProducedNode) {
  PhDropServer drops;
  drops.initialize();
  drops.register2d("PhTextureResource",
                   [](const PhDropPayload &, PhDropServer &) -> PhNode2d * {
                     return new PhNode2d("sprite");
                   });

  PhDropSlot slot;
  slot.hasPosition = true;
  slot.position = PhVector2f(12.0f, 34.0f);
  auto outcome = drops.resolve(
      PhDropTarget::Scene2d,
      assetPayload("/p/tex.asset", "PhImageTextureResource"), slot);

  ASSERT_NE(outcome.node2d, nullptr);
  EXPECT_EQ(outcome.node2d->position().x(), 12.0f);
  EXPECT_EQ(outcome.node2d->position().y(), 34.0f);
  // Destroying the outcome destroys the node; nothing to release by hand.
}
