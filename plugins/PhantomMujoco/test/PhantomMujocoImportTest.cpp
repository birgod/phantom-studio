#include "PhMujocoContactSettingsResource.hpp"
#include "PhMujocoImporter.hpp"
#include "PhMujocoProvider.hpp"
#include "PhMujocoSettingsResource.hpp"
#include "PhMujocoTestModels.hpp"
#if defined(PH_TEST_BULLET)
#include <PhBulletProvider.hpp>
#endif
#if defined(PH_TEST_JOLT)
#include <PhJoltProvider.hpp>
#endif
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhMesh3d.hpp>
#include <math/PhTransform.hpp>
#include <os/PhFilePath.hpp>
#include <physics/PhPhysicsProvider.hpp>
#include <physics/PhPhysicsWorld.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhPhysicsMaterialResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhJointComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include <scene/3d/components/physics/PhTactileSensorComponent3d.hpp>
#include <scene/PhDropServer.hpp>
#include <scene/PhSceneRuntime.hpp>
#include "PhTestProviders.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <numbers>
#include <set>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include <gtest/gtest.h>
#include <mujoco/mujoco.h>

namespace {

PhNode3d *findDescendant(PhNode3d *node, const std::string &name) {
  if (!node)
    return nullptr;
  if (node->name() == name)
    return node;
  for (auto *child : node->children())
    if (auto *found = findDescendant(child, name))
      return found;
  return nullptr;
}

// A geom's collider lives on the geom's own node (a child of its body), so a
// body's collider is found by searching its subtree.
PhColliderComponent3d *findCollider(PhNode3d *node) {
  if (!node)
    return nullptr;
  if (auto *collider = node->getComponent<PhColliderComponent3d>())
    return collider;
  for (auto *child : node->children())
    if (auto *found = findCollider(child))
      return found;
  return nullptr;
}

const std::string kOfficialHundredHumanoidsPath =
    phMujocoModel("humanoid/100_humanoids.xml");

} // namespace

TEST(PhantomMujocoImportTest, DeclinesNonMjcfXml) {
  const auto path =
      std::filesystem::temp_directory_path() / "phantom_mujoco_not_a_model.xml";
  std::ofstream(path) << "<root><child/></root>";
  std::unique_ptr<PhNode3d> root(importMujocoScene(path.string()));
  std::filesystem::remove(path);
  EXPECT_EQ(root, nullptr);
}

TEST(PhantomMujocoImportTest, APlacedModelIsCalledWhatItsFileIs) {
  const auto path =
      std::filesystem::temp_directory_path() / "phantom_mujoco_arm.xml";
  std::ofstream(path) << "<mujoco><worldbody>"
                         R"(<geom type="sphere" size="1"/>)"
                         "</worldbody></mujoco>";
  PhDropServer drops;
  PhDropPayload payload;
  payload.path = path.string();
  const auto root = importMujocoDrop(payload, drops);
  std::filesystem::remove(path);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(root->name(), "phantom_mujoco_arm");
}

TEST(PhantomMujocoImportTest, AModelIsReadAgainByAReload) {
  const auto path =
      std::filesystem::temp_directory_path() / "phantom_mujoco_again.xml";
  const auto write = [&](const char *geoms) {
    std::ofstream(path) << "<mujoco><worldbody>" << geoms
                        << "</worldbody></mujoco>";
  };
  write(R"(<geom type="sphere" size="1"/>)");
  PhMujocoContainer3dResource visuals;
  ASSERT_TRUE(visuals.loadSource(path.string()));
  visuals.load();
  EXPECT_EQ(visuals.meshCount(), 1u);
  write(R"(<geom type="sphere" size="1"/><geom type="box" size="1 2 3"/>)");
  visuals.reload();
  EXPECT_EQ(visuals.meshCount(), 2u);
  std::filesystem::remove(path);
}

TEST(PhantomMujocoImportTest,
     ImportsOfficialHundredHumanoidsWithSharedResources) {
  PhMujocoContainer3dResource visuals;
  ASSERT_TRUE(visuals.loadSource(kOfficialHundredHumanoidsPath));
  std::unordered_set<const PhMesh3dResource *> uniqueMeshes;
  for (const auto &entry : visuals.meshes())
    uniqueMeshes.insert(entry.mesh.get());
  std::unordered_set<const PhMaterial3dResource *> uniqueMaterials;
  for (const auto &entry : visuals.materials())
    uniqueMaterials.insert(entry.material.get());
  EXPECT_LE(visuals.meshCount(), 16u);
  EXPECT_EQ(uniqueMeshes.size(), visuals.meshCount());
  EXPECT_LE(visuals.materialCount(), 4u);
  EXPECT_EQ(uniqueMaterials.size(), visuals.materialCount());
  EXPECT_NE(visuals.findMesh(PhMujocoContainer3dResource::meshId(1900)),
            nullptr);
  EXPECT_NE(visuals.findMaterial(PhMujocoContainer3dResource::materialId(1900)),
            nullptr);

  PhScene3d scene;
  auto root = importMujocoScene(kOfficialHundredHumanoidsPath, &visuals);
  ASSERT_NE(root, nullptr);
  scene.rootNode()->addChild(std::move(root));
  const auto snapshot = scene.buildPhysicsSnapshot();
  EXPECT_EQ(snapshot.bodies.size(), 1301u);
  EXPECT_EQ(snapshot.colliders.size(), 1901u);
  EXPECT_EQ(snapshot.joints.size(), 2100u);
  EXPECT_LE(snapshot.shapes.size(), 16u);
  EXPECT_LE(snapshot.materials.size(), 4u);
  const auto *settings = dynamic_cast<const PhMujocoSettingsResource *>(
      snapshot.world.settings.get());
  ASSERT_NE(settings, nullptr);
  EXPECT_GE(settings->memoryMegabytes(), 95);

  PhMujocoProvider provider;
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  physics->syncFromScene(snapshot);
  physics->step(0.005);
  PhPhysicsWriteBack writeBack;
  physics->writeBack(writeBack);
  EXPECT_EQ(writeBack.bodies.size(), 1300u);
}

TEST(PhantomMujocoImportTest, FolderImportKeepsMugSceneAsCanonicalAsset) {
  const std::filesystem::path source = phMujocoModel("mug/mug.xml");
  const auto previousProjectRoot = PhFilePath::projectRoot();
  const auto root =
      std::filesystem::temp_directory_path() /
      ("phantom_mug_asset_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  struct Cleanup {
    std::filesystem::path root;
    std::filesystem::path previousProjectRoot;
    ~Cleanup() {
      PhFilePath::setProjectRoot(previousProjectRoot);
      std::error_code error;
      std::filesystem::remove_all(root, error);
    }
  } cleanup{root, previousProjectRoot};

  const auto assets = root / "assets";
  std::filesystem::create_directories(assets);
  PhFilePath::setProjectRoot(root);

  PhAssetServer assetServer;
  ASSERT_TRUE(assetServer.initialize());

  // Legacy folder imports let the PNG win the same-stem race for mug.asset.
  // Seed that state so this test also proves the repair moves its stable id to
  // mug.png.asset while giving the scene the canonical name.
  const auto importedDir = assets / "mug";
  std::filesystem::create_directories(importedDir);
  std::filesystem::copy_file(source.parent_path() / "mug.png",
                             importedDir / "mug.png");
  PhAsset legacyTexture;
  legacyTexture.id = "legacy-mug-texture";
  legacyTexture.typeName = "ImageTextureResource";
  legacyTexture.mode = PhAssetMode::Copy;
  legacyTexture.source =
      PhAssetServer::makeAssetSourcePath((importedDir / "mug.png").string());
  legacyTexture.originalName = "mug";
  legacyTexture.importer = "folder";
  ASSERT_TRUE(legacyTexture.save((importedDir / "mug.asset").string()));
  ASSERT_TRUE(assetServer.loadAsset((importedDir / "mug.asset").string()));

  ASSERT_TRUE(
      assetServer.importAsset(source.parent_path().string(), assets.string())
          .succeeded);

  const PhAsset *scene =
      assetServer.findByPath((importedDir / "mug.asset").string());
  ASSERT_NE(scene, nullptr);
  EXPECT_EQ(scene->typeName, "MujocoContainer3dResource");
  EXPECT_NE(scene->id, legacyTexture.id);
  EXPECT_EQ(std::filesystem::path(PhAssetServer::resolveSource(*scene)),
            importedDir / "mug.xml");

  const PhAsset *mesh =
      assetServer.findByPath((importedDir / "mug.obj.asset").string());
  const PhAsset *texture =
      assetServer.findByPath((importedDir / "mug.png.asset").string());
  ASSERT_NE(mesh, nullptr);
  ASSERT_NE(texture, nullptr);
  EXPECT_EQ(mesh->typeName, "SceneContainer3dResource");
  EXPECT_EQ(texture->typeName, "ImageTextureResource");
  EXPECT_EQ(texture->id, legacyTexture.id);

  const std::string sceneId = scene->id;
  const std::string meshId = mesh->id;
  const std::string textureId = texture->id;
  ASSERT_TRUE(
      assetServer.importAsset(source.parent_path().string(), assets.string())
          .succeeded);
  EXPECT_EQ(assetServer.findByPath((importedDir / "mug.asset").string())->id,
            sceneId);
  EXPECT_EQ(
      assetServer.findByPath((importedDir / "mug.obj.asset").string())->id,
      meshId);
  EXPECT_EQ(
      assetServer.findByPath((importedDir / "mug.png.asset").string())->id,
      textureId);
}

TEST(PhantomMujocoImportTest, ImportsTactileMeshSensorsForEveryBackend) {
  const auto path = std::filesystem::path(phMujocoModel("tactile/tactile.xml"));
  PhScene3d scene;
  auto importedRoot = importMujocoScene(path.string());
  if (!importedRoot && !mjp_getPlugin("mujoco.sdf.gear", nullptr))
    GTEST_SKIP() << "MuJoCo plugin 'mujoco.sdf.gear' is not in this build";
  ASSERT_NE(importedRoot, nullptr);
  scene.rootNode()->addChild(std::move(importedRoot));
  EXPECT_NE(scene.findObjectById("mjsensor_0"), nullptr);
  EXPECT_NE(scene.findObjectById("mjsensor_1"), nullptr);

  char error[512] = {};
  mjModel *sourceModel =
      mj_loadXML(path.string().c_str(), nullptr, error, sizeof(error));
  ASSERT_NE(sourceModel, nullptr) << error;
  ASSERT_EQ(sourceModel->nsensor, 2);
  EXPECT_EQ(sourceModel->sensor_type[0], mjSENS_TACTILE);
  EXPECT_EQ(sourceModel->sensor_type[1], mjSENS_TACTILE);
  mj_deleteModel(sourceModel);
  auto snapshot = scene.buildPhysicsSnapshot();

  ASSERT_EQ(snapshot.tactileSensors.size(), 2u);
  std::unordered_map<std::string, size_t> taxelCounts;
  for (const auto &sensor : snapshot.tactileSensors) {
    EXPECT_FALSE(sensor.sensorId.empty());
    EXPECT_FALSE(sensor.bodyId.empty());
    ASSERT_FALSE(sensor.positions.empty());
    EXPECT_EQ(sensor.normals.size(), sensor.positions.size());
    EXPECT_FALSE(sensor.triangles.empty());
    taxelCounts.emplace(sensor.sensorId, sensor.positions.size());
  }

  auto *gear = findDescendant(scene.rootNode(), "gear");
  ASSERT_NE(gear, nullptr);
  auto *gearCollider = findCollider(gear);
  ASSERT_NE(gearCollider, nullptr);
  ASSERT_NE(gearCollider->shape().get(), nullptr);
  EXPECT_EQ(gearCollider->shape()->shapeType(),
            PhCollisionShapeType::TriangleMesh);
  EXPECT_NE(gear->getComponent<PhMeshComponent3d>(), nullptr);

  PhScene3d reloaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      reloaded, PhScene3dArchive::saveScene(scene), nullptr, nullptr));
  snapshot = reloaded.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.tactileSensors.size(), 2u);
  for (const auto &sensor : snapshot.tactileSensors) {
    const auto found = taxelCounts.find(sensor.sensorId);
    ASSERT_NE(found, taxelCounts.end());
    EXPECT_EQ(sensor.positions.size(), found->second);
    EXPECT_EQ(sensor.normals.size(), found->second);
  }

  const auto verify = [&](PhPhysicsProvider &provider) {
    SCOPED_TRACE(provider.name());
    auto world = provider.createWorld(snapshot.world);
    ASSERT_NE(world, nullptr);
    world->rebuild(snapshot);

    std::unordered_set<std::string> activeSensors;
    PhPhysicsWriteBack latest;
    for (int step = 0; step < 240; ++step) {
      world->step(1.0 / 120.0);
      latest = {};
      world->writeBack(latest);
      ASSERT_EQ(latest.tactileSensors.size(), 2u);
      for (const auto &reading : latest.tactileSensors) {
        const auto found = taxelCounts.find(reading.sensorId);
        ASSERT_NE(found, taxelCounts.end());
        ASSERT_EQ(reading.values.size(), 3u * found->second);
        bool hasPressure = false;
        for (size_t i = 0; i < found->second; ++i) {
          EXPECT_TRUE(std::isfinite(reading.values[i]));
          hasPressure = hasPressure || std::abs(reading.values[i]) > 1e-6f;
        }
        for (const float value : reading.values) {
          EXPECT_TRUE(std::isfinite(value));
          hasPressure = hasPressure || std::abs(value) > 1e-6f;
        }
        if (hasPressure)
          activeSensors.insert(reading.sensorId);
      }
    }
    for (const auto &[sensorId, _] : taxelCounts)
      EXPECT_TRUE(activeSensors.contains(sensorId))
          << sensorId << " did not observe landing on the gear";

    reloaded.applyPhysicsWriteBack(latest);
    for (const auto &sensor : snapshot.tactileSensors) {
      auto *component = dynamic_cast<PhTactileSensorComponent3d *>(
          reloaded.findObjectById(sensor.sensorId));
      ASSERT_NE(component, nullptr);
      EXPECT_EQ(component->values().size(), 3u * sensor.positions.size());
    }
  };

  PhMujocoProvider mujoco;
  verify(mujoco);
#if defined(PH_TEST_JOLT)
  PhJoltProvider jolt;
  verify(jolt);
#endif
#if defined(PH_TEST_BULLET)
  PhBulletProvider bullet;
  verify(bullet);
#endif
}

// Regression: replaying a scene (Start -> Stop -> Start again) must reproduce
// the same physics every time. Stop restores the scene to its pre-play
// baseline and destroys the physics world (PhSceneRuntime::physicsWorlds is
// cleared), so the next Start compiles a brand-new MuJoCo model from whatever
// the restored scene's node transforms are. If restore leaves any dynamic
// body's transform at its end-of-first-play pose instead of its import-time
// one, the second play's freshly-compiled model starts from the wrong
// configuration -- e.g. the packed replicate-ball grid rebuilt at its
// spread-out settled positions -- which reads as contacts "happening in empty
// space" relative to where the first play showed them landing.
TEST(PhantomMujocoImportTest, BallPositionsMatchAcrossReplaySessions) {
  const std::string path = phMujocoModel("adhesion/active_adhesion.xml");

  PhTestProviders providers;
  if (!phPhysicsProvider("mujoco"))
    providers.add(std::make_shared<PhMujocoProvider>());

  auto scene = std::make_shared<PhScene3d>();
  scene->rootNode()->addChild(importMujocoScene(path));

  // The first ball's node id and its import-time (pre-play) local position,
  // captured before any Start -- this is what a correct restore must return
  // to after Stop.
  std::vector<PhNode3d *> balls;
  std::function<void(PhNode3d *)> collect = [&](PhNode3d *n) {
    if (n->getComponents<PhJointComponent3d>().size() == 3)
      balls.push_back(n);
    for (auto *c : n->children())
      collect(c);
  };
  collect(scene->rootNode());
  ASSERT_FALSE(balls.empty()) << "no replicate balls found in the model";
  const std::string firstBallId = balls[0]->id();
  const PhVector3f importPos = balls[0]->transform().position();

  PhSceneRuntime runtime(scene);

  auto ballLocalPos = [&](const char *label) {
    auto *node = dynamic_cast<PhNode3d *>(scene->findObjectById(firstBallId));
    fprintf(stderr, "%s: ball local pos = (%.4f, %.4f, %.4f)\n", label,
            node->transform().position().x(), node->transform().position().y(),
            node->transform().position().z());
    return node->transform().position();
  };

  // Regression guard for the actual root cause: restoring a scene must not
  // lose an "owned" polymorphic sub-object's nested "owned" reference (here,
  // a collider material's settings -- a PhMujocoContactSettingsResource
  // carrying condim/gap/solref/solimp, declared as the abstract base
  // PhPhysicsSettingsResource). Loading such a value back into the existing
  // live object, then re-assigning it through the declared-type-checked
  // setter, used to silently null it out (the setter's type check compared
  // exact typeid, which a subclass never satisfies against its base) --
  // wiping every geom's contact tuning on the second and every later replay.
  auto assertSettingsSurvive = [&](const char *label) {
    auto *node = dynamic_cast<PhNode3d *>(scene->findObjectById(firstBallId));
    auto *collider = findCollider(node);
    ASSERT_NE(collider, nullptr) << label;
    auto material = collider->material();
    ASSERT_NE(material.get(), nullptr) << label;
    EXPECT_NE(material->settings().get(), nullptr)
        << label << ": collider material lost its settings resource";
  };

  auto *firstBallBody = [&] {
    auto *node = dynamic_cast<PhNode3d *>(scene->findObjectById(firstBallId));
    return node->getComponent<PhRigidBodyComponent3d>();
  }();
  ASSERT_NE(firstBallBody, nullptr);

  // All-ball spread + farthest-outlier distance from the pile's own centroid:
  // "colliding in empty space" should show up as a ball ending up much farther
  // from the group than any ball does in a normal settle.
  auto pileStats = [&](const char *label) {
    PhVector3f centroid(0, 0, 0);
    for (auto *b : balls)
      centroid += b->transform().position();
    centroid /= static_cast<float>(balls.size());
    float rms = 0.0f, maxDist = 0.0f;
    for (auto *b : balls) {
      const float d = (b->transform().position() - centroid).norm();
      rms += d * d;
      maxDist = std::max(maxDist, d);
    }
    rms = std::sqrt(rms / balls.size());
    fprintf(stderr,
            "%s: centroid=(%.4f,%.4f,%.4f) spread(rms)=%.4f "
            "farthestFromCentroid=%.4f\n",
            label, centroid.x(), centroid.y(), centroid.z(), rms, maxDist);
    return std::pair{rms, maxDist};
  };

  // Every position + velocity the ball passes through, one sample per
  // stepOnce, so two sessions can be compared step-for-step rather than only
  // at the start and end.
  auto runSession = [&](const char *label) {
    std::vector<PhVector3f> trace;
    for (int i = 0; i < 300; ++i) {
      runtime.stepOnce();
      trace.push_back(balls[0]->transform().position());
    }
    fprintf(stderr,
            "%s: step0 pos=(%.4f,%.4f,%.4f) vel=(%.4f,%.4f,%.4f)  "
            "step299 pos=(%.4f,%.4f,%.4f)\n",
            label, trace.front().x(), trace.front().y(), trace.front().z(),
            firstBallBody->linearVelocity().x(),
            firstBallBody->linearVelocity().y(),
            firstBallBody->linearVelocity().z(), trace.back().x(),
            trace.back().y(), trace.back().z());
    return trace;
  };

  assertSettingsSurvive("before any play");

  // Session 1: run long enough for the balls to fall and settle.
  runtime.start();
  EXPECT_NEAR(firstBallBody->linearVelocity().norm(), 0.0f, 1e-5f)
      << "ball should start at rest";
  assertSettingsSurvive("session 1 start");
  pileStats("session 1 start (all balls)");
  const std::vector<PhVector3f> session1 = runSession("session 1");
  const auto [rms1, farthest1] = pileStats("session 1 end (all balls)");
  runtime.stop();
  const PhVector3f afterStop =
      ballLocalPos("after stop (should == import pos)");
  assertSettingsSurvive("after stop");

  EXPECT_NEAR((afterStop - importPos).norm(), 0.0f, 1e-4f)
      << "Stop did not restore the ball to its import-time position -- "
         "session 1 ended at "
      << session1.back().transpose();

  // Session 2: Start again from the (supposedly) restored baseline. If the
  // rebuilt model, the restored transform, or the restored velocity differ
  // even slightly from session 1's true starting state, the trajectories
  // diverge -- most visibly for a tightly-packed frictionless ball pile, whose
  // contact pattern is highly sensitive to the exact starting configuration.
  runtime.start();
  assertSettingsSurvive("session 2 start");
  const PhVector3f atSession2Start = ballLocalPos("at session 2 start");
  EXPECT_NEAR((atSession2Start - importPos).norm(), 0.0f, 1e-4f)
      << "second Start began from a different position than the import -- "
         "the freshly-compiled model's collision geometry starts offset from "
         "where it was originally authored";
  EXPECT_NEAR(firstBallBody->linearVelocity().norm(), 0.0f, 1e-5f)
      << "ball should start session 2 at rest too, not carrying session 1's "
         "final (settled) velocity forward";
  pileStats("session 2 start (all balls)");
  const std::vector<PhVector3f> session2 = runSession("session 2");
  const auto [rms2, farthest2] = pileStats("session 2 end (all balls)");
  runtime.stop();

  // A ball "colliding in empty space" should read as a much larger spread or
  // outlier distance in session 2 than session 1 -- not just a few cm of
  // chaotic scatter, but the pile visibly failing to stay together.
  EXPECT_LT(rms2, rms1 * 2.0f + 0.02f)
      << "session 2's ball pile spread is far larger than session 1's";
  EXPECT_LT(farthest2, farthest1 * 2.0f + 0.05f)
      << "a ball in session 2 ended up far outside where any ball landed in "
         "session 1";

  ASSERT_EQ(session1.size(), session2.size());
  float maxDivergence = 0.0f;
  int firstDivergentStep = -1;
  for (size_t i = 0; i < session1.size(); ++i) {
    const float d = (session1[i] - session2[i]).norm();
    if (d > maxDivergence)
      maxDivergence = d;
    if (d > 0.01f && firstDivergentStep < 0)
      firstDivergentStep = static_cast<int>(i);
  }
  fprintf(stderr, "trajectory max divergence = %.4f%s\n", maxDivergence,
          firstDivergentStep >= 0 ? (" (first exceeds 1cm at step " +
                                     std::to_string(firstDivergentStep) + ")")
                                        .c_str()
                                  : "");
  // Same scene, same starting state, same regenerated model -> the two
  // sessions' trajectories should be bit-for-bit identical, not merely close.
  // A wide tolerance here would let the settings-loss regression back in
  // (silently reverting every geom's contact tuning to MuJoCo's defaults
  // still produces *a* trajectory, just the wrong one).
  EXPECT_LT(maxDivergence, 1e-4f)
      << "session 2's trajectory diverges from session 1's despite matching "
         "starting position and velocity -- something about the rebuilt "
         "model itself differs between play sessions";

  PhEngine::instance().finalize();
}
