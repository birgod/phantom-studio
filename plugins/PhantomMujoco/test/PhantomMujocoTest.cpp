#include "PhMujocoContactSettingsResource.hpp"
#include "PhMujocoImporter.hpp"
#include "PhMujocoProvider.hpp"
#include "PhMujocoSettingsResource.hpp"
#if defined(PH_TEST_BULLET)
#include <PhBulletProvider.hpp>
#endif
#if defined(PH_TEST_JOLT)
#include <PhJoltProvider.hpp>
#endif
#include <PhActuatorComponent3d.hpp>
#include <PhAssetServer.hpp>
#include <PhColliderComponent3d.hpp>
#include <PhCollisionShapeResource.hpp>
#include <PhDeformableComponent3d.hpp>
#include <PhDropServer.hpp>
#include <PhEngine.hpp>
#include <PhFilePath.hpp>
#include <PhImage.hpp>
#include <PhImageTextureResource.hpp>
#include <PhJointComponent3d.hpp>
#include <PhJointCouplingComponent3d.hpp>
#include <PhLightComponent3d.hpp>
#include <PhMaterial3dResource.hpp>
#include <PhMesh3d.hpp>
#include <PhMesh3dResource.hpp>
#include <PhMeshComponent3d.hpp>
#include <PhMeshRendererComponent3d.hpp>
#include <PhNode3d.hpp>
#include <PhPbrMaterial3dResource.hpp>
#include <PhPhysicsMaterialResource.hpp>
#include <PhPhysicsServer.hpp>
#include <PhPhysicsWorld.hpp>
#include <PhPhysicsWorldComponent3d.hpp>
#include <PhResourceServer.hpp>
#include <PhRigidBodyComponent3d.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dArchive.hpp>
#include <PhSceneRuntime.hpp>
#include <PhTactileSensorComponent3d.hpp>
#include <PhTendonComponent3d.hpp>
#include <PhTextureResource.hpp>
#include <PhTransform.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <mujoco/mujoco.h>
#include <numbers>
#include <set>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace {

// The container publishes materials as their base type; MJCF ones are PBR.
std::shared_ptr<PhPbrMaterial3dResource>
pbr(const std::shared_ptr<PhMaterial3dResource> &material) {
  return std::dynamic_pointer_cast<PhPbrMaterial3dResource>(material);
}

PhPhysicsSceneSnapshot makeFallingBoxSnapshot() {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "mujoco-test";
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};
  snapshot.world.substeps = 1;

  PhCollisionShapeDesc box;
  box.shapeId = "box";
  box.type = PhCollisionShapeType::Box;
  box.halfExtents = {0.5f, 0.5f, 0.5f};
  snapshot.shapes.push_back(box);

  PhPhysicsMaterialDesc material;
  material.materialId = "mat";
  snapshot.materials.push_back(material);

  PhPhysicsColliderDesc collider;
  collider.colliderId = "collider";
  collider.nodeId = "node";
  collider.bodyId = "body";
  collider.shapeId = "box";
  collider.materialId = "mat";
  snapshot.colliders.push_back(collider);

  PhPhysicsBodyDesc body;
  body.bodyId = "body";
  body.nodeId = "node";
  body.motion = PhPhysicsBodyMotion::Dynamic;
  body.worldTransform.setPosition({0.0f, 2.0f, 0.0f});
  body.mass = 1.0f;
  snapshot.bodies.push_back(body);

  return snapshot;
}

PhPhysicsSceneSnapshot makeSurfaceVelocitySnapshot(bool movingSurface) {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "surface-velocity-test";
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};
  snapshot.world.substeps = 2;

  PhCollisionShapeDesc beltShape;
  beltShape.shapeId = "belt-shape";
  beltShape.type = PhCollisionShapeType::Box;
  beltShape.halfExtents = {2.0f, 0.1f, 2.0f};
  snapshot.shapes.push_back(beltShape);
  PhCollisionShapeDesc boxShape;
  boxShape.shapeId = "box-shape";
  boxShape.type = PhCollisionShapeType::Box;
  boxShape.halfExtents = {0.25f, 0.25f, 0.25f};
  snapshot.shapes.push_back(boxShape);

  PhPhysicsMaterialDesc material;
  material.materialId = "surface-material";
  material.friction = 1.0f;
  snapshot.materials.push_back(material);

  PhPhysicsColliderDesc belt;
  belt.colliderId = "belt-collider";
  belt.nodeId = "belt-node";
  belt.bodyId = "belt-body";
  belt.shapeId = beltShape.shapeId;
  belt.materialId = material.materialId;
  if (movingSurface)
    belt.surfaceLinearVelocity = {1.0f, 0.0f, 0.0f};
  snapshot.colliders.push_back(belt);

  PhPhysicsColliderDesc box;
  box.colliderId = "box-collider";
  box.nodeId = "box-node";
  box.bodyId = "box-body";
  box.shapeId = boxShape.shapeId;
  box.materialId = material.materialId;
  snapshot.colliders.push_back(box);

  PhPhysicsBodyDesc beltBody;
  beltBody.bodyId = belt.bodyId;
  beltBody.nodeId = belt.nodeId;
  beltBody.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(beltBody);

  PhPhysicsBodyDesc boxBody;
  boxBody.bodyId = box.bodyId;
  boxBody.nodeId = box.nodeId;
  boxBody.motion = PhPhysicsBodyMotion::Dynamic;
  boxBody.worldTransform.setPosition({0.0f, 0.35f, 0.0f});
  boxBody.mass = 1.0f;
  boxBody.sleepEnabled = false;
  snapshot.bodies.push_back(boxBody);
  return snapshot;
}

const PhPhysicsBodyWriteBack *findBody(const PhPhysicsWriteBack &writeBack,
                                       const std::string &bodyId) {
  for (const auto &body : writeBack.bodies)
    if (body.bodyId == bodyId)
      return &body;
  return nullptr;
}

const PhPhysicsDeformableWriteBack *
findDeformable(const PhPhysicsWriteBack &writeBack,
               const std::string &deformableId) {
  for (const auto &deformable : writeBack.deformables)
    if (deformable.deformableId == deformableId)
      return &deformable;
  return nullptr;
}

} // namespace

namespace {
PhNode3d *findDescendant(PhNode3d *node, const std::string &name) {
  if (!node)
    return nullptr;
  if (node->getName() == name)
    return node;
  for (auto *child : node->getChildren())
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
  for (auto *child : node->getChildren())
    if (auto *found = findCollider(child))
      return found;
  return nullptr;
}

std::string writeTempMjcf(const char *xml) {
  std::string path = std::string(std::tmpnam(nullptr)) + ".xml";
  std::ofstream(path) << xml;
  return path;
}

class TempMjcfDirectory {
public:
  TempMjcfDirectory() : _path(std::string(std::tmpnam(nullptr)) + "_mjcf") {
    std::filesystem::create_directories(_path);
  }

  ~TempMjcfDirectory() {
    std::error_code error;
    std::filesystem::remove_all(_path, error);
  }

  std::string write(const std::string &name, const char *contents) const {
    const auto path = _path / name;
    std::ofstream(path) << contents;
    return path.string();
  }

  std::string write(const std::string &name,
                    const std::string &contents) const {
    return write(name, contents.c_str());
  }

private:
  std::filesystem::path _path;
};

std::string officialMujocoModelPath(const std::filesystem::path &relative) {
  std::vector<std::filesystem::path> roots;
  if (const char *configured = std::getenv("MUJOCO_MODEL_DIR"))
    roots.emplace_back(configured);
  roots.emplace_back("/home/buresu/Desktop/mujoco-3.10.0/model");
  roots.emplace_back("/home/buresu/Documents/mujoco/model");
  for (const auto &root : roots) {
    const auto candidate = root / relative;
    if (std::filesystem::exists(candidate))
      return candidate.string();
  }
  return (roots.front() / relative).string();
}

std::string officialMugModelPath() {
  std::vector<std::filesystem::path> paths;
  if (const char *configured = std::getenv("MUJOCO_MODEL_DIR"))
    paths.emplace_back(std::filesystem::path(configured) / "mug" / "mug.xml");
  paths.emplace_back("/home/buresu/Desktop/mujoco-3.12.0/model/mug/mug.xml");
  paths.emplace_back("/home/buresu/Documents/mujoco/model/mug/mug.xml");
  const auto available = std::ranges::find_if(
      paths, [](const auto &path) { return std::filesystem::exists(path); });
  return (available != paths.end() ? *available : paths.front()).string();
}

std::atomic<int> attachConflictWarningCount = 0;

void countAttachConflictWarnings(const mjLogMessage *message) {
  if (message && message->level == mjLOG_WARNING &&
      std::string_view(message->subject).starts_with("Attach conflict"))
    ++attachConflictWarningCount;
}

std::string makeInterpolatedTestMesh(int longitudeCount = 8,
                                     int latitudeSegments = 5,
                                     double yOffset = 0.0,
                                     bool withTextureCoordinates = false) {
  std::ostringstream obj;
  obj << "v 0 " << yOffset << " .1\n";
  for (int latitude = 1; latitude < latitudeSegments; ++latitude) {
    const double polar =
        std::numbers::pi * static_cast<double>(latitude) / latitudeSegments;
    for (int longitude = 0; longitude < longitudeCount; ++longitude) {
      const double azimuth =
          2.0 * std::numbers::pi * longitude / longitudeCount;
      obj << "v " << 0.1 * std::sin(polar) * std::cos(azimuth) << ' '
          << yOffset + 0.1 * std::sin(polar) * std::sin(azimuth) << ' '
          << 0.1 * std::cos(polar) << '\n';
    }
  }
  const int bottom = 2 + (latitudeSegments - 1) * longitudeCount;
  obj << "v 0 " << yOffset << " -.1\n";
  if (withTextureCoordinates) {
    for (int i = 0; i < bottom; ++i)
      obj << "vt " << static_cast<double>(i) / std::max(bottom - 1, 1) << ' '
          << static_cast<double>(i % longitudeCount) /
                 std::max(longitudeCount - 1, 1)
          << '\n';
    obj << "vt 1 1\n";
  }
  const auto writeVertex = [&](int index, bool seam = false) {
    obj << index;
    if (withTextureCoordinates)
      obj << '/' << (seam ? bottom + 1 : index);
  };
  for (int longitude = 0; longitude < longitudeCount; ++longitude) {
    const int next = (longitude + 1) % longitudeCount;
    obj << "f ";
    writeVertex(1);
    obj << ' ';
    writeVertex(2 + longitude);
    obj << ' ';
    writeVertex(2 + next, longitude + 1 == longitudeCount);
    obj << '\n';
  }
  for (int ring = 0; ring < latitudeSegments - 2; ++ring) {
    const int first = 2 + ring * longitudeCount;
    const int nextFirst = first + longitudeCount;
    for (int longitude = 0; longitude < longitudeCount; ++longitude) {
      const int next = (longitude + 1) % longitudeCount;
      obj << "f ";
      writeVertex(first + longitude);
      obj << ' ';
      writeVertex(nextFirst + longitude);
      obj << ' ';
      writeVertex(nextFirst + next, longitude + 1 == longitudeCount);
      obj << '\n';
      obj << "f ";
      writeVertex(first + longitude);
      obj << ' ';
      writeVertex(nextFirst + next, longitude + 1 == longitudeCount);
      obj << ' ';
      writeVertex(first + next, longitude + 1 == longitudeCount);
      obj << '\n';
    }
  }
  const int lastRing = bottom - longitudeCount;
  for (int longitude = 0; longitude < longitudeCount; ++longitude) {
    const int next = (longitude + 1) % longitudeCount;
    obj << "f ";
    writeVertex(lastRing + longitude);
    obj << ' ';
    writeVertex(bottom);
    obj << ' ';
    writeVertex(lastRing + next, longitude + 1 == longitudeCount);
    obj << '\n';
  }
  return obj.str();
}

std::string writeTrilinearTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" condim="1"/>
  </worldbody>
</mujoco>
)MJCF");
  source.write("bunny.obj", makeInterpolatedTestMesh());
  return source.write("trilinear.xml", R"MJCF(
<mujoco model="Trilinear">
  <include file="scene.xml"/>
  <compiler autolimits="true"/>
  <option solver="CG" tolerance="1e-6" timestep=".001"
          integrator="implicitfast"/>
  <worldbody>
    <body>
      <joint name="press" type="slide" axis="0 0 1" damping="500"/>
      <geom type="box" size=".02 .2 .2" pos="0 0 .5"/>
    </body>
    <flexcomp type="mesh" file="bunny.obj" pos="0 0 .1" dim="2"
              euler="90 0 0" radius=".001" rgba="0 .7 .7 1" mass=".05"
              name="softbody" dof="trilinear">
      <elasticity young="1e3" poisson=".1" damping=".001"/>
      <contact selfcollide="none" internal="false"/>
    </flexcomp>
  </worldbody>
  <actuator>
    <position name="press" joint="press" gear="-1 0 0 0 0 0"
              ctrlrange="-1 1" kp="1000"/>
  </actuator>
</mujoco>
)MJCF");
}

std::string writeQuadraticTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" condim="1"/>
  </worldbody>
</mujoco>
)MJCF");
  source.write("bunny.obj", makeInterpolatedTestMesh(16, 12, 0.11));
  return source.write("quadratic.xml", R"MJCF(
<mujoco model="Quadratic">
  <include file="scene.xml"/>
  <compiler autolimits="true"/>
  <option solver="CG" tolerance="1e-6" timestep=".0005"
          integrator="implicitfast"/>
  <worldbody>
    <body>
      <joint name="press" type="slide" axis="0 0 1" damping="500"/>
      <geom type="box" size=".02 .2 .2" pos="0 0 .5"/>
    </body>
    <flexcomp type="mesh" file="bunny.obj" pos="0 0 -.01" dim="2"
              euler="90 0 0" radius=".002" rgba="0 .7 .7 1" mass=".05"
              name="softbody" dof="quadratic">
      <elasticity young="1e3" poisson=".1" damping=".0001"/>
      <contact selfcollide="none" internal="false"/>
    </flexcomp>
  </worldbody>
  <actuator>
    <position name="press" joint="press" gear="-1 0 0 0 0 0"
              ctrlrange="-1 1" kp="1000"/>
  </actuator>
</mujoco>
)MJCF");
}

std::string writeQuadraticGridTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" condim="1"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("quadratic_grid.xml", R"MJCF(
<mujoco model="Quadratic">
  <include file="scene.xml"/>
  <option solver="CG" tolerance="1e-6" timestep=".001"
          integrator="implicitfast"/>
  <size memory="10M"/>
  <worldbody>
    <body mocap="true" pos="-.1 .05 0" zaxis=".5 0 1">
      <geom type="capsule" size=".1 .1" group="1" condim="1"/>
    </body>
    <flexcomp type="grid" count="8 8 8" spacing=".07 .07 .07"
              pos="0 0 1" dim="3" radius=".001" rgba="0 .7 .7 1"
              mass="5" name="softbody" dof="quadratic">
      <elasticity young="1e4" poisson=".1" damping=".0001"/>
      <contact selfcollide="none" internal="false"/>
    </flexcomp>
  </worldbody>
</mujoco>
)MJCF");
}

std::string writeTrilinearGridTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" condim="1"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("trilinear_grid.xml", R"MJCF(
<mujoco model="Trilinear">
  <include file="scene.xml"/>
  <option solver="CG" tolerance="1e-6" timestep=".001"
          integrator="implicitfast"/>
  <size memory="10M"/>
  <worldbody>
    <body mocap="true" pos="-.1 .05 0" zaxis=".5 0 1">
      <geom type="capsule" size=".1 .1" group="1" condim="1"/>
    </body>
    <flexcomp type="grid" count="8 8 8" spacing=".07 .07 .07"
              pos="0 0 1" dim="3" radius=".001" rgba="0 .7 .7 1"
              mass="5" name="softbody" dof="trilinear">
      <elasticity young="1e4" poisson=".1" damping=".01"/>
      <contact selfcollide="none" internal="false"/>
    </flexcomp>
  </worldbody>
</mujoco>
)MJCF");
}

std::string writeTexturedTrilinearTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" condim="1"/>
  </worldbody>
</mujoco>
)MJCF");
  source.write("bunny_with_uv.obj", makeInterpolatedTestMesh(8, 5, 0.0, true));
  return source.write("textured_trilinear.xml", R"MJCF(
<mujoco model="Textured Trilinear">
  <include file="scene.xml"/>
  <compiler autolimits="true"/>
  <option solver="CG" tolerance="1e-6" timestep=".001"
          integrator="implicitfast"/>
  <asset>
    <texture name="texsponge" type="2d" builtin="checker"
             width="8" height="8" rgb1=".8 .7 .3" rgb2=".2 .1 .05"/>
    <material name="matsponge" texture="texsponge" specular=".3"/>
  </asset>
  <worldbody>
    <body>
      <joint name="press" type="slide" axis="0 0 1" damping="500"/>
      <geom type="box" size=".02 .2 .2" pos="0 0 .5"/>
    </body>
    <flexcomp type="mesh" file="bunny_with_uv.obj" pos="0 0 .1" dim="2"
              euler="90 0 0" radius=".001" material="matsponge" mass=".05"
              name="softbody" dof="trilinear">
      <elasticity young="1e3" poisson=".1" damping=".001"/>
      <contact selfcollide="none" internal="false"/>
    </flexcomp>
  </worldbody>
  <actuator>
    <position name="press" joint="press" gear="-1 0 0 0 0 0"
              ctrlrange="-1 1" kp="1000"/>
  </actuator>
</mujoco>
)MJCF");
}

std::string writeRadialSoftBoxTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <asset>
    <texture name="texplane" type="2d" builtin="checker"
             width="8" height="8" rgb1=".2 .3 .4" rgb2=".1 .15 .2"/>
    <material name="matplane" texture="texplane" texrepeat="10 10"
              texuniform="true"/>
  </asset>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" material="matplane"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("radial_soft_box.xml", R"MJCF(
<mujoco model="Soft box">
  <include file="scene.xml"/>
  <option solver="CG" tolerance="1e-6"/>
  <size memory="30M"/>
  <asset>
    <texture name="texsponge" type="2d" builtin="checker"
             width="8" height="8" rgb1=".8 .7 .3" rgb2=".2 .1 .05"/>
    <material name="matsponge" texture="texsponge" specular=".3"/>
  </asset>
  <worldbody>
    <body pos="0 0 1" name="body">
      <freejoint/>
      <geom size=".1" contype="0" conaffinity="0" group="4"/>
      <flexcomp name="softbox" type="box" count="7 7 7"
                spacing=".04 .04 .04" radius=".01" dim="3"
                material="matsponge" dof="radial">
        <contact internal="false" selfcollide="none"/>
        <edge equality="true"/>
      </flexcomp>
    </body>
  </worldbody>
</mujoco>
)MJCF");
}

std::string writeFullFlexSphereTestScene(const TempMjcfDirectory &source,
                                         bool passiveContact = false) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1"/>
  </worldbody>
</mujoco>
)MJCF");
  std::string xml = R"MJCF(
<mujoco model="Full-flex sphere">
  <include file="scene.xml"/>
  <option solver="CG" tolerance="1e-6" timestep=".001"
          integrator="implicitfast"/>
  <size memory="10M"/>
  <visual>
    <map stiffness="500"/>
  </visual>
  <worldbody>
    <geom type="box" pos="1.5 0 .25" size=".5 2 .25"/>
    <geom type="box" pos="0 0 .25" size="2 2 .05" euler="0 15 0"/>
    <flexcomp type="ellipsoid" count="8 8 8" spacing=".07 .07 .07"
              pos="-.5 0 1" dim="3" radius=".001" rgba="0 .7 .7 1"
              mass="5" name="slow">
      <edge equality="true"/>
      <contact selfcollide="none" internal="false"/>
    </flexcomp>
  </worldbody>
</mujoco>
)MJCF";
  if (passiveContact) {
    const std::string contact =
        "<contact selfcollide=\"none\" internal=\"false\"/>";
    const size_t position = xml.find(contact);
    if (position != std::string::npos)
      xml.replace(position, contact.size(),
                  "<contact selfcollide=\"none\" internal=\"false\" "
                  "passive=\"true\"/>");
  }
  return source.write("full_flex_sphere.xml", xml);
}

std::string writeRadialFlexSphereTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("radial_flex_sphere.xml", R"MJCF(
<mujoco model="Radial flex sphere">
  <include file="scene.xml"/>
  <option solver="CG" tolerance="1e-6" timestep=".001"
          integrator="implicitfast"/>
  <size memory="10M"/>
  <visual>
    <map stiffness="500"/>
  </visual>
  <worldbody>
    <geom type="box" pos="1.5 0 .25" size=".5 2 .25"/>
    <geom type="box" pos="0 0 .25" size="2 2 .05" euler="0 15 0"/>
    <body name="body" pos="-.5 0 1">
      <freejoint/>
      <geom size=".1" contype="0" conaffinity="0" group="4"/>
      <flexcomp type="ellipsoid" count="8 8 8" spacing=".07 .07 .07"
                dim="3" radius=".001" rgba="0 .7 .7 1" mass="5"
                name="radial" dof="radial">
        <edge equality="true" solimp="0 .9 .01" solref=".02 1"/>
        <contact selfcollide="none" internal="false"/>
      </flexcomp>
    </body>
  </worldbody>
</mujoco>
)MJCF");
}

std::string
writeTrilinearFlexSpheresTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("trilinear_flex_spheres.xml", R"MJCF(
<mujoco model="Trilinear flex spheres">
  <include file="scene.xml"/>
  <option solver="CG" tolerance="1e-6" timestep="1e-3"
          integrator="implicitfast"/>
  <size memory="10M"/>
  <visual>
    <map stiffness="100"/>
    <rgba bv="0 0 0 0" bvactive="0 0 0 0"/>
  </visual>
  <worldbody>
    <geom type="box" pos="1.5 0 .25" size=".5 2 .25"/>
    <geom type="box" pos="0 0 .25" size="2 2 .05" euler="0 15 0"/>
    <flexcomp type="ellipsoid" count="8 8 8" spacing=".07 .07 .07"
              pos="-.5 -.5 1" dim="3" radius=".001"
              rgba="0 .7 .7 1" mass="5" name="soft" dof="trilinear">
      <elasticity young="1e3" poisson=".49" damping=".1"/>
      <contact selfcollide="none" internal="false"/>
    </flexcomp>
    <flexcomp type="ellipsoid" count="8 8 8" spacing=".07 .07 .07"
              pos="-.5 .5 1" dim="3" radius=".001"
              rgba="0 .7 .7 1" mass="5" name="rubber" dof="trilinear">
      <elasticity young="1e4" poisson=".4" damping="3e-3"/>
      <contact selfcollide="none" internal="false" solref="-5000 -10"/>
    </flexcomp>
  </worldbody>
</mujoco>
)MJCF");
}

std::string writeFlagTestScene(const TempMjcfDirectory &source) {
  return source.write("flag.xml", R"MJCF(
<mujoco model="Flag">
  <option wind="5 5 0" density="10" solver="CG" tolerance="1e-6"/>
  <worldbody>
    <geom name="floor" type="plane" size="0 0 .1"/>
    <body name="pin" pos="0 0 1.5">
      <flexcomp type="grid" count="9 19 1" spacing=".05 .05 .05"
                mass="10" name="flag" radius=".001">
        <edge equality="true" damping=".001"/>
      </flexcomp>
    </body>
  </worldbody>
  <equality>
    <connect body1="flag_0" anchor="0 0 0"/>
  </equality>
</mujoco>
)MJCF");
}

std::string writeFloppyTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" condim="1"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("floppy.xml", R"MJCF(
<mujoco model="Floppy">
  <include file="scene.xml"/>
  <compiler autolimits="true"/>
  <option solver="CG" tolerance="1e-6" timestep=".001"/>
  <worldbody>
    <flexcomp type="grid" count="24 4 4" spacing=".1 .1 .1"
              pos=".1 0 1.5" radius="0" rgba="0 .7 .7 1"
              name="softbody" dim="3" mass="25">
      <contact condim="3" solref=".01 1" solimp=".95 .99 .0001"
               selfcollide="none"/>
      <elasticity young="5e4" damping=".002" poisson=".2"/>
    </flexcomp>
    <body>
      <joint name="hinge" pos="0 0 .5" axis="0 1 0" damping="50"/>
      <geom type="cylinder" size=".4" fromto="0 -.5 .5 0 .5 .5"
            density="300"/>
    </body>
  </worldbody>
  <actuator>
    <motor name="cylinder" joint="hinge" gear="1 0 0 0 0 0"
           ctrlrange="-100 100"/>
  </actuator>
</mujoco>
)MJCF");
}

std::string writeJellyTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <asset>
    <texture name="texplane" type="2d" builtin="checker"
             rgb1=".2 .3 .4" rgb2=".1 .15 .2" width="64" height="64"/>
    <material name="matplane" texture="texplane" texrepeat="10 10"
              texuniform="true"/>
  </asset>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" material="matplane"
          condim="1"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("jelly.xml", R"MJCF(
<mujoco model="Jelly">
  <include file="scene.xml"/>
  <option solver="CG" tolerance="1e-6" timestep=".001"
          integrator="implicitfast"/>
  <default>
    <default class="wall">
      <geom type="plane" size=".5 .5 .05"/>
    </default>
  </default>
  <worldbody>
    <body mocap="true" pos="-.1 .05 0" zaxis=".5 0 1">
      <geom type="capsule" size=".1 .1" group="1" condim="1"/>
    </body>
    <geom name="+x" class="wall" zaxis="1 0 0" pos="-.5 0 -.25"/>
    <geom name="-x" class="wall" zaxis="-1 0 0" pos=".5 0 -.25"/>
    <geom name="+y" class="wall" zaxis="0 1 0" pos="0 -.5 -.25"/>
    <geom name="-y" class="wall" zaxis="0 -1 0" pos="0 .5 -.25"/>
    <flexcomp type="grid" count="8 8 8" spacing=".07 .07 .07"
              pos="0 0 1" dim="3" radius=".005" mass="5"
              name="softbody">
      <edge damping="1"/>
      <contact selfcollide="none"/>
      <elasticity young="5e4"/>
    </flexcomp>
  </worldbody>
</mujoco>
)MJCF");
}

std::string writePancakeTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <asset>
    <texture name="texplane" type="2d" builtin="checker"
             rgb1=".2 .3 .4" rgb2=".1 .15 .2" width="64" height="64"/>
    <material name="matplane" texture="texplane" texrepeat="10 10"
              texuniform="true"/>
  </asset>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" material="matplane"
          condim="1"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("pancake.xml", R"MJCF(
<mujoco model="Pancake">
  <include file="scene.xml"/>
  <option timestep=".001" solver="CG" tolerance="1e-6"
          integrator="implicitfast"/>
  <default>
    <default class="wall">
      <geom type="plane" size=".5 .5 .05"/>
    </default>
  </default>
  <worldbody>
    <flexcomp type="disc" count="9 9 1" spacing=".1 .1 .1"
              pos="0 0 .5" radius=".01" mass=".5"
              name="plate" dim="2">
      <contact condim="3" solref=".01 1" solimp=".95 .99 .0001"/>
      <edge equality="true" damping="10"/>
      <elasticity poisson="0" thickness=".008" young="3e5"
                  elastic2d="bend"/>
    </flexcomp>
  </worldbody>
</mujoco>
)MJCF");
}

std::string writePlateTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <asset>
    <texture name="texplane" type="2d" builtin="checker"
             rgb1=".2 .3 .4" rgb2=".1 .15 .2" width="64" height="64"/>
    <material name="matplane" texture="texplane" texrepeat="10 10"
              texuniform="true"/>
  </asset>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" material="matplane"
          condim="1"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("plate.xml", R"MJCF(
<mujoco model="Plate">
  <include file="scene.xml"/>
  <option solver="CG" tolerance="1e-6" integrator="implicitfast"/>
  <worldbody>
    <body mocap="true" pos="-.1 .05 0" zaxis=".5 0 1">
      <geom type="capsule" size=".1 .1" group="1"/>
    </body>
    <flexcomp type="grid" count="16 16 1" spacing=".05 .05 .05"
              pos="0 0 1" radius=".001" mass="100" name="plate">
      <contact condim="3" solref=".01 1" solimp=".95 .99 .0001"/>
      <edge equality="true" damping=".001"/>
      <elasticity poisson="0" thickness=".01" young="3e7"
                  elastic2d="bend"/>
    </flexcomp>
  </worldbody>
</mujoco>
)MJCF");
}

std::string writeTrampolineTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("trampoline.xml", R"MJCF(
<mujoco model="Trampoline">
  <include file="scene.xml"/>
  <option timestep=".001" solver="CG" tolerance="1e-6"
          integrator="implicitfast"/>
  <worldbody>
    <body name="ball" pos=".2 0 1.5">
      <freejoint/>
      <geom type="sphere" size=".1"/>
    </body>
    <flexcomp type="grid" count="16 16 1" spacing=".1 .1 .1"
              pos="0 0 1" radius=".001" mass="10" name="plate" dim="2">
      <contact condim="3" solref=".01 1" solimp=".95 .99 .0001"/>
      <edge equality="false" damping="10"/>
      <elasticity young="3e5" poisson="0" thickness=".01"
                  elastic2d="stretch"/>
      <pin id="0 15 240 255"/>
    </flexcomp>
  </worldbody>
</mujoco>
)MJCF");
}

std::string writePinchTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <asset>
    <texture name="texplane" type="2d" builtin="checker"
             rgb1=".2 .3 .4" rgb2=".1 .15 .2" width="64" height="64"/>
    <material name="matplane" texture="texplane" texrepeat="10 10"
              texuniform="true"/>
  </asset>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" material="matplane"
          condim="1"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("pinch.xml", R"MJCF(
<mujoco>
  <include file="scene.xml"/>
  <option timestep=".002"/>
  <worldbody>
    <body name="gripper" pos="0 0 .5">
      <joint name="lift" type="slide" axis="0 0 1" damping="50"/>
      <geom type="box" size=".2 .05 .02" rgba=".5 .5 .5 1"/>
      <body name="left_finger" pos="-.1 0 -.1">
        <joint name="left_slide" type="slide" axis="1 0 0" damping="10"/>
        <geom type="box" size=".02 .1 .1" rgba=".8 .2 .2 1"/>
      </body>
      <body name="right_finger" pos=".1 0 -.1">
        <joint name="right_slide" type="slide" axis="-1 0 0" damping="10"/>
        <geom type="box" size=".02 .1 .1" rgba=".8 .2 .2 1"/>
      </body>
    </body>
    <flexcomp name="cloth" type="grid" dim="2" count="9 9 1"
              spacing=".05 .05 .05" pos="0 0 .1" radius=".01">
      <edge equality="true"/>
    </flexcomp>
  </worldbody>
  <equality>
    <joint joint1="right_slide" joint2="left_slide"/>
  </equality>
  <tendon>
    <fixed name="grasp">
      <joint joint="right_slide" coef="1"/>
      <joint joint="left_slide" coef="1"/>
    </fixed>
  </tendon>
  <actuator>
    <position name="lift" joint="lift" kp="600" dampratio="1"
              ctrlrange="-1 1"/>
    <position name="grasp" tendon="grasp" kp="200" dampratio="1"
              ctrlrange="0 1"/>
  </actuator>
</mujoco>
)MJCF");
}

std::string writeWeldedMannequinTestScene(const TempMjcfDirectory &source) {
  return source.write("mannequin.xml", R"MJCF(
<mujoco model="Welded Mannequin">
  <option timestep=".005"/>
  <asset>
    <texture name="bodytex" type="cube" builtin="flat" width="32" height="32"
             rgb1=".8 .6 .4" rgb2=".8 .6 .4"/>
    <material name="bodymat" texture="bodytex" texuniform="true"
              rgba=".8 .6 .4 1"/>
  </asset>
  <default>
    <default class="body">
      <geom type="capsule" size=".05" density="500" material="bodymat"/>
    </default>
  </default>
  <worldbody>
    <geom name="floor" type="plane" size="0 0 .05"/>
    <body name="torso" pos="0 0 1.25" childclass="body">
      <freejoint name="root"/>
      <geom name="torso_geom" fromto="0 -.08 0 0 .08 0" size=".08"/>
      <body name="head" pos="0 0 .2">
        <geom name="head_geom" type="sphere" size=".1"/>
      </body>
      <body name="pelvis" pos="0 0 -.25">
        <geom name="pelvis_geom" fromto="0 -.1 0 0 .1 0" size=".08"/>
        <body name="leg_left" pos="0 .08 -.05">
          <geom name="leg_left_geom" fromto="0 0 0 0 0 -.55"/>
        </body>
        <body name="leg_right" pos="0 -.08 -.05">
          <geom name="leg_right_geom" fromto="0 0 0 0 0 -.55"/>
        </body>
      </body>
      <body name="arm_left" pos="0 .15 .05">
        <geom name="arm_left_geom" fromto="0 0 0 0 .35 -.05" size=".04"/>
      </body>
      <body name="arm_right" pos="0 -.15 .05">
        <geom name="arm_right_geom" fromto="0 0 0 0 -.35 -.05"
              size=".04"/>
      </body>
    </body>
  </worldbody>
</mujoco>
)MJCF");
}

std::string writeMovingPinnedFlexTestScene(const TempMjcfDirectory &source) {
  return source.write("moving_pin.xml", R"MJCF(
<mujoco model="moving pin">
  <option timestep=".001"/>
  <worldbody>
    <body name="hand" pos="0 0 .5">
      <joint name="lift" type="slide" axis="0 0 1" range="0 1"/>
      <geom type="box" size=".1 .1 .05"/>
      <body name="finger">
        <joint name="finger_joint" type="slide" axis="1 0 0"/>
        <geom type="box" size=".02 .1 .1" pos="0 0 -.1"/>
        <flexcomp name="pad" type="grid" count="2 2 1"
                  spacing=".05 .05 .05" pos="0 0 -.2" dim="2" mass=".1">
          <edge equality="true"/>
          <pin id="0 1"/>
        </flexcomp>
      </body>
    </body>
  </worldbody>
  <actuator>
    <position name="lift" joint="lift" kp="200" ctrlrange="0 1"/>
  </actuator>
</mujoco>
)MJCF");
}

std::string writeSliderTendonTestScene(const TempMjcfDirectory &source) {
  return source.write("slider_tendon.xml", R"MJCF(
<mujoco model="slider tendon">
  <option gravity="0 0 0" timestep=".001"/>
  <worldbody>
    <body name="base">
      <geom type="box" size=".05 .05 .05"/>
      <body name="right" pos=".2 0 0">
        <joint name="right_joint" type="slide" axis="-1 0 0"/>
        <geom type="box" size=".02 .04 .04"/>
      </body>
      <body name="left" pos="-.2 0 0">
        <joint name="left_joint" type="slide" axis="1 0 0"/>
        <geom type="box" size=".02 .04 .04"/>
      </body>
    </body>
  </worldbody>
  <equality>
    <joint joint1="right_joint" joint2="left_joint"/>
  </equality>
  <tendon>
    <fixed name="grasp">
      <joint joint="right_joint" coef="1"/>
      <joint joint="left_joint" coef="1"/>
    </fixed>
  </tendon>
  <actuator>
    <position name="grasp" tendon="grasp" kp="200" dampratio="1"
              ctrlrange="0 .2"/>
  </actuator>
</mujoco>
)MJCF");
}

std::string
writeOneWayCollisionFilterTestScene(const TempMjcfDirectory &source) {
  return source.write("one_way_filter.xml", R"MJCF(
<mujoco model="one way filter">
  <option timestep=".001"/>
  <worldbody>
    <geom name="floor" type="plane" size="2 2 .1"
          contype="1" conaffinity="1"/>
    <body name="box" pos="0 0 1">
      <freejoint/>
      <geom type="box" size=".1 .1 .1" mass="1"
            contype="2" conaffinity="1"/>
    </body>
  </worldbody>
</mujoco>
)MJCF");
}

std::string writePinnedVolumePadTestScene(const TempMjcfDirectory &source) {
  constexpr int segments = 24;
  constexpr int rings = 8;
  std::ostringstream mesh;
  mesh << "v 0 0 .074\n";
  for (int ring = 0; ring < rings; ++ring) {
    const double latitude = (ring + 1) * std::numbers::pi / (2.0 * rings);
    const double radial = 0.096 * std::sin(latitude);
    const double height = 0.074 * std::cos(latitude);
    for (int segment = 0; segment < segments; ++segment) {
      const double angle = 2.0 * std::numbers::pi * segment / segments;
      mesh << "v " << radial * std::cos(angle) << ' '
           << radial * std::sin(angle) << ' ' << height << '\n';
    }
  }
  const int baseCenter = 2 + rings * segments;
  mesh << "v 0 0 0\n";
  for (int segment = 0; segment < segments; ++segment)
    mesh << "f 1 " << 2 + segment << ' ' << 2 + (segment + 1) % segments
         << '\n';
  for (int ring = 0; ring + 1 < rings; ++ring) {
    const int current = 2 + ring * segments;
    const int next = current + segments;
    for (int segment = 0; segment < segments; ++segment) {
      const int adjacent = (segment + 1) % segments;
      mesh << "f " << current + segment << ' ' << next + segment << ' '
           << next + adjacent << '\n';
      mesh << "f " << current + segment << ' ' << next + adjacent << ' '
           << current + adjacent << '\n';
    }
  }
  const int base = 2 + (rings - 1) * segments;
  for (int segment = 0; segment < segments; ++segment)
    mesh << "f " << baseCenter << ' ' << base + (segment + 1) % segments << ' '
         << base + segment << '\n';
  source.write("pad.obj", mesh.str());
  return source.write("pinned_volume_pad.xml", R"MJCF(
<mujoco model="pinned volume pad">
  <option timestep=".001"/>
  <worldbody>
    <body name="finger" pos="0 0 .5">
      <geom type="box" size=".05 .05 .05"/>
      <flexcomp name="pad" type="mesh" file="pad.obj" euler="0 -90 0"
                pos="0 0 -.15" origin="0 0 0" dim="3" mass=".5"
                dof="trilinear">
        <elasticity young="1e4" poisson=".1" damping=".05"/>
        <contact selfcollide="none" internal="false"/>
        <pin id="0 1 2 3"/>
      </flexcomp>
    </body>
  </worldbody>
</mujoco>
)MJCF");
}

// MuJoCo 3.10 instantiates strain equalities per cell, which is softer than the
// per-flex constraint of earlier versions, so the pads state their
// solref/solimp instead of relying on the defaults.
std::string writeStrainGripperTestScene(const TempMjcfDirectory &source) {
  source.write("scene.xml", R"MJCF(
<mujoco>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1"/>
  </worldbody>
</mujoco>
)MJCF");
  return source.write("strain_gripper.xml", R"MJCF(
<mujoco model="Gripper">
  <include file="scene.xml"/>
  <option cone="elliptic" impratio="10" integrator="implicitfast"/>
  <worldbody>
    <body>
      <freejoint/>
      <geom type="box" size=".46 .5 .4" pos="0 0 1.5"
            rgba=".5 .5 0 1" condim="6"/>
    </body>
    <body name="column_00" pos=".7 .4 .5">
      <geom type="box" size=".1 .1 .5" rgba=".2 .2 .2 1"/>
      <flexcomp type="box" pos="-.24 0 .1" dim="3"
                spacing=".03 .01 .01" radius=".001" rgba="0 .7 .7 1"
                mass=".5" name="left" dof="trilinear">
        <edge equality="strain" solref="-2000 -40"
              solimp=".95 .999 .0001"/>
        <contact selfcollide="none" internal="false" friction="3"/>
        <pin id="4 5 6 7"/>
      </flexcomp>
    </body>
    <body name="column_01" pos=".7 -.4 .5">
      <geom type="box" size=".1 .1 .5" rgba=".2 .2 .2 1"/>
      <flexcomp type="box" pos="-.24 0 .1" dim="3"
                spacing=".03 .01 .01" radius=".001" rgba="0 .7 .7 1"
                mass=".5" name="right" dof="trilinear">
        <edge equality="strain" solref="-2000 -40"
              solimp=".95 .999 .0001"/>
        <contact selfcollide="none" internal="false" friction="3"/>
        <pin id="4 5 6 7"/>
      </flexcomp>
    </body>
    <body name="column_02" pos="-.7 .4 .5">
      <geom type="box" size=".1 .1 .5" rgba=".2 .2 .2 1"/>
      <flexcomp type="box" pos=".24 0 .1" dim="3"
                spacing=".03 .01 .01" radius=".001" rgba="0 .7 .7 1"
                mass=".5" name="bottom" dof="trilinear">
        <edge equality="strain" solref="-2000 -40"
              solimp=".95 .999 .0001"/>
        <contact selfcollide="none" internal="false" friction="3"/>
        <pin id="0 1 2 3"/>
      </flexcomp>
    </body>
    <body name="column_03" pos="-.7 -.4 .5">
      <geom type="box" size=".1 .1 .5" rgba=".2 .2 .2 1"/>
      <flexcomp type="box" pos=".24 0 .1" dim="3"
                spacing=".03 .01 .01" radius=".001" rgba="0 .7 .7 1"
                mass=".5" name="top" dof="trilinear">
        <edge equality="strain" solref="-2000 -40"
              solimp=".95 .999 .0001"/>
        <contact selfcollide="none" internal="false" friction="3"/>
        <pin id="0 1 2 3"/>
      </flexcomp>
    </body>
  </worldbody>
</mujoco>
)MJCF");
}

std::string writePulleyCableTestScene(const TempMjcfDirectory &source) {
  return source.write("pulley.xml", R"MJCF(
<mujoco model="Pulley">
  <option><flag gravity="disable"/></option>
  <asset>
    <texture name="texcyl" type="2d" builtin="checker" rgb1=".3 .3 .3"
             rgb2=".15 .15 .15" width="64" height="64"/>
    <material name="matcyl" reflectance=".3" texture="texcyl"
              texrepeat="3 3" texuniform="true"/>
  </asset>
  <worldbody>
    <flexcomp name="cable" type="circle" count="40 1 1"
              spacing=".15 1 1" dim="1" radius=".02" pos="0 0 1"
              rgba="1 0 0 1">
      <edge equality="true"/>
    </flexcomp>
    <body name="left" pos="-.7 0 1">
      <joint name="expand_left" type="slide" axis="-1 0 0"
             range="0 2" damping="20"/>
      <joint name="rotate" type="hinge" axis="0 0 1"/>
      <geom type="cylinder" size=".2 .2" density="1" material="matcyl"/>
    </body>
    <body name="right" pos=".7 0 1">
      <joint name="expand_right" type="slide" axis="1 0 0"
             range="0 2" damping="20"/>
      <joint type="hinge" axis="0 0 1"/>
      <geom type="cylinder" size=".2 .2" density="1" material="matcyl"/>
    </body>
  </worldbody>
  <actuator>
    <position name="expand_left" joint="expand_left" ctrlrange="0 2" kp="100"/>
    <position name="expand_right" joint="expand_right" ctrlrange="0 2" kp="100"/>
    <velocity name="rotate" joint="rotate" ctrlrange="0 8"/>
  </actuator>
  <keyframe><key ctrl=".7 .7 8"/></keyframe>
</mujoco>
)MJCF");
}

template <class Provider>
void expectMovingBodyPinsFollow(Provider &provider, float tolerance) {
  TempMjcfDirectory source;
  PhScene3d scene;
  scene.getRootNode()->addChild(
      importMujocoScene(writeMovingPinnedFlexTestScene(source)));
  auto *finger = findDescendant(scene.getRootNode(), "finger");
  auto *hand = findDescendant(scene.getRootNode(), "hand");
  ASSERT_NE(finger, nullptr);
  ASSERT_NE(hand, nullptr);
  auto *fingerBody = finger->getComponent<PhRigidBodyComponent3d>();
  auto *actuator = hand->getComponent<PhActuatorComponent3d>();
  ASSERT_NE(fingerBody, nullptr);
  ASSERT_NE(actuator, nullptr);
  actuator->setControl(0.2f);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  ASSERT_EQ(snapshot.deformables[0].pins.size(), 2u);

  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  for (int i = 0; i < 300; ++i)
    physics->step(0.001);
  PhPhysicsWriteBack writeBack;
  physics->writeBack(writeBack);
  const auto *fingerState = findBody(writeBack, fingerBody->getId());
  const auto *padState =
      findDeformable(writeBack, snapshot.deformables[0].deformableId);
  ASSERT_NE(fingerState, nullptr);
  ASSERT_NE(padState, nullptr);
  for (const auto &pin : snapshot.deformables[0].pins) {
    ASSERT_LT(pin.vertex, padState->worldVertices.size());
    const PhVector4f expected(fingerState->worldTransform.toMatrix() *
                              PhVector4f(pin.localAnchor.x(),
                                         pin.localAnchor.y(),
                                         pin.localAnchor.z(), 1.0f));
    EXPECT_LT((padState->worldVertices[pin.vertex] -
               PhVector3f(expected.x(), expected.y(), expected.z()))
                  .norm(),
              tolerance);
  }
}

template <class Provider>
void expectSliderTendonClosesSymmetrically(Provider &provider,
                                           float tolerance) {
  TempMjcfDirectory source;
  PhScene3d scene;
  scene.getRootNode()->addChild(
      importMujocoScene(writeSliderTendonTestScene(source)));
  auto *right = findDescendant(scene.getRootNode(), "right");
  auto *left = findDescendant(scene.getRootNode(), "left");
  ASSERT_NE(right, nullptr);
  ASSERT_NE(left, nullptr);
  auto *rightBody = right->getComponent<PhRigidBodyComponent3d>();
  auto *leftBody = left->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(rightBody, nullptr);
  ASSERT_NE(leftBody, nullptr);

  auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.joints.size(), 2u);
  ASSERT_EQ(snapshot.jointCouplings.size(), 1u);
  ASSERT_EQ(snapshot.tendons.size(), 1u);
  ASSERT_EQ(snapshot.actuators.size(), 1u);
  EXPECT_GT(snapshot.actuators[0].damping, 0.0f);
  snapshot.actuators[0].control = 0.12f;
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  for (int i = 0; i < 500; ++i)
    physics->step(0.001);

  PhPhysicsWriteBack writeBack;
  physics->writeBack(writeBack);
  const auto *rightState = findBody(writeBack, rightBody->getId());
  const auto *leftState = findBody(writeBack, leftBody->getId());
  ASSERT_NE(rightState, nullptr);
  ASSERT_NE(leftState, nullptr);
  const float rightTravel = 0.2f - rightState->worldTransform.position().x();
  const float leftTravel = leftState->worldTransform.position().x() + 0.2f;
  EXPECT_GT(rightTravel, 0.015f);
  EXPECT_GT(leftTravel, 0.015f);
  EXPECT_LT(rightTravel, 0.15f);
  EXPECT_LT(leftTravel, 0.15f);
  EXPECT_NEAR(rightTravel, leftTravel, tolerance);
}

template <class Provider>
void expectMujocoEitherCollisionFilter(Provider &provider) {
  TempMjcfDirectory source;
  PhScene3d scene;
  scene.getRootNode()->addChild(
      importMujocoScene(writeOneWayCollisionFilterTestScene(source)));
  auto *box = findDescendant(scene.getRootNode(), "box");
  ASSERT_NE(box, nullptr);
  auto *boxBody = box->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(boxBody, nullptr);

  const auto snapshot = scene.buildPhysicsSnapshot();
  EXPECT_EQ(snapshot.world.collisionFilterMode,
            PhPhysicsCollisionFilterMode::Either);
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  for (int i = 0; i < 1500; ++i)
    physics->step(0.001);

  PhPhysicsWriteBack writeBack;
  physics->writeBack(writeBack);
  const auto *boxState = findBody(writeBack, boxBody->getId());
  ASSERT_NE(boxState, nullptr);
  EXPECT_GT(boxState->worldTransform.position().y(), 0.08f);
  EXPECT_LT(boxState->worldTransform.position().y(), 0.13f);
}

template <class Provider>
void expectPinnedVolumePadKeepsShape(Provider &provider) {
  TempMjcfDirectory source;
  PhScene3d scene;
  const auto path = writePinnedVolumePadTestScene(source);
  char error[1024] = {};
  auto *model = mj_loadXML(path.c_str(), nullptr, error, sizeof(error));
  ASSERT_NE(model, nullptr) << error;
  mj_deleteModel(model);
  scene.getRootNode()->addChild(importMujocoScene(path));
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  ASSERT_EQ(snapshot.deformables[0].dimension, 3);
  ASSERT_EQ(snapshot.deformables[0].dof, PhPhysicsDeformableDof::Trilinear);
  EXPECT_FLOAT_EQ(snapshot.deformables[0].young, 1.0e4f);
  ASSERT_EQ(snapshot.deformables[0].controlPins.size(), 4u);
  ASSERT_GE(snapshot.deformables[0].pins.size(), 4u);

  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  PhPhysicsWriteBack initial;
  physics->writeBack(initial);
  ASSERT_EQ(initial.deformables.size(), 1u);
  for (int i = 0; i < 1000; ++i)
    physics->step(0.001);

  PhPhysicsWriteBack writeBack;
  physics->writeBack(writeBack);
  const auto *pad =
      findDeformable(writeBack, snapshot.deformables[0].deformableId);
  ASSERT_NE(pad, nullptr);
  ASSERT_EQ(pad->worldVertices.size(), snapshot.deformables[0].vertices.size());
  ASSERT_EQ(initial.deformables[0].worldVertices.size(),
            pad->worldVertices.size());
  PhVector3f initialCenter = PhVector3f::Zero();
  PhVector3f finalCenter = PhVector3f::Zero();
  for (size_t i = 0; i < pad->worldVertices.size(); ++i) {
    initialCenter += initial.deformables[0].worldVertices[i];
    finalCenter += pad->worldVertices[i];
  }
  initialCenter /= static_cast<float>(pad->worldVertices.size());
  finalCenter /= static_cast<float>(pad->worldVertices.size());
  float initialSquaredRadius = 0.0f;
  float finalSquaredRadius = 0.0f;
  float minimumY = std::numeric_limits<float>::max();
  float maximumY = std::numeric_limits<float>::lowest();
  for (size_t i = 0; i < pad->worldVertices.size(); ++i) {
    const auto &vertex = pad->worldVertices[i];
    initialSquaredRadius +=
        (initial.deformables[0].worldVertices[i] - initialCenter).squaredNorm();
    finalSquaredRadius += (vertex - finalCenter).squaredNorm();
    minimumY = std::min(minimumY, vertex.y());
    maximumY = std::max(maximumY, vertex.y());
  }
  EXPECT_GT(finalSquaredRadius, 0.64f * initialSquaredRadius);
  EXPECT_LT(finalSquaredRadius, 1.44f * initialSquaredRadius);
  EXPECT_GT(minimumY, 0.15f);
  EXPECT_LT(maximumY - minimumY, 0.3f);
}

template <class Provider>
void expectStrainGripperSupportsPayload(Provider &provider) {
  TempMjcfDirectory source;
  const auto path = writeStrainGripperTestScene(source);
  char error[1024] = {};
  auto *model = mj_loadXML(path.c_str(), nullptr, error, sizeof(error));
  ASSERT_NE(model, nullptr) << error;
  ASSERT_EQ(model->nflex, 4);
  for (int flex = 0; flex < model->nflex; ++flex) {
    EXPECT_EQ(model->flex_interp[flex], 1);
    EXPECT_EQ(model->flex_nodenum[flex], 8);
    EXPECT_EQ(model->flex_edgeequality[flex], 3);
    EXPECT_DOUBLE_EQ(model->flex_friction[3 * flex], 3.0);
  }
  mj_deleteModel(model);

  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  const auto snapshot = scene.buildPhysicsSnapshot();
  const auto *settings = dynamic_cast<const PhMujocoSettingsResource *>(
      snapshot.world.settings.get());
  ASSERT_NE(settings, nullptr);
  EXPECT_EQ(settings->getCone(), mjCONE_ELLIPTIC);
  EXPECT_DOUBLE_EQ(settings->getImpedanceRatio(), 10.0);
  ASSERT_EQ(snapshot.deformables.size(), 4u);
  for (const auto &deformable : snapshot.deformables) {
    EXPECT_EQ(deformable.dimension, 3);
    EXPECT_EQ(deformable.dof, PhPhysicsDeformableDof::Trilinear);
    EXPECT_EQ(deformable.equality, PhPhysicsDeformableEquality::Strain);
    EXPECT_FLOAT_EQ(deformable.friction.x(), 3.0f);
    EXPECT_EQ(deformable.controlPins.size(), 4u);
    EXPECT_GE(deformable.pins.size(), 4u);
  }

  const PhPhysicsBodyDesc *payload = nullptr;
  for (const auto &body : snapshot.bodies) {
    if (body.motion != PhPhysicsBodyMotion::Dynamic)
      continue;
    ASSERT_EQ(payload, nullptr);
    payload = &body;
  }
  ASSERT_NE(payload, nullptr);

  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  PhPhysicsWriteBack initial;
  physics->writeBack(initial);
  ASSERT_EQ(initial.deformables.size(), 4u);
  for (int i = 0; i < 1000; ++i)
    physics->step(0.002);

  PhPhysicsWriteBack settled;
  physics->writeBack(settled);
  const auto *settledPayload = findBody(settled, payload->bodyId);
  ASSERT_NE(settledPayload, nullptr);
  for (int i = 0; i < 1000; ++i)
    physics->step(0.002);

  PhPhysicsWriteBack writeBack;
  physics->writeBack(writeBack);
  const auto *payloadState = findBody(writeBack, payload->bodyId);
  ASSERT_NE(payloadState, nullptr);
  const auto &payloadPosition = payloadState->worldTransform.position();
  EXPECT_TRUE(std::isfinite(payloadPosition.x()) &&
              std::isfinite(payloadPosition.y()) &&
              std::isfinite(payloadPosition.z()));
  EXPECT_GT(payloadState->worldTransform.position().y(), -0.7f);
  EXPECT_LT(payloadState->worldTransform.position().y(), -0.3f);
  EXPECT_LT(std::abs(payloadState->worldTransform.position().x()), 0.3f);
  EXPECT_LT(std::abs(payloadState->worldTransform.position().z()), 0.3f);
  EXPECT_LT(std::abs(payloadPosition.y() -
                     settledPayload->worldTransform.position().y()),
            0.05f);

  for (size_t deformableIndex = 0;
       deformableIndex < snapshot.deformables.size(); ++deformableIndex) {
    const auto &deformable = snapshot.deformables[deformableIndex];
    const auto *finalPad = findDeformable(writeBack, deformable.deformableId);
    ASSERT_NE(finalPad, nullptr);
    const auto *initialPad = findDeformable(initial, deformable.deformableId);
    ASSERT_NE(initialPad, nullptr);
    ASSERT_EQ(finalPad->worldVertices.size(), initialPad->worldVertices.size());
    PhVector3f initialCenter = PhVector3f::Zero();
    PhVector3f finalCenter = PhVector3f::Zero();
    for (size_t vertex = 0; vertex < finalPad->worldVertices.size(); ++vertex) {
      const auto &position = finalPad->worldVertices[vertex];
      EXPECT_TRUE(std::isfinite(position.x()) && std::isfinite(position.y()) &&
                  std::isfinite(position.z()));
      initialCenter += initialPad->worldVertices[vertex];
      finalCenter += finalPad->worldVertices[vertex];
    }
    initialCenter /= static_cast<float>(initialPad->worldVertices.size());
    finalCenter /= static_cast<float>(finalPad->worldVertices.size());
    float initialSquaredRadius = 0.0f;
    float finalSquaredRadius = 0.0f;
    float maximumDisplacement = 0.0f;
    for (size_t vertex = 0; vertex < finalPad->worldVertices.size(); ++vertex) {
      initialSquaredRadius +=
          (initialPad->worldVertices[vertex] - initialCenter).squaredNorm();
      finalSquaredRadius +=
          (finalPad->worldVertices[vertex] - finalCenter).squaredNorm();
      maximumDisplacement =
          std::max(maximumDisplacement, (finalPad->worldVertices[vertex] -
                                         initialPad->worldVertices[vertex])
                                            .norm());
    }
    EXPECT_LT((finalCenter - initialCenter).norm(), 0.12f);
    EXPECT_GT(finalSquaredRadius, 0.64f * initialSquaredRadius);
    EXPECT_LT(finalSquaredRadius, 1.44f * initialSquaredRadius);
    EXPECT_GT(maximumDisplacement, 0.003f);

    float maximumEdgeStrain = 0.0f;
    std::set<uint64_t> edges;
    for (size_t tetrahedron = 0; tetrahedron + 3 < deformable.elements.size();
         tetrahedron += 4) {
      for (size_t first = 0; first < 4; ++first) {
        for (size_t second = first + 1; second < 4; ++second) {
          uint32_t a = deformable.elements[tetrahedron + first];
          uint32_t b = deformable.elements[tetrahedron + second];
          if (a > b)
            std::swap(a, b);
          if (!edges.insert((static_cast<uint64_t>(a) << 32) | b).second)
            continue;
          const float restLength =
              (initialPad->worldVertices[b] - initialPad->worldVertices[a])
                  .norm();
          if (restLength <= 1.0e-6f)
            continue;
          const float finalLength =
              (finalPad->worldVertices[b] - finalPad->worldVertices[a]).norm();
          maximumEdgeStrain = std::max(
              maximumEdgeStrain, std::abs(finalLength / restLength - 1.0f));
        }
      }
    }
    // MuJoCo 3.10 gives the authored flex mass to the unpinned node bodies
    // only, so the pads carry twice the moving mass earlier versions gave them
    // and stretch further under the same payload.
    EXPECT_LT(maximumEdgeStrain, 0.55f);
  }
}

PhPhysicsSceneSnapshot makeImportedFlagSnapshot() {
  TempMjcfDirectory source;
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(writeFlagTestScene(source)));
  return scene.buildPhysicsSnapshot();
}

template <class Provider>
PhPhysicsWriteBack runImportedFlag(Provider &provider,
                                   PhPhysicsSceneSnapshot snapshot) {
  auto physics = provider.createWorld(snapshot.world);
  if (!physics)
    return {};
  physics->rebuild(snapshot);
  for (int i = 0; i < 500; ++i)
    physics->step(0.002);
  PhPhysicsWriteBack result;
  physics->writeBack(result);
  return result;
}

template <class Provider>
void expectImportedFlagFlaps(Provider &provider, float fixedTolerance,
                             PhPhysicsWriteBack *windyResult = nullptr) {
  const auto snapshot = makeImportedFlagSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  ASSERT_EQ(snapshot.deformables[0].fixedVertices, std::vector<uint32_t>({0}));

  auto calmSnapshot = snapshot;
  calmSnapshot.world.fluidVelocity.setZero();
  const auto calm = runImportedFlag(provider, std::move(calmSnapshot));
  const auto windy = runImportedFlag(provider, snapshot);
  ASSERT_EQ(calm.deformables.size(), 1u);
  ASSERT_EQ(windy.deformables.size(), 1u);
  ASSERT_EQ(calm.deformables[0].worldVertices.size(), 171u);
  ASSERT_EQ(windy.deformables[0].worldVertices.size(), 171u);

  const PhVector4f authoredFixed(
      snapshot.deformables[0].worldTransform.toMatrix() *
      PhVector4f(snapshot.deformables[0].vertices[0].x(),
                 snapshot.deformables[0].vertices[0].y(),
                 snapshot.deformables[0].vertices[0].z(), 1.0f));
  const PhVector3f fixedPosition(authoredFixed.x(), authoredFixed.y(),
                                 authoredFixed.z());
  EXPECT_LT((windy.deformables[0].worldVertices[0] - fixedPosition).norm(),
            fixedTolerance);

  float maximumWindDifference = 0.0f;
  for (size_t i = 1; i < windy.deformables[0].worldVertices.size(); ++i) {
    const auto &windyVertex = windy.deformables[0].worldVertices[i];
    const auto &calmVertex = calm.deformables[0].worldVertices[i];
    EXPECT_TRUE(std::isfinite(windyVertex.x()) &&
                std::isfinite(windyVertex.y()) &&
                std::isfinite(windyVertex.z()));
    maximumWindDifference =
        std::max(maximumWindDifference, (windyVertex - calmVertex).norm());
  }
  EXPECT_GT(maximumWindDifference, 0.005f);
  if (windyResult)
    *windyResult = windy;
}

float flagSpanRatio(const PhPhysicsSceneSnapshot &snapshot,
                    const PhPhysicsWriteBack &writeBack) {
  const auto &authored = snapshot.deformables[0].vertices;
  size_t farthestVertex = 0;
  for (size_t i = 1; i < authored.size(); ++i)
    if ((authored[i] - authored[0]).squaredNorm() >
        (authored[farthestVertex] - authored[0]).squaredNorm())
      farthestVertex = i;
  const float authoredSpan =
      (authored[farthestVertex] - authored[0])
          .cwiseProduct(snapshot.deformables[0].worldTransform.scale())
          .norm();
  const auto &simulated = writeBack.deformables[0].worldVertices;
  return (simulated[farthestVertex] - simulated[0]).norm() / authoredSpan;
}

PhPhysicsSceneSnapshot makeImportedFloppySnapshot() {
  TempMjcfDirectory source;
  PhScene3d scene;
  scene.getRootNode()->addChild(
      importMujocoScene(writeFloppyTestScene(source)));
  return scene.buildPhysicsSnapshot();
}

float tetrahedralVolume(const PhPhysicsDeformableDesc &deformable,
                        const std::vector<PhVector3f> &vertices) {
  float volume = 0.0f;
  for (size_t i = 0; i + 3 < deformable.elements.size(); i += 4) {
    const uint32_t a = deformable.elements[i];
    const uint32_t b = deformable.elements[i + 1];
    const uint32_t c = deformable.elements[i + 2];
    const uint32_t d = deformable.elements[i + 3];
    if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size() ||
        d >= vertices.size())
      continue;
    volume += std::abs((vertices[b] - vertices[a])
                           .cross(vertices[c] - vertices[a])
                           .dot(vertices[d] - vertices[a])) /
              6.0f;
  }
  return volume;
}

template <class Provider>
void expectImportedFloppySimulates(Provider &provider) {
  auto snapshot = makeImportedFloppySnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  ASSERT_EQ(snapshot.deformables[0].dimension, 3);
  ASSERT_EQ(snapshot.joints.size(), 1u);
  ASSERT_EQ(snapshot.actuators.size(), 1u);
  snapshot.actuators[0].control = 0.0f;
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  PhPhysicsWriteBack initial;
  physics->writeBack(initial);
  ASSERT_EQ(initial.deformables.size(), 1u);
  ASSERT_EQ(initial.deformables[0].worldVertices.size(),
            snapshot.deformables[0].vertices.size());

  const auto shapeDifference = [&initial](const PhPhysicsDeformableWriteBack
                                              &deformable) {
    double squaredDifference = 0.0;
    double squaredReference = 0.0;
    for (size_t i = 0; i < deformable.worldVertices.size(); ++i)
      for (size_t j = i + 1; j < deformable.worldVertices.size(); ++j) {
        const double reference = (initial.deformables[0].worldVertices[i] -
                                  initial.deformables[0].worldVertices[j])
                                     .norm();
        const double current =
            (deformable.worldVertices[i] - deformable.worldVertices[j]).norm();
        squaredDifference += (current - reference) * (current - reference);
        squaredReference += reference * reference;
      }
    return static_cast<float>(std::sqrt(squaredDifference / squaredReference));
  };
  float maximumShapeDifference = 0.0f;
  float maximumEdgeRatio = 1.0f;
  float minimumVolumeRatio = 1.0f;
  int invertedTetrahedra = 0;
  PhPhysicsWriteBack preContact;
  for (int i = 0; i < 90; ++i) {
    physics->syncFromScene(snapshot);
    physics->step(1.0 / 60.0);
    PhPhysicsWriteBack sample;
    physics->writeBack(sample);
    ASSERT_EQ(sample.deformables.size(), 1u);
    maximumShapeDifference = std::max(maximumShapeDifference,
                                      shapeDifference(sample.deformables[0]));
    const auto &reference = initial.deformables[0].worldVertices;
    const auto &current = sample.deformables[0].worldVertices;
    for (size_t e = 0; e + 3 < snapshot.deformables[0].elements.size();
         e += 4) {
      const std::array<uint32_t, 4> tetra = {
          snapshot.deformables[0].elements[e],
          snapshot.deformables[0].elements[e + 1],
          snapshot.deformables[0].elements[e + 2],
          snapshot.deformables[0].elements[e + 3]};
      const float referenceSixVolume =
          (reference[tetra[1]] - reference[tetra[0]])
              .cross(reference[tetra[2]] - reference[tetra[0]])
              .dot(reference[tetra[3]] - reference[tetra[0]]);
      const float currentSixVolume =
          (current[tetra[1]] - current[tetra[0]])
              .cross(current[tetra[2]] - current[tetra[0]])
              .dot(current[tetra[3]] - current[tetra[0]]);
      if (referenceSixVolume * currentSixVolume < 0.0f)
        ++invertedTetrahedra;
      if (std::abs(referenceSixVolume) > 1.0e-9f)
        minimumVolumeRatio =
            std::min(minimumVolumeRatio,
                     std::abs(currentSixVolume / referenceSixVolume));
      const std::array<std::pair<uint32_t, uint32_t>, 6> edges{{
          {tetra[0], tetra[1]},
          {tetra[0], tetra[2]},
          {tetra[0], tetra[3]},
          {tetra[1], tetra[2]},
          {tetra[1], tetra[3]},
          {tetra[2], tetra[3]},
      }};
      for (const auto &[a, b] : edges) {
        const float referenceLength = (reference[b] - reference[a]).norm();
        if (referenceLength > 1.0e-6f)
          maximumEdgeRatio =
              std::max(maximumEdgeRatio,
                       (current[b] - current[a]).norm() / referenceLength);
      }
    }
    if (i == 11)
      preContact = sample;
  }
  EXPECT_GT(maximumShapeDifference, 0.08f);
  EXPECT_LT(maximumShapeDifference, 0.5f);
  EXPECT_LT(maximumEdgeRatio, 1.6f);
  EXPECT_GT(minimumVolumeRatio, 0.15f);
  EXPECT_EQ(invertedTetrahedra, 0);
  PhPhysicsWriteBack moved;
  physics->writeBack(moved);
  ASSERT_EQ(preContact.deformables.size(), 1u);
  ASSERT_EQ(moved.deformables.size(), 1u);
  ASSERT_EQ(moved.deformables[0].worldVertices.size(),
            initial.deformables[0].worldVertices.size());

  const auto centerOf = [](const PhPhysicsDeformableWriteBack &deformable) {
    PhVector3f center = PhVector3f::Zero();
    for (const auto &vertex : deformable.worldVertices)
      center += vertex;
    return center / static_cast<float>(deformable.worldVertices.size());
  };
  const PhVector3f initialCenter = centerOf(initial.deformables[0]);
  const PhVector3f preContactCenter = centerOf(preContact.deformables[0]);
  const PhVector3f movedCenter = centerOf(moved.deformables[0]);
  EXPECT_NEAR(preContactCenter.y(), initialCenter.y() - 0.5f * 9.81f * 0.04f,
              0.03f);
  EXPECT_LT((preContactCenter - initialCenter)
                .cwiseProduct({1.0f, 0.0f, 1.0f})
                .norm(),
            0.01f);

  const float initialVolume = tetrahedralVolume(
      snapshot.deformables[0], initial.deformables[0].worldVertices);
  const float preContactVolume = tetrahedralVolume(
      snapshot.deformables[0], preContact.deformables[0].worldVertices);
  const float movedVolume = tetrahedralVolume(
      snapshot.deformables[0], moved.deformables[0].worldVertices);
  ASSERT_GT(initialVolume, 0.0f);
  EXPECT_NEAR(preContactVolume, initialVolume, 0.05f * initialVolume);
  EXPECT_GT(movedVolume, 0.7f * initialVolume);
  EXPECT_LT(movedVolume, 1.3f * initialVolume);

  bool allFinite = true;
  for (const auto &vertex : moved.deformables[0].worldVertices) {
    allFinite = allFinite && std::isfinite(vertex.x()) &&
                std::isfinite(vertex.y()) && std::isfinite(vertex.z());
  }
  ASSERT_TRUE(allFinite);
  EXPECT_LT(movedCenter.y(), initialCenter.y() - 0.05f);
  float maximumSpan = 0.0f;
  for (size_t i = 0; i < moved.deformables[0].worldVertices.size(); ++i)
    for (size_t j = i + 1; j < moved.deformables[0].worldVertices.size(); ++j)
      maximumSpan =
          std::max(maximumSpan, (moved.deformables[0].worldVertices[i] -
                                 moved.deformables[0].worldVertices[j])
                                    .norm());
  EXPECT_GT(maximumSpan, 1.0f);
}

PhPhysicsSceneSnapshot makeImportedTrilinearPressSnapshot() {
  TempMjcfDirectory source;
  PhScene3d scene;
  scene.getRootNode()->addChild(
      importMujocoScene(writeTrilinearTestScene(source)));
  return scene.buildPhysicsSnapshot();
}

struct TrilinearPressRun {
  PhPhysicsWriteBack late;
  PhPhysicsWriteBack final;
};

template <typename Provider>
TrilinearPressRun runTrilinearPress(Provider &provider,
                                    PhPhysicsSceneSnapshot snapshot,
                                    float control) {
  snapshot.actuators.front().control = control;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  TrilinearPressRun result;
  for (int i = 0; i < 2000; ++i) {
    world->step(0.001);
    if (i == 1499)
      world->writeBack(result.late);
  }
  world->writeBack(result.final);
  return result;
}

template <typename Provider>
void expectTrilinearPressWorks(Provider &provider,
                               bool checkHorizontalStability,
                               bool checkSettling) {
  const auto snapshot = makeImportedTrilinearPressSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  ASSERT_EQ(snapshot.joints.size(), 1u);
  ASSERT_EQ(snapshot.actuators.size(), 1u);
  const auto baselineRun = runTrilinearPress(provider, snapshot, 0.0f);
  const auto pressedRun = runTrilinearPress(provider, snapshot, 0.25f);
  const auto &baseline = baselineRun.final;
  const auto &pressed = pressedRun.final;

  const auto *baselineBody = findBody(baseline, snapshot.joints[0].bodyId);
  const auto *pressedBody = findBody(pressed, snapshot.joints[0].bodyId);
  ASSERT_NE(baselineBody, nullptr);
  ASSERT_NE(pressedBody, nullptr);
  EXPECT_LT(baselineBody->worldTransform.position().y(), -0.005f)
      << "the position actuator held the press kinematically instead of "
         "acting as a spring";
  EXPECT_LT(pressedBody->worldTransform.position().y(),
            baselineBody->worldTransform.position().y() - 0.1f);

  const auto *baselineSoftbody =
      findDeformable(baseline, snapshot.deformables[0].deformableId);
  const auto *lateBaselineSoftbody =
      findDeformable(baselineRun.late, snapshot.deformables[0].deformableId);
  const auto *pressedSoftbody =
      findDeformable(pressed, snapshot.deformables[0].deformableId);
  ASSERT_NE(baselineSoftbody, nullptr);
  ASSERT_NE(lateBaselineSoftbody, nullptr);
  ASSERT_NE(pressedSoftbody, nullptr);
  ASSERT_EQ(pressedSoftbody->worldVertices.size(),
            snapshot.deformables[0].vertices.size());
  ASSERT_EQ(pressedSoftbody->worldVertices.size(),
            baselineSoftbody->worldVertices.size());
  ASSERT_EQ(lateBaselineSoftbody->worldVertices.size(),
            baselineSoftbody->worldVertices.size());

  PhVector3f initialCenter = PhVector3f::Zero();
  PhVector3f baselineCenter = PhVector3f::Zero();
  for (size_t i = 0; i < baselineSoftbody->worldVertices.size(); ++i) {
    initialCenter += snapshot.deformables[0].vertices[i].cwiseProduct(
        snapshot.deformables[0].worldTransform.scale());
    baselineCenter += baselineSoftbody->worldVertices[i];
  }
  initialCenter /= static_cast<float>(baselineSoftbody->worldVertices.size());
  baselineCenter /= static_cast<float>(baselineSoftbody->worldVertices.size());
  const PhVector3f initialWorldCenter =
      snapshot.deformables[0].worldTransform.position() +
      snapshot.deformables[0].worldTransform.rotation() * initialCenter;
  const PhVector3f horizontalDrift = baselineCenter - initialWorldCenter;
  if (checkHorizontalStability)
    EXPECT_LT(horizontalDrift.x() * horizontalDrift.x() +
                  horizontalDrift.z() * horizontalDrift.z(),
              0.0025f)
        << "the deformable mesh was launched sideways";
  float initialSquaredRadius = 0.0f;
  float baselineSquaredRadius = 0.0f;
  float lateSquaredMotion = 0.0f;
  for (size_t i = 0; i < baselineSoftbody->worldVertices.size(); ++i) {
    const PhVector3f initial = snapshot.deformables[0].vertices[i].cwiseProduct(
        snapshot.deformables[0].worldTransform.scale());
    initialSquaredRadius += (initial - initialCenter).squaredNorm();
    baselineSquaredRadius +=
        (baselineSoftbody->worldVertices[i] - baselineCenter).squaredNorm();
    lateSquaredMotion += (baselineSoftbody->worldVertices[i] -
                          lateBaselineSoftbody->worldVertices[i])
                             .squaredNorm();
  }
  EXPECT_GT(baselineSquaredRadius, initialSquaredRadius * 0.64f)
      << "the trilinear approximation collapsed below 80% of its original "
         "RMS radius";
  if (checkSettling)
    EXPECT_LT(lateSquaredMotion /
                  static_cast<float>(baselineSoftbody->worldVertices.size()),
              0.0001f)
        << "the deformable mesh did not settle after landing";

  float baselineTop = -std::numeric_limits<float>::infinity();
  float pressedTop = -std::numeric_limits<float>::infinity();
  float baselineBottom = std::numeric_limits<float>::infinity();
  float maximumDifference = 0.0f;
  for (size_t i = 0; i < pressedSoftbody->worldVertices.size(); ++i) {
    const auto &baselineVertex = baselineSoftbody->worldVertices[i];
    const auto &pressedVertex = pressedSoftbody->worldVertices[i];
    EXPECT_TRUE(std::isfinite(pressedVertex.x()) &&
                std::isfinite(pressedVertex.y()) &&
                std::isfinite(pressedVertex.z()));
    baselineTop = std::max(baselineTop, baselineVertex.y());
    baselineBottom = std::min(baselineBottom, baselineVertex.y());
    pressedTop = std::max(pressedTop, pressedVertex.y());
    maximumDifference =
        std::max(maximumDifference, (pressedVertex - baselineVertex).norm());
  }
  EXPECT_GT(baselineBottom, -0.002f)
      << "the deformable mesh penetrated the ground plane";
  EXPECT_GT(maximumDifference, 0.03f)
      << "the moving press did not affect the deformable mesh; baseline press "
         "y="
      << baselineBody->worldTransform.position().y()
      << ", actuated press y=" << pressedBody->worldTransform.position().y()
      << ", baseline top=" << baselineTop << ", pressed top=" << pressedTop;
}

constexpr const char *kImportMjcf = R"MJCF(
<mujoco model="import_test">
  <option timestep="0.005" gravity="0 0 -9.81"/>
  <worldbody>
    <geom name="floor" type="plane" pos="0 0 0" size="5 5 0.1" rgba="0.8 0.8 0.8 1"/>
    <body name="box" pos="0 0 2.0">
      <freejoint/>
      <geom name="box_geom" type="box" size="0.2 0.2 0.2" rgba="0.9 0.2 0.2 1"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
} // namespace

TEST(PhantomMujocoImportTest, SuppressesParentWinsAttachDiagnostics) {
  TempMjcfDirectory source;
  source.write("child.xml", R"MJCF(
<mujoco model="Child">
  <option timestep=".005"/>
  <worldbody>
    <body name="root">
      <geom type="sphere" size=".1"/>
    </body>
  </worldbody>
</mujoco>
)MJCF");
  const std::string path = source.write("parent.xml", R"MJCF(
<mujoco model="Parent">
  <option timestep=".001"/>
  <asset>
    <model name="child" file="child.xml"/>
  </asset>
  <worldbody>
    <attach model="child" body="root" prefix="child_"/>
  </worldbody>
</mujoco>
)MJCF");

  const mjfLogHandler previous = mju_setLogHandler(countAttachConflictWarnings);
  char error[1024]{};
  attachConflictWarningCount = 0;
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  const int nativeWarningCount = attachConflictWarningCount.load();
  attachConflictWarningCount = 0;
  std::unique_ptr<PhNode3d> root(importMujocoScene(path));
  const int importedWarningCount = attachConflictWarningCount.load();
  mju_setLogHandler(previous);

  ASSERT_NE(native, nullptr) << error;
  ASSERT_NE(root, nullptr);
  EXPECT_GT(nativeWarningCount, 0);
  EXPECT_EQ(importedWarningCount, 0);
}

TEST(PhantomMujocoImportTest, BuildsNativeSceneOnCommonPhysics) {
  const std::string path = writeTempMjcf(kImportMjcf);
  std::unique_ptr<PhNode3d> root(importMujocoScene(path));
  std::remove(path.c_str());

  ASSERT_NE(root, nullptr);

  // World body (static). Each geom is its own child node carrying both the
  // collider and the visual mesh, so editing that node moves them together.
  auto *world = findDescendant(root.get(), "world");
  ASSERT_NE(world, nullptr);
  auto *worldBody = world->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(worldBody, nullptr);
  EXPECT_EQ(worldBody->getMotionType(), PhPhysicsBodyMotion::Static);
  EXPECT_EQ(world->getComponent<PhColliderComponent3d>(), nullptr);
  auto *floor = findDescendant(world, "floor");
  ASSERT_NE(floor, nullptr);
  EXPECT_NE(floor->getComponent<PhColliderComponent3d>(), nullptr);
  EXPECT_NE(floor->getComponent<PhMeshComponent3d>(), nullptr);

  // The box body is dynamic (freejoint); its geom node is collidable and has a
  // mesh visual.
  auto *box = findDescendant(root.get(), "box");
  ASSERT_NE(box, nullptr);
  auto *boxBody = box->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(boxBody, nullptr);
  EXPECT_EQ(boxBody->getMotionType(), PhPhysicsBodyMotion::Dynamic);
  EXPECT_EQ(box->getComponent<PhColliderComponent3d>(), nullptr);

  auto *boxVisual = findDescendant(box, "box_geom");
  ASSERT_NE(boxVisual, nullptr);
  EXPECT_NE(boxVisual->getComponent<PhColliderComponent3d>(), nullptr);
  EXPECT_NE(boxVisual->getComponent<PhMeshComponent3d>(), nullptr);

  // MuJoCo (0,0,2) Z-up maps to engine (0,2,0) Y-up after the root basis
  // change.
  const PhTransformf boxWorld(box->getWorldMatrix());
  EXPECT_NEAR(boxWorld.position().y(), 2.0f, 1e-3f);
  EXPECT_NEAR(boxWorld.position().x(), 0.0f, 1e-3f);
  EXPECT_NEAR(boxWorld.position().z(), 0.0f, 1e-3f);
}

TEST(PhantomMujocoImportTest, ImportedSceneSimulatesViaCommonSnapshot) {
  const std::string path = writeTempMjcf(kImportMjcf);
  PhNode3d *root = importMujocoScene(path);
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  // Drop the imported subtree into a scene and drive it through the generic
  // physics path (no MuJoCo-owned model): buildPhysicsSnapshot -> world.
  PhScene3d scene;
  scene.getRootNode()->addChild(root);

  const std::string boxNodeId =
      findDescendant(scene.getRootNode(), "box")->getId();
  const float startY =
      PhTransformf(findDescendant(scene.getRootNode(), "box")->getWorldMatrix())
          .position()
          .y();
  ASSERT_NEAR(startY, 2.0f, 1e-3f);

  PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  EXPECT_GE(snapshot.bodies.size(), 2u); // world + box
  EXPECT_GE(snapshot.colliders.size(), 2u);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 300; ++i)
    world->step(0.005);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);

  const PhPhysicsBodyWriteBack *box = nullptr;
  for (const auto &b : writeBack.bodies)
    if (b.nodeId == boxNodeId)
      box = &b;
  ASSERT_NE(box, nullptr);
  // The box fell (engine -Y) and came to rest on the floor, not through it.
  EXPECT_LT(box->worldTransform.position().y(), 1.0f);
  EXPECT_GT(box->worldTransform.position().y(), 0.0f);
}

namespace {
constexpr const char *kPendulumMjcf = R"MJCF(
<mujoco model="pendulum">
  <option timestep="0.005" gravity="0 0 -9.81"/>
  <worldbody>
    <body name="link" pos="0 0 1">
      <joint name="hinge" type="hinge" axis="0 1 0" pos="0 0 0"/>
      <geom name="link_geom" type="capsule" fromto="0 0 0 0.5 0 0" size="0.05"
            rgba="0.2 0.6 0.9 1"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
} // namespace

TEST(PhantomMujocoImportTest, ImportsHingeJointAndSimulatesArticulation) {
  const std::string path = writeTempMjcf(kPendulumMjcf);
  PhNode3d *root = importMujocoScene(path);
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  // The link body carries a hinge joint connected to a parent body.
  auto *link = findDescendant(root, "link");
  ASSERT_NE(link, nullptr);
  auto *joint = link->getComponent<PhJointComponent3d>();
  ASSERT_NE(joint, nullptr);
  EXPECT_EQ(joint->getJointType(), PhPhysicsJointType::Hinge);
  EXPECT_NE(joint->getConnectedBody().get(), nullptr);

  PhScene3d scene;
  scene.getRootNode()->addChild(root);
  const std::string linkNodeId = link->getId();

  PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.joints.size(), 1u);
  EXPECT_EQ(snapshot.joints[0].type, PhPhysicsJointType::Hinge);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 200; ++i)
    world->step(0.005);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);

  const PhPhysicsBodyWriteBack *linkBody = nullptr;
  for (const auto &b : writeBack.bodies)
    if (b.nodeId == linkNodeId)
      linkBody = &b;
  ASSERT_NE(linkBody, nullptr);
  // Starting horizontal, the pendulum swings about the hinge under gravity, so
  // the link's orientation is no longer identity.
  const float w = std::abs(linkBody->worldTransform.rotation().w());
  const float angle = 2.0f * std::acos(std::min(w, 1.0f));
  EXPECT_GT(angle, 0.3f);
}

namespace {
constexpr const char *kActuatedMjcf = R"MJCF(
<mujoco model="actuated">
  <option timestep="0.005" gravity="0 0 0"/>
  <worldbody>
    <body name="link" pos="0 0 1">
      <joint name="hinge" type="hinge" axis="0 1 0" pos="0 0 0"/>
      <geom name="link_geom" type="capsule" fromto="0 0 0 0.5 0 0" size="0.05"/>
    </body>
  </worldbody>
  <actuator>
    <motor name="mot" joint="hinge" gear="1"/>
  </actuator>
</mujoco>
)MJCF";
} // namespace

TEST(PhantomMujocoImportTest, ImportsActuatorAndControlDrivesJoint) {
  const std::string path = writeTempMjcf(kActuatedMjcf);
  PhNode3d *root = importMujocoScene(path);
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  auto *link = findDescendant(root, "link");
  ASSERT_NE(link, nullptr);
  auto *actuator = link->getComponent<PhActuatorComponent3d>();
  ASSERT_NE(actuator, nullptr);
  ASSERT_NE(actuator->getTargetJoint().get(), nullptr);

  // Command a torque; with zero gravity only the actuator can move the joint.
  actuator->setControl(1.0f);

  PhScene3d scene;
  scene.getRootNode()->addChild(root);
  const std::string linkNodeId = link->getId();

  PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.actuators.size(), 1u);
  EXPECT_FLOAT_EQ(snapshot.actuators[0].control, 1.0f);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 100; ++i)
    world->step(0.005);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const PhPhysicsBodyWriteBack *linkBody = nullptr;
  for (const auto &b : writeBack.bodies)
    if (b.nodeId == linkNodeId)
      linkBody = &b;
  ASSERT_NE(linkBody, nullptr);
  const float w = std::abs(linkBody->worldTransform.rotation().w());
  const float angle = 2.0f * std::acos(std::min(w, 1.0f));
  EXPECT_GT(angle, 0.2f); // the commanded torque rotated the joint
}

namespace {
constexpr const char *kMeshMjcf = R"MJCF(
<mujoco model="meshtest">
  <asset>
    <mesh name="tet" vertex="0 0 0  1 0 0  0 1 0  0 0 1"/>
  </asset>
  <worldbody>
    <body name="obj" pos="0 0 1">
      <freejoint/>
      <geom name="tet_geom" type="mesh" mesh="tet" rgba="0.7 0.5 0.2 1"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
constexpr const char *kEqualityMjcf = R"MJCF(
<mujoco model="loop">
  <worldbody>
    <body name="a" pos="0 0 1"><freejoint/>
      <geom name="ga" type="box" size=".1 .1 .1"/></body>
    <body name="b" pos="0.5 0 1"><freejoint/>
      <geom name="gb" type="box" size=".1 .1 .1"/></body>
  </worldbody>
  <equality>
    <connect body1="a" body2="b" anchor="0.25 0 0"/>
  </equality>
</mujoco>
)MJCF";
} // namespace

// A closed loop is expressed with <equality>, not with the body tree, so an
// importer that only walks joints drops the constraint entirely.
TEST(PhantomMujocoImportTest, ImportsEqualityConstraintAsAJoint) {
  const std::string path = writeTempMjcf(kEqualityMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  auto *bodyA = findDescendant(scene.getRootNode(), "a");
  ASSERT_NE(bodyA, nullptr);
  auto *constraint = bodyA->getComponent<PhJointComponent3d>();
  ASSERT_NE(constraint, nullptr) << "equality constraint was dropped";
  EXPECT_EQ(constraint->getJointType(), PhPhysicsJointType::Ball);

  // It reaches the backend as a joint between the two bodies.
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.joints.size(), 1u);
  EXPECT_FALSE(snapshot.joints[0].connectedBodyId.empty());
}

TEST(PhantomMujocoImportTest, ImportsMeshGeomAsTriangleVisual) {
  const std::string path = writeTempMjcf(kMeshMjcf);
  std::unique_ptr<PhNode3d> root(importMujocoScene(path));
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  // The mesh geom becomes a visual node backed by the model's triangles.
  auto *visual = findDescendant(root.get(), "tet_geom");
  ASSERT_NE(visual, nullptr);
  auto *meshComp = visual->getComponent<PhMeshComponent3d>();
  ASSERT_NE(meshComp, nullptr);
  auto mesh = meshComp->getMesh().get();
  ASSERT_NE(mesh, nullptr);
  EXPECT_GT(mesh->getVertexCount(), 0u);
  EXPECT_GT(mesh->getIndexCount(), 0u);
  EXPECT_EQ(mesh->getIndexCount() % 3u, 0u);

  // And it is still collidable (approximated by its bounding box).
  auto *obj = findDescendant(root.get(), "obj");
  ASSERT_NE(obj, nullptr);
  EXPECT_NE(findCollider(obj), nullptr);
}

namespace {
constexpr const char *kBalloonMjcf = R"MJCF(
<mujoco model="balloon">
  <option gravity="0 0 -9.81"/>
  <worldbody>
    <geom name="ground" type="plane" size="5 5 .05" pos="0 0 0"/>
    <body name="weight" pos="0 0 0.1">
      <freejoint/>
      <geom name="w" type="box" size=".05 .05 .05" mass="1"/>
      <site name="ws" pos="0 0 0.05" size="0.005"/>
    </body>
    <body name="balloon" gravcomp="7" pos="0 0 0.5">
      <freejoint/>
      <geom name="b" type="ellipsoid" size=".1 .1 .15" density="0.2"/>
      <geom name="knot" type="sphere" size=".02" pos="0 0 -0.15"/>
      <site name="bs" pos="0 0 -0.15" size="0.005"/>
    </body>
  </worldbody>
  <tendon>
    <spatial range="0 0.5" limited="true">
      <site site="bs"/>
      <site site="ws"/>
    </spatial>
  </tendon>
</mujoco>
)MJCF";
} // namespace

TEST(PhantomMujocoImportTest, BalloonFloatsViaGravcompAndStaysTethered) {
  const std::string path = writeTempMjcf(kBalloonMjcf);
  PhNode3d *root = importMujocoScene(path);
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  // gravcomp>1 becomes a negative gravity scale (net upward).
  auto *balloon = findDescendant(root, "balloon");
  ASSERT_NE(balloon, nullptr);
  auto *balloonBody = balloon->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(balloonBody, nullptr);
  EXPECT_LT(balloonBody->getGravityScale(), 0.0f);
  // The tendon is imported onto the model root.
  ASSERT_NE(root->getComponent<PhTendonComponent3d>(), nullptr);

  PhScene3d scene;
  scene.getRootNode()->addChild(root);
  const std::string balloonId = balloon->getId();
  const float startY = PhTransformf(balloon->getWorldMatrix()).position().y();

  PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.tendons.size(), 1u);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 300; ++i)
    world->step(0.005);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const PhPhysicsBodyWriteBack *b = nullptr;
  for (const auto &wb : writeBack.bodies)
    if (wb.nodeId == balloonId)
      b = &wb;
  ASSERT_NE(b, nullptr);
  const float endY = b->worldTransform.position().y();
  EXPECT_GT(endY, startY);        // rose (buoyancy)
  EXPECT_LT(endY, startY + 1.0f); // but held by the tendon, did not fly away
}

// Regression: an imported physics scene must survive the serialization
// round-trip the editor performs on save/open. Colliders carry an owned
// collision shape (a resource with no independent identity); if it were
// dropped on load, bodies fall back to a tiny default inertia and the sim
// diverges. Verify the shape is preserved and the balloon stays bounded.
TEST(PhantomMujocoImportTest, ImportedSceneSurvivesSerializationRoundtrip) {
  const std::string path = writeTempMjcf(kBalloonMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  PhScene3d loaded;
  PhScene3dArchive::loadScene(loaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);

  // The collider's owned collision shape must be serialized inline, not lost.
  auto *balloon = findDescendant(loaded.getRootNode(), "balloon");
  ASSERT_NE(balloon, nullptr);
  auto *collider = findCollider(balloon);
  ASSERT_NE(collider, nullptr);
  ASSERT_NE(collider->getShape().get(), nullptr);

  // Every attachment on the tendon's path still resolves to a rigid body.
  auto snap = loaded.buildPhysicsSnapshot();
  ASSERT_EQ(snap.tendons.size(), 1u);
  ASSERT_GE(snap.tendons[0].attachments.size(), 2u);
  for (const auto &attachment : snap.tendons[0].attachments) {
    bool match = false;
    for (const auto &b : snap.bodies)
      if (b.bodyId == attachment.bodyId)
        match = true;
    EXPECT_TRUE(match) << "attachment body " << attachment.bodyId << " is gone";
  }

  const std::string balloonId = balloon->getId();
  const float startY = PhTransformf(balloon->getWorldMatrix()).position().y();

  PhMujocoProvider provider;
  auto world = provider.createWorld(snap.world);
  world->rebuild(snap);
  for (int f = 0; f < 600; ++f)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *b = nullptr;
  for (const auto &body : wb.bodies)
    if (body.nodeId == balloonId)
      b = &body;
  ASSERT_NE(b, nullptr);
  const float endY = b->worldTransform.position().y();
  EXPECT_GT(endY, startY);        // rose (buoyancy)
  EXPECT_LT(endY, startY + 2.0f); // held by the tendon, did not diverge
}

// Regression: the physics timestep must be decoupled from the caller's frame
// time. Explicit integration of a buoyant balloon on a limited tendon explodes
// at a coarse dt, so the backend substeps internally down to a stable timestep.
// Stepping at a coarse 10 Hz frame (which diverges with a single explicit step)
// must still stay bounded.
TEST(PhantomMujocoImportTest, CoarseTimestepStaysStable) {
  const std::string path = writeTempMjcf(kBalloonMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  auto *balloon = findDescendant(scene.getRootNode(), "balloon");
  ASSERT_NE(balloon, nullptr);
  const std::string balloonId = balloon->getId();

  auto snap = scene.buildPhysicsSnapshot();
  PhMujocoProvider provider;
  auto world = provider.createWorld(snap.world);
  world->rebuild(snap);
  for (int f = 0; f < 600; ++f)
    world->step(0.1); // 10 Hz frames

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *b = nullptr;
  for (const auto &body : wb.bodies)
    if (body.nodeId == balloonId)
      b = &body;
  ASSERT_NE(b, nullptr);
  EXPECT_LT(std::abs(b->worldTransform.position().y()), 5.0f);
}

namespace {
// A plane floor, an ellipsoid balloon in air (fluidshape ellipsoid), tethered
// to a heavy weight. Exercises the fluid model + ellipsoid/plane shapes.
constexpr const char *kFluidMjcf = R"MJCF(
<mujoco model="fluid">
  <option density="1.204" viscosity="1.8e-5" integrator="implicit"/>
  <worldbody>
    <geom name="ground" type="plane" size="5 5 .05" pos="0 0 0"/>
    <body name="weight" pos="0 0 0.1">
      <freejoint/>
      <geom name="w" type="box" size=".03 .03 .03" mass="1"/>
      <site name="ws" pos="0 0 0.03" size="0.005"/>
    </body>
    <body name="balloon" gravcomp="7" pos="0 0 0.5">
      <freejoint/>
      <geom name="b" type="ellipsoid" size=".1 .1 .15" density="0.2"
            fluidshape="ellipsoid" fluidcoef="0.4 0.2 0.3 1.2 0.8"
            friction="0.2"/>
      <site name="bs" pos="0 0 -0.15" size="0.005"/>
    </body>
  </worldbody>
  <tendon>
    <spatial range="0 0.5" limited="true">
      <site site="bs"/>
      <site site="ws"/>
    </spatial>
  </tendon>
</mujoco>
)MJCF";
} // namespace

// The importer reproduces MuJoCo's fluid model + ellipsoid/plane shapes so a
// buoyant scene settles as it does in MuJoCo (no exaggerated bounce, bodies
// rest on the floor rather than hovering above an approximating box).
TEST(PhantomMujocoImportTest, ImportsFluidAndEllipsoidPlaneShapes) {
  const std::string path = writeTempMjcf(kFluidMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  // Fluid interaction is carried on the buoyant body and lifted to the world.
  auto *balloon = findDescendant(scene.getRootNode(), "balloon");
  ASSERT_NE(balloon, nullptr);
  auto *body = balloon->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(body->getFluidModel(), PhPhysicsFluidModel::Aerodynamic);
  EXPECT_FLOAT_EQ(body->getBuoyancyScale(), 0.0f);
  EXPECT_FLOAT_EQ(body->getBluntDrag(), 0.4f);
  EXPECT_FLOAT_EQ(body->getSlenderDrag(), 0.2f);
  EXPECT_FLOAT_EQ(body->getFluidAngularDrag(), 0.3f);
  EXPECT_FLOAT_EQ(body->getKuttaLift(), 1.2f);
  EXPECT_FLOAT_EQ(body->getMagnusLift(), 0.8f);
  EXPECT_NEAR(body->getFluidDensity(), 1.204f, 1e-3f);

  // Ellipsoid stays an ellipsoid; the ground plane stays a plane.
  auto *collider = findCollider(balloon);
  ASSERT_NE(collider, nullptr);
  EXPECT_EQ(collider->getShape()->getShapeType(),
            PhCollisionShapeType::Ellipsoid);
  // The geom's sliding friction is carried onto the collider material so
  // contacts damp like the source (default MuJoCo friction is 1.0, not this).
  ASSERT_NE(collider->getMaterial().get(), nullptr);
  EXPECT_NEAR(collider->getMaterial()->getFriction(), 0.2f, 1e-3f);
  auto *ground = findDescendant(scene.getRootNode(), "ground");
  ASSERT_NE(ground, nullptr);
  ASSERT_NE(ground->getComponent<PhColliderComponent3d>(), nullptr);
  EXPECT_EQ(
      ground->getComponent<PhColliderComponent3d>()->getShape()->getShapeType(),
      PhCollisionShapeType::Plane);

  auto snap = scene.buildPhysicsSnapshot();
  EXPECT_NEAR(snap.world.fluidDensity, 1.204f, 1e-3f);

  // The weight (heavier than the balloon's lift) settles to rest, not
  // thrashing.
  const std::string weightId =
      findDescendant(scene.getRootNode(), "weight")->getId();
  PhMujocoProvider provider;
  auto simWorld = provider.createWorld(snap.world);
  simWorld->rebuild(snap);
  for (int f = 0; f < 1200; ++f)
    simWorld->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  simWorld->writeBack(wb);
  const PhPhysicsBodyWriteBack *w = nullptr;
  for (const auto &b : wb.bodies)
    if (b.nodeId == weightId)
      w = &b;
  ASSERT_NE(w, nullptr);
  const float speed = std::sqrt(w->linearVelocity.x() * w->linearVelocity.x() +
                                w->linearVelocity.y() * w->linearVelocity.y() +
                                w->linearVelocity.z() * w->linearVelocity.z());
  EXPECT_LT(speed, 0.05f); // damped to rest by fluid drag
}

TEST(PhantomMujocoImportTest, DeclinesNonMjcfXml) {
  const std::string path = writeTempMjcf("<root><child/></root>");
  std::unique_ptr<PhNode3d> root(importMujocoScene(path));
  std::remove(path.c_str());
  EXPECT_EQ(root, nullptr);
}

TEST(PhantomMujocoProviderTest, CreatesMujocoPhysicsWorld) {
  PhMujocoProvider provider;
  EXPECT_EQ(provider.name(), "mujoco");

  const auto caps = provider.capabilities();
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::RigidBodies));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Joints));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Articulations));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Raycasts));
  // The constraint kinds an imported MJCF actually relies on.
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Tendons));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Actuators));
  EXPECT_FALSE(caps.supports(PhPhysicsFeature::ContinuousCollision));
  EXPECT_FALSE(caps.supports(PhPhysicsFeature::AxisLocks));
  EXPECT_FALSE(caps.supports(PhPhysicsFeature::Sleeping));
  EXPECT_FALSE(caps.supports(PhPhysicsFeature::MaterialCombine));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::AerodynamicLift));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Deformables));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::SurfaceVelocity));

  auto world = provider.createWorld({});
  ASSERT_NE(world, nullptr);
}

TEST(PhantomMujocoWorldTest, SurfaceVelocityConveysAcrossBackends) {
  const auto run = [](PhPhysicsProvider &provider, bool movingSurface) {
    auto snapshot = makeSurfaceVelocitySnapshot(movingSurface);
    auto world = provider.createWorld(snapshot.world);
    EXPECT_NE(world, nullptr);
    if (!world)
      return PhPhysicsWriteBack{};
    world->rebuild(snapshot);
    for (int step = 0; step < 240; ++step)
      world->step(1.0 / 120.0);
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    return writeBack;
  };
  const auto verify = [&](PhPhysicsProvider &provider) {
    SCOPED_TRACE(provider.name());
    const auto stationary = run(provider, false);
    const auto moving = run(provider, true);
    const auto *stationaryBox = findBody(stationary, "box-body");
    const auto *movingBox = findBody(moving, "box-body");
    ASSERT_NE(stationaryBox, nullptr);
    ASSERT_NE(movingBox, nullptr);
    EXPECT_GT(movingBox->worldTransform.position().x() -
                  stationaryBox->worldTransform.position().x(),
              0.2f)
        << "stationary=" << stationaryBox->worldTransform.position().transpose()
        << " moving=" << movingBox->worldTransform.position().transpose()
        << " velocity=" << movingBox->linearVelocity.transpose();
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

TEST(PhantomMujocoWorldTest, SimulatesDynamicRigidBody) {
  PhMujocoProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);

  world->rebuild(snapshot);
  for (int i = 0; i < 8; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);

  ASSERT_EQ(writeBack.bodies.size(), 1u);
  EXPECT_EQ(writeBack.bodies[0].bodyId, "body");
  EXPECT_TRUE(writeBack.bodies[0].transformIsWorld);
  EXPECT_LT(writeBack.bodies[0].worldTransform.position().y(), 2.0f);
  EXPECT_LT(writeBack.bodies[0].linearVelocity.y(), 0.0f);
}

TEST(PhantomMujocoWorldTest, CommonBuoyancyCanBalanceGravity) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.fluidDensity = 1.0f;
  snapshot.bodies[0].fluidModel = PhPhysicsFluidModel::Drag;
  snapshot.bodies[0].buoyancyScale = 1.0f;

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  EXPECT_NEAR(body->worldTransform.position().y(), 2.0f, 0.01f);
  EXPECT_NEAR(body->linearVelocity.y(), 0.0f, 0.01f);
}

TEST(PhantomMujocoWorldTest, UsesCommonExponentialDampingRate) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.substeps = 12;
  snapshot.world.gravity.setZero();
  snapshot.bodies[0].linearVelocity = {10.0f, 0.0f, 0.0f};
  snapshot.bodies[0].linearDamping = 0.7f;

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(1.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  EXPECT_NEAR(body->linearVelocity.x(), 10.0f * std::exp(-0.7f), 0.02f);
}

TEST(PhantomMujocoWorldTest, PreservesBodyOriginWithExplicitMassFrame) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  auto &body = snapshot.bodies[0];
  body.centerOfMass = {0.2f, 0.0f, 0.0f};
  body.inertiaDiagonal = {0.1f, 0.12f, 0.14f};
  body.inertiaRotation =
      PhQuaternionf(PhVector3f::UnitZ(), 0.25f * std::numbers::pi_v<float>);
  body.angularVelocity = {0.0f, 2.0f, 0.0f};
  const PhVector3f initialCenter =
      body.worldTransform.position() +
      body.worldTransform.rotation() * body.centerOfMass;

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 30; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *result = findBody(writeBack, "body");
  ASSERT_NE(result, nullptr);
  const PhVector3f center =
      result->worldTransform.position() +
      result->worldTransform.rotation() * body.centerOfMass;
  EXPECT_NEAR((center - initialCenter).norm(), 0.0f, 1e-3f);
  EXPECT_GT((result->worldTransform.position() - body.worldTransform.position())
                .norm(),
            0.01f);
}

TEST(PhantomMujocoWorldTest, HonorsMutualLayerMasks) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.colliders[0].layer = 2;
  snapshot.colliders[0].mask = 2;

  PhCollisionShapeDesc groundShape;
  groundShape.shapeId = "ground-shape";
  groundShape.type = PhCollisionShapeType::Plane;
  snapshot.shapes.push_back(groundShape);
  PhPhysicsColliderDesc groundCollider;
  groundCollider.colliderId = "ground-collider";
  groundCollider.nodeId = "ground-node";
  groundCollider.bodyId = "ground-body";
  groundCollider.shapeId = groundShape.shapeId;
  groundCollider.materialId = "mat";
  groundCollider.layer = 1;
  groundCollider.mask = 1;
  snapshot.colliders.push_back(groundCollider);
  PhPhysicsBodyDesc groundBody;
  groundBody.bodyId = "ground-body";
  groundBody.nodeId = "ground-node";
  groundBody.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(groundBody);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 90; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  EXPECT_LT(body->worldTransform.position().y(), -1.0f);
}

TEST(PhantomMujocoWorldTest, RaycastsAgainstBody) {
  PhMujocoProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);

  world->rebuild(snapshot);

  PhPhysicsRaycastQuery query;
  query.origin = {0.0f, 4.0f, 0.0f};
  query.direction = {0.0f, -1.0f, 0.0f};
  query.distance = 10.0f;

  auto result = world->raycast(query);
  ASSERT_TRUE(result.hit);
  EXPECT_EQ(result.closest.bodyId, "body");
  EXPECT_EQ(result.closest.nodeId, "node");
  EXPECT_EQ(result.closest.colliderId, "collider");
  EXPECT_NEAR(result.closest.distance, 1.5f, 0.01f);
}

TEST(PhantomMujocoWorldTest, SyncsKinematicBodyAsMocapBody) {
  PhMujocoProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.bodies[0].motion = PhPhysicsBodyMotion::Kinematic;

  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  snapshot.bodies[0].worldTransform.setPosition({0.0f, 3.0f, 0.0f});
  world->syncFromScene(snapshot);

  PhPhysicsRaycastQuery query;
  query.origin = {0.0f, 5.0f, 0.0f};
  query.direction = {0.0f, -1.0f, 0.0f};
  query.distance = 10.0f;

  auto result = world->raycast(query);
  ASSERT_TRUE(result.hit);
  EXPECT_EQ(result.closest.bodyId, "body");
  EXPECT_NEAR(result.closest.distance, 1.5f, 0.01f);
}

// The point of routing visuals through a container: a saved scene stores ids
// into the MJCF asset, so reloading it re-reads the model and the geometry
// comes back. Built inline (no container) the meshes are private instances with
// no id, and the reload finds nothing.
TEST(PhantomMujocoImportTest, ContainerVisualsSurviveSceneReload) {
  const std::string path = writeTempMjcf(kBalloonMjcf);

  PhResourceServer rs;
  ASSERT_TRUE(rs.initialize());

  auto visuals = std::make_shared<PhMujocoContainer3dResource>();
  visuals->setId("mjcf-asset");
  ASSERT_TRUE(visuals->loadSource(path));
  ASSERT_GT(visuals->getMeshCount(), 0u);
  visuals->publishInto(rs);

  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path, visuals.get()));
  std::remove(path.c_str());

  // Every visual now references a published sub-resource, so it carries an id
  // that survives serialization.
  auto *geom = findDescendant(scene.getRootNode(), "ground");
  ASSERT_NE(geom, nullptr);
  auto *mesh = geom->getComponent<PhMeshComponent3d>();
  ASSERT_NE(mesh, nullptr);
  ASSERT_NE(mesh->getMesh().get(), nullptr);
  EXPECT_FALSE(mesh->getMesh()->getId().empty());

  PhScene3d loaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      loaded, PhScene3dArchive::saveScene(scene), &rs, nullptr));

  auto *reloaded = findDescendant(loaded.getRootNode(), "ground");
  ASSERT_NE(reloaded, nullptr);
  auto *reloadedMesh = reloaded->getComponent<PhMeshComponent3d>();
  auto *reloadedRenderer = reloaded->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(reloadedMesh, nullptr);
  ASSERT_NE(reloadedRenderer, nullptr);
  EXPECT_NE(reloadedMesh->getMesh().get(), nullptr) << "mesh lost on reload";
  ASSERT_EQ(reloadedRenderer->getMaterials().size(), 1u)
      << "material lost on reload";
  EXPECT_NE(reloadedRenderer->getMaterials()[0].get(), nullptr);
}

// End-to-end drop: an MJCF imported as an asset must yield a subtree whose
// visuals point at the asset's published subresources. Referencing private
// instances instead is invisible until the project is reopened, at which point
// the meshes and materials are simply gone.
TEST(PhantomMujocoImportTest, DroppedAssetReferencesPublishedVisuals) {
  const std::string dir = std::string(std::tmpnam(nullptr));
  std::filesystem::create_directories(dir);
  const std::string mjcfPath = dir + "/model.xml";
  const std::string assetPath = dir + "/model.asset";
  std::ofstream(mjcfPath) << kBalloonMjcf;
  std::ofstream(assetPath) << "__type = 'Asset'\n"
                              "id = 'mjcf-under-test'\n"
                              "mode = 'Copy'\n"
                              "originalName = 'model'\n"
                              "source = '"
                           << mjcfPath
                           << "'\n"
                              "type = 'MujocoContainer3dResource'\n";

  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhResourceServer>()) {
    auto rs = std::make_unique<PhResourceServer>();
    rs->initialize();
    engine.registerSubsystem<PhResourceServer>(std::move(rs));
  }
  if (!engine.getSubsystem<PhAssetServer>()) {
    auto as = std::make_unique<PhAssetServer>();
    as->initialize();
    engine.registerSubsystem<PhAssetServer>(std::move(as));
  }
  ASSERT_TRUE(engine.getSubsystem<PhAssetServer>()->loadAsset(assetPath));

  PhDropServer instancer;
  PhDropPayload payload;
  payload.path = assetPath;
  payload.sourcePath = mjcfPath;
  PhNode3d *root = importMujocoDrop(payload, instancer);
  ASSERT_NE(root, nullptr);

  auto *geom = findDescendant(root, "ground");
  ASSERT_NE(geom, nullptr);
  auto *mesh = geom->getComponent<PhMeshComponent3d>();
  ASSERT_NE(mesh, nullptr);
  ASSERT_NE(mesh->getMesh().get(), nullptr);

  // "<assetId>#<local>" is the form that survives a reload; a bare uuid means
  // the visual was built inline and cannot be resolved later.
  EXPECT_NE(mesh->getMesh()->getId().find("mjcf-under-test#"),
            std::string::npos)
      << "mesh id was " << mesh->getMesh()->getId();

  auto *renderer = geom->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  ASSERT_EQ(renderer->getMaterials().size(), 1u);
  ASSERT_NE(renderer->getMaterials()[0].get(), nullptr);
  EXPECT_NE(renderer->getMaterials()[0]->getId().find("mjcf-under-test#"),
            std::string::npos);

  delete root;
  std::filesystem::remove_all(dir);

  // Tear the subsystems down while the statics they touch are still alive;
  // leaving them to static destruction order crashes on exit.
  PhEngine::getInstance().finalize();
}

// Backend-specific tuning reaches the backend without the engine knowing what
// any of it means, and a world carrying someone else's settings is ignored
// rather than misread.
TEST(PhantomMujocoWorldTest, ClampsLargeModelRuntimeSettings) {
  PhMujocoSettingsResource settings;
  EXPECT_EQ(settings.getMemoryMegabytes(), 0);
  EXPECT_EQ(settings.getThreadCount(), 0);

  settings.setMemoryMegabytes(-1);
  settings.setThreadCount(-1);
  EXPECT_EQ(settings.getMemoryMegabytes(), 0);
  EXPECT_EQ(settings.getThreadCount(), 0);

  settings.setMemoryMegabytes(5000);
  settings.setThreadCount(100);
  EXPECT_EQ(settings.getMemoryMegabytes(), 4096);
  EXPECT_EQ(settings.getThreadCount(), 64);
}

TEST(PhantomMujocoWorldTest, AppliesItsOwnSettingsAndIgnoresForeignOnes) {
  auto settings = std::make_shared<PhMujocoSettingsResource>();
  settings->setIntegrator(1); // RK4
  settings->setSolver(1);     // CG
  settings->setIterations(37);
  settings->setTolerance(1e-4);

  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
  snapshot.world.settings = settings;

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  // Nothing exposes mjModel, so observe the settings through behaviour: a
  // configured world still simulates rather than failing to compile.
  for (int i = 0; i < 30; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  ASSERT_FALSE(wb.bodies.empty());
  EXPECT_LT(wb.bodies[0].worldTransform.position().y(), 1.0f) << "did not fall";

  // A settings object from another backend must not be mistaken for ours.
  class OtherSettings : public PhPhysicsSettingsResource {};
  PhPhysicsSceneSnapshot foreign = makeFallingBoxSnapshot();
  foreign.world.settings = std::make_shared<OtherSettings>();
  auto other = provider.createWorld(foreign.world);
  ASSERT_NE(other, nullptr);
  other->rebuild(foreign);
  for (int i = 0; i < 30; ++i)
    other->step(1.0 / 60.0);
  PhPhysicsWriteBack wb2;
  other->writeBack(wb2);
  ASSERT_FALSE(wb2.bodies.empty());
  EXPECT_LT(wb2.bodies[0].worldTransform.position().y(), 1.0f);
}

TEST(PhantomMujocoImportTest, ImportedWorldPinsTheMujocoBackend) {
  const std::string path = writeTempMjcf(kBalloonMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto worlds = scene.getPhysicsWorlds();
  ASSERT_EQ(worlds.size(), 1u);
  // The model is authored against MuJoCo's semantics, so the import says so
  // rather than leaving the world to whichever backend happens to be default.
  EXPECT_EQ(worlds[0]->getProviderName(), "mujoco");
  // ...and it carries the model's own <option>, not the engine's defaults.
  const auto snapshot = scene.buildPhysicsSnapshot();
  EXPECT_NEAR(snapshot.world.gravity.y(), -9.81f, 1e-4f);
}

// A fixed joint welds a body to its parent. MuJoCo expresses that as the
// absence of a joint, so a catch-all mapping to "hinge" quietly turns every
// weld into a free swing.
TEST(PhantomMujocoWorldTest, FixedJointWeldsInsteadOfSwinging) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();

  // Anchor the falling box to a static parent.
  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor-node";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 2.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsJointDesc joint;
  joint.jointId = "weld";
  joint.bodyId = "body";
  joint.connectedBodyId = "anchor";
  joint.type = PhPhysicsJointType::Fixed;
  joint.axis = {0.0f, 0.0f, 1.0f};
  snapshot.joints.push_back(joint);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  const float startY = snapshot.bodies[0].worldTransform.position().y();
  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *box = nullptr;
  for (const auto &b : wb.bodies)
    if (b.bodyId == "body")
      box = &b;

  // Welded: it stays put. A hinge would have let gravity rotate it away.
  if (box)
    EXPECT_NEAR(box->worldTransform.position().y(), startY, 0.05f);
}

// A mesh geom must collide against its own geometry. Approximating it with a
// bounding box makes a thin or concave part rest visibly above the ground.
TEST(PhantomMujocoImportTest, MeshGeomCollidesAsItsConvexHull) {
  const std::string path = writeTempMjcf(kMeshMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  auto *visual = findDescendant(scene.getRootNode(), "tet_geom");
  ASSERT_NE(visual, nullptr);
  auto *collider = visual->getComponent<PhColliderComponent3d>();
  ASSERT_NE(collider, nullptr);
  ASSERT_NE(collider->getShape().get(), nullptr);

  // The shape is the mesh itself, not a box standing in for it.
  EXPECT_EQ(collider->getShape()->getShapeType(),
            PhCollisionShapeType::ConvexHull);
  ASSERT_NE(collider->getShape()->getMesh().get(), nullptr);

  // And it survives into the snapshot with geometry attached, which is what
  // lets a backend build the hull rather than fall back to a box.
  const auto snapshot = scene.buildPhysicsSnapshot();
  const PhCollisionShapeDesc *meshShape = nullptr;
  for (const auto &shape : snapshot.shapes)
    if (shape.type == PhCollisionShapeType::ConvexHull)
      meshShape = &shape;
  ASSERT_NE(meshShape, nullptr);
  ASSERT_NE(meshShape->mesh, nullptr);
  EXPECT_GT(meshShape->mesh->getVertexCount(), 0u);
}

// A textured material must carry its texture into the container so it renders
// (and registers the texture as a reusable subresource) rather than showing a
// flat color.
TEST(PhantomMujocoImportTest, PublishesTexturesAndWiresThemToMaterials) {
  constexpr const char *kTexMjcf = R"MJCF(
<mujoco model="tex">
  <asset>
    <texture name="checker" type="2d" builtin="checker" width="8" height="8"
             rgb1="1 0 0" rgb2="0 1 0"/>
    <material name="mat" texture="checker"/>
  </asset>
  <worldbody>
    <geom name="g" type="box" size="1 1 1" material="mat"/>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kTexMjcf);
  auto container = std::make_shared<PhMujocoContainer3dResource>();
  ASSERT_TRUE(container->loadSource(path));
  std::remove(path.c_str());

  // The texture is published as a subresource, so it is registered and
  // reusable.
  EXPECT_GE(container->getTextureCount(), 1u);
  // And the geom's material references it as its albedo map.
  bool anyAlbedo = false;
  for (const auto &m : container->getMaterials())
    if (m.material && pbr(m.material)->getBaseColorMap().get())
      anyAlbedo = true;
  EXPECT_TRUE(anyAlbedo);
}

TEST(PhantomMujocoImportTest, ImportsPbrParametersAndTextureRoles) {
  constexpr const char *kPbrMjcf = R"MJCF(
<mujoco model="pbr">
  <asset>
    <texture name="normal" type="2d" builtin="flat" rgb1=".5 .5 1"
             width="4" height="4"/>
    <texture name="orm" type="2d" builtin="flat" rgb1=".2 .4 .8"
             width="4" height="4"/>
    <texture name="emissive" type="2d" builtin="flat" rgb1=".6 .1 .2"
             width="4" height="4"/>
    <texture name="occlusion" type="2d" builtin="flat" rgb1=".6 .6 .6"
             width="4" height="4"/>
    <texture name="roughness" type="2d" builtin="flat" rgb1=".25 .25 .25"
             width="4" height="4"/>
    <texture name="metallic" type="2d" builtin="flat" rgb1=".75 .75 .75"
             width="4" height="4"/>
    <texture name="opacity" type="2d" builtin="flat" rgb1=".4 .4 .4"
             width="4" height="4"/>
    <material name="layered" rgba=".1 .2 .3 .8" metallic=".7"
              roughness=".2" emission=".3" reflectance=".4">
      <layer texture="normal" role="normal"/>
      <layer texture="orm" role="orm"/>
      <layer texture="emissive" role="emissive"/>
    </material>
    <material name="separate">
      <layer texture="occlusion" role="occlusion"/>
      <layer texture="roughness" role="roughness"/>
      <layer texture="metallic" role="metallic"/>
      <layer texture="opacity" role="opacity"/>
    </material>
    <material name="legacy" rgba=".2 .3 .4 1" emission=".2"
              specular=".3" shininess=".5" reflectance=".6"/>
    <material name="emissive_default" roughness="1">
      <layer texture="emissive" role="emissive"/>
    </material>
  </asset>
  <worldbody>
    <geom name="layered_geom" type="box" size=".1 .1 .1"
          material="layered"/>
    <geom name="separate_geom" type="box" pos=".5 0 0" size=".1 .1 .1"
          material="separate"/>
    <geom name="legacy_geom" type="box" pos="1 0 0" size=".1 .1 .1"
          material="legacy"/>
    <geom name="emissive_geom" type="box" pos="1.5 0 0" size=".1 .1 .1"
          material="emissive_default"/>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kPbrMjcf);
  auto container = std::make_shared<PhMujocoContainer3dResource>();
  ASSERT_TRUE(container->loadSource(path));

  auto layered =
      pbr(container->getMaterial(PhMujocoContainer3dResource::materialId(0)));
  ASSERT_NE(layered, nullptr);
  EXPECT_NEAR(layered->getBaseMetalness(), 0.7f, 1e-5f);
  EXPECT_NEAR(layered->getSpecularRoughness(), 0.2f, 1e-5f);
  EXPECT_NEAR(layered->getCoatWeight(), 0.0f, 1e-5f);
  EXPECT_NEAR(layered->getCoatRoughness(), 0.2f, 1e-5f);
  EXPECT_NEAR(layered->getEmissionColor().r, 1.0f, 1e-5f);
  EXPECT_NEAR(layered->getEmissionColor().g, 1.0f, 1e-5f);
  EXPECT_NEAR(layered->getEmissionColor().b, 1.0f, 1e-5f);
  EXPECT_NEAR(layered->getEmissionLuminance(), 0.3f, 1e-5f);
  EXPECT_TRUE(layered->getNormalMap().isValid());
  EXPECT_TRUE(layered->getEmissionColorMap().isValid());
  EXPECT_TRUE(layered->getMetalnessRoughnessMap().isValid());
  EXPECT_EQ(layered->getMetalnessRoughnessMap().get(),
            layered->getGeometryOcclusionMap().get());

  auto separate =
      pbr(container->getMaterial(PhMujocoContainer3dResource::materialId(1)));
  ASSERT_NE(separate, nullptr);
  EXPECT_NEAR(separate->getBaseMetalness(), 1.0f, 1e-5f);
  EXPECT_NEAR(separate->getSpecularRoughness(), 1.0f, 1e-5f);
  EXPECT_TRUE(separate->isTransparent());
  EXPECT_TRUE(separate->getGeometryOcclusionMap().isValid());
  auto *baseOpacity =
      dynamic_cast<PhImageTextureResource *>(separate->getBaseColorMap().get());
  ASSERT_NE(baseOpacity, nullptr);
  ASSERT_NE(baseOpacity->getImage(), nullptr);
  EXPECT_NEAR(baseOpacity->getImage()->getPixel(0, 0).a, 0.4f, 0.01f);
  auto *packed = dynamic_cast<PhImageTextureResource *>(
      separate->getMetalnessRoughnessMap().get());
  ASSERT_NE(packed, nullptr);
  ASSERT_NE(packed->getImage(), nullptr);
  const PhColor packedPixel = packed->getImage()->getPixel(0, 0);
  EXPECT_NEAR(packedPixel.r, 1.0f, 0.01f);
  EXPECT_NEAR(packedPixel.g, 0.25f, 0.01f);
  EXPECT_NEAR(packedPixel.b, 0.75f, 0.01f);

  auto legacy =
      pbr(container->getMaterial(PhMujocoContainer3dResource::materialId(2)));
  ASSERT_NE(legacy, nullptr);
  EXPECT_NEAR(legacy->getSpecularWeight(), 0.3f, 1e-5f);
  EXPECT_NEAR(legacy->getSpecularRoughness(), std::sqrt(2.0f / 66.0f), 1e-5f);
  EXPECT_NEAR(legacy->getCoatWeight(), 0.6f, 1e-5f);
  EXPECT_NEAR(legacy->getEmissionColor().r, 0.2f, 1e-5f);
  EXPECT_NEAR(legacy->getEmissionColor().g, 0.3f, 1e-5f);
  EXPECT_NEAR(legacy->getEmissionColor().b, 0.4f, 1e-5f);
  EXPECT_NEAR(legacy->getEmissionLuminance(), 0.2f, 1e-5f);

  auto emissive =
      pbr(container->getMaterial(PhMujocoContainer3dResource::materialId(3)));
  ASSERT_NE(emissive, nullptr);
  EXPECT_TRUE(emissive->getEmissionColorMap().isValid());
  EXPECT_NEAR(emissive->getEmissionLuminance(), 1.0f, 1e-5f);

  std::unique_ptr<PhNode3d> root(importMujocoScene(path, container.get()));
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);
  auto *layeredNode = findDescendant(root.get(), "layered_geom");
  ASSERT_NE(layeredNode, nullptr);
  auto *renderer = layeredNode->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  ASSERT_EQ(renderer->getMaterials().size(), 1u);
  auto *direct = dynamic_cast<PhPbrMaterial3dResource *>(
      renderer->getMaterials()[0].get());
  ASSERT_NE(direct, nullptr);
  EXPECT_TRUE(direct->getNormalMap().isValid());
  EXPECT_TRUE(direct->getMetalnessRoughnessMap().isValid());
}

TEST(PhantomMujocoImportTest, ImportsSceneLights) {
  constexpr const char *kLightsMjcf = R"MJCF(
<mujoco model="lights">
  <worldbody>
    <body name="fixture" pos=".4 .5 .6">
      <geom type="sphere" size=".05"/>
      <light name="key" type="spot" pos=".1 .2 .3" dir="1 0 0"
             diffuse=".2 .4 .8" intensity="2.5" range="6" cutoff="35"
             exponent="10" castshadow="true"/>
    </body>
    <light name="fill" type="point" pos="0 0 1" diffuse=".3 .2 .1"
           intensity="300" range="2" castshadow="false"/>
    <light name="sun" type="directional" dir="0 0 -1" active="false"/>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kLightsMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  auto *keyNode = findDescendant(scene.getRootNode(), "key");
  ASSERT_NE(keyNode, nullptr);
  auto *key = keyNode->getComponent<PhLightComponent3d>();
  ASSERT_NE(key, nullptr);
  EXPECT_EQ(key->getLightType(), PhLightComponent3d::LightType::Spot);
  EXPECT_NEAR(key->getColor().r, 0.2f, 1e-5f);
  EXPECT_NEAR(key->getColor().g, 0.4f, 1e-5f);
  EXPECT_NEAR(key->getColor().b, 0.8f, 1e-5f);
  EXPECT_NEAR(key->getIntensity(), 2.5e-5f, 1.0e-8f);
  EXPECT_NEAR(key->getRange(), 6.0f, 1e-5f);
  EXPECT_NEAR(key->getSpotAngle(), 35.0f, 1e-5f);
  const float expectedInner =
      std::acos(std::pow(0.5f, 0.1f)) * 180.0f / std::numbers::pi_v<float>;
  EXPECT_NEAR(key->getInnerSpotAngle(), expectedInner, 1e-5f);
  EXPECT_TRUE(key->getCastShadows());
  EXPECT_TRUE(key->isEnabled());

  PhLightRenderData keyData;
  ASSERT_TRUE(key->getLightData(keyData));
  EXPECT_TRUE(keyData.position.isApprox(PhVector3f(0.5f, 0.9f, -0.7f), 1e-5f));
  EXPECT_TRUE(keyData.direction.isApprox(PhVector3f(1.0f, 0.0f, 0.0f), 1e-5f));

  auto *fillNode = findDescendant(scene.getRootNode(), "fill");
  ASSERT_NE(fillNode, nullptr);
  auto *fill = fillNode->getComponent<PhLightComponent3d>();
  ASSERT_NE(fill, nullptr);
  EXPECT_EQ(fill->getLightType(), PhLightComponent3d::LightType::Point);
  EXPECT_NEAR(fill->getIntensity(), 0.003f, 1e-6f);
  EXPECT_NEAR(fill->getRange(), 2.0f, 1e-5f);
  EXPECT_FALSE(fill->getCastShadows());

  auto *sunNode = findDescendant(scene.getRootNode(), "sun");
  ASSERT_NE(sunNode, nullptr);
  auto *sun = sunNode->getComponent<PhLightComponent3d>();
  ASSERT_NE(sun, nullptr);
  EXPECT_EQ(sun->getLightType(), PhLightComponent3d::LightType::Directional);
  EXPECT_FALSE(sun->isEnabled());
  EXPECT_EQ(scene.getLights().size(), 2u);

  PhScene3d reloaded;
  PhScene3dArchive::loadScene(reloaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);
  auto *reloadedKeyNode = findDescendant(reloaded.getRootNode(), "key");
  ASSERT_NE(reloadedKeyNode, nullptr);
  auto *reloadedKey = reloadedKeyNode->getComponent<PhLightComponent3d>();
  ASSERT_NE(reloadedKey, nullptr);
  EXPECT_EQ(reloadedKey->getLightType(), PhLightComponent3d::LightType::Spot);
  EXPECT_NEAR(reloadedKey->getIntensity(), 2.5e-5f, 1.0e-8f);
  EXPECT_TRUE(reloadedKey->getCastShadows());
  EXPECT_EQ(reloaded.getLights().size(), 2u);
}

// MuJoCo's default texture type is a cube map. The official 3x3x3 cube model
// relies on this: each cubelet image is a 3x4 grid whose populated cells are
// assigned to selected cube faces. Phantom currently renders Texture2D, so the
// importer must flatten those faces and generate matching UVs for a mesh that
// did not author any.
TEST(PhantomMujocoImportTest, FlattensCubeTexturesAndGeneratesMeshUvs) {
  const auto directory =
      std::filesystem::temp_directory_path() /
      ("phantom_mujoco_cube_texture_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  const auto assets = directory / "assets";
  ASSERT_TRUE(std::filesystem::create_directories(assets));

  constexpr int faceSize = 4;
  PhImage source(faceSize * 4, faceSize * 3, PhPixelFormat::RGB8);
  source.fill(0, 0, 0);
  const std::array<PhColor, 6> colors = {
      PhColor(1.0f, 0.0f, 0.0f), PhColor(0.0f, 1.0f, 0.0f),
      PhColor(0.0f, 0.0f, 1.0f), PhColor(1.0f, 1.0f, 0.0f),
      PhColor(1.0f, 0.0f, 1.0f), PhColor(0.0f, 1.0f, 1.0f)};
  // .U..LFRB.D..: face order in the compiled model is R,L,U,D,F,B.
  const std::array<int, 6> gridCells = {6, 4, 1, 9, 5, 7};
  for (int face = 0; face < 6; ++face) {
    const int cell = gridCells[static_cast<size_t>(face)];
    const int ox = (cell % 4) * faceSize;
    const int oy = (cell / 4) * faceSize;
    for (int y = 0; y < faceSize; ++y)
      for (int x = 0; x < faceSize; ++x)
        source.setPixel(ox + x, oy + y, colors[static_cast<size_t>(face)]);
  }
  const auto texturePath = assets / "faces.png";
  ASSERT_TRUE(source.save(texturePath.string().c_str()));

  const auto modelPath = directory / "cube.xml";
  std::ofstream(modelPath) << R"MJCF(
<mujoco model="cube_texture">
  <compiler texturedir="assets"/>
  <asset>
    <texture file="faces.png" gridsize="3 4" gridlayout=".U..LFRB.D.."/>
    <material name="faces" texture="faces"/>
    <mesh name="cube"
          vertex="-1 -1 -1  1 -1 -1  -1 1 -1  1 1 -1
                  -1 -1  1  1 -1  1  -1 1  1  1 1  1"/>
  </asset>
  <worldbody>
    <geom name="cubelet" type="mesh" mesh="cube" material="faces"/>
  </worldbody>
</mujoco>
)MJCF";

  auto container = std::make_shared<PhMujocoContainer3dResource>();
  ASSERT_TRUE(container->loadSource(modelPath.string()));
  ASSERT_EQ(container->getTextureCount(), 1u);
  auto material =
      pbr(container->getMaterial(PhMujocoContainer3dResource::materialId(0)));
  ASSERT_NE(material, nullptr);
  auto *texture =
      dynamic_cast<PhImageTextureResource *>(material->getBaseColorMap().get());
  ASSERT_NE(texture, nullptr);
  const auto atlas = texture->getImage();
  ASSERT_NE(atlas, nullptr);
  EXPECT_EQ(atlas->width(), 3 * (faceSize + 2));
  EXPECT_EQ(atlas->height(), 2 * (faceSize + 2));
  for (int face = 0; face < 6; ++face) {
    const int tileSize = faceSize + 2;
    const int x = (face % 3) * tileSize + 1 + faceSize / 2;
    const int y = (face / 3) * tileSize + 1 + faceSize / 2;
    const PhColor actual = atlas->getPixel(x, y);
    const PhColor expected = colors[static_cast<size_t>(face)];
    EXPECT_NEAR(actual.r, expected.r, 0.01f);
    EXPECT_NEAR(actual.g, expected.g, 0.01f);
    EXPECT_NEAR(actual.b, expected.b, 0.01f);
  }

  const auto mesh = container->getMesh(PhMujocoContainer3dResource::meshId(0));
  ASSERT_NE(mesh, nullptr);
  ASSERT_EQ(mesh->getVertexData().size(),
            mesh->getVertexCount() * sizeof(PhMesh3d::Vertex));
  const auto *vertices =
      reinterpret_cast<const PhMesh3d::Vertex *>(mesh->getVertexData().data());
  std::set<std::pair<int, int>> usedTiles;
  for (uint32_t i = 0; i < mesh->getVertexCount(); ++i) {
    const auto uv = vertices[i].texCoord;
    EXPECT_GT(uv.x(), 0.0f);
    EXPECT_LT(uv.x(), 1.0f);
    EXPECT_GT(uv.y(), 0.0f);
    EXPECT_LT(uv.y(), 1.0f);
    usedTiles.emplace(std::min(static_cast<int>(uv.x() * 3.0f), 2),
                      std::min(static_cast<int>(uv.y() * 2.0f), 1));
  }
  EXPECT_EQ(usedTiles.size(), 6u);

  // A direct file import (without AssetServer registration) must retain the
  // same textured material too.
  std::unique_ptr<PhNode3d> root(importMujocoScene(modelPath.string()));
  ASSERT_NE(root, nullptr);
  auto *cubelet = findDescendant(root.get(), "cubelet");
  ASSERT_NE(cubelet, nullptr);
  auto *renderer = cubelet->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  ASSERT_EQ(renderer->getMaterials().size(), 1u);
  auto *directMaterial = dynamic_cast<PhPbrMaterial3dResource *>(
      renderer->getMaterials()[0].get());
  ASSERT_NE(directMaterial, nullptr);
  EXPECT_NE(directMaterial->getBaseColorMap().get(), nullptr);

  std::filesystem::remove_all(directory);
}

// A collision geom (group 3+) that overlaps a visual one must not be rendered
// -- otherwise it z-fights with and hides the surface it wraps. It keeps
// colliding.
TEST(PhantomMujocoImportTest, CollisionGroupGeomsGetNoVisual) {
  constexpr const char *kOverlapMjcf = R"MJCF(
<mujoco model="overlap">
  <worldbody>
    <body name="thing">
      <freejoint/>
      <geom name="vis" type="box" size=".1 .1 .1" rgba="1 0 0 1"/>
      <geom name="col" type="box" size=".1 .1 .1" group="3"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kOverlapMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  // The visual geom renders and collides.
  auto *vis = findDescendant(scene.getRootNode(), "vis");
  ASSERT_NE(vis, nullptr);
  EXPECT_NE(vis->getComponent<PhMeshRendererComponent3d>(), nullptr);

  // The collision geom collides but has no visual to z-fight with.
  auto *col = findDescendant(scene.getRootNode(), "col");
  ASSERT_NE(col, nullptr);
  EXPECT_NE(col->getComponent<PhColliderComponent3d>(), nullptr);
  EXPECT_EQ(col->getComponent<PhMeshRendererComponent3d>(), nullptr);
  EXPECT_EQ(col->getComponent<PhMeshComponent3d>(), nullptr);
}

// A solid mesh geom (e.g. a thin card) renders single-sided so its far face
// cannot show through; open primitives stay double-sided.
TEST(PhantomMujocoImportTest, MeshGeomsAreSingleSidedPrimitivesDoubleSided) {
  constexpr const char *kMjcf = R"MJCF(
<mujoco model="sided">
  <asset><mesh name="tet" vertex="0 0 0  1 0 0  0 1 0  0 0 1"/></asset>
  <worldbody>
    <geom name="m" type="mesh" mesh="tet"/>
    <geom name="b" type="box" size=".1 .1 .1"/>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kMjcf);
  auto container = std::make_shared<PhMujocoContainer3dResource>();
  ASSERT_TRUE(container->loadSource(path));
  std::remove(path.c_str());

  bool sawMesh = false, sawBox = false;
  for (const auto &m : container->getMaterials()) {
    if (!m.material)
      continue;
    if (m.name == "m") {
      sawMesh = true;
      EXPECT_FALSE(pbr(m.material)->getDoubleSided()); // mesh: single-sided
    } else if (m.name == "b") {
      sawBox = true;
      EXPECT_TRUE(pbr(m.material)->getDoubleSided()); // primitive: double-sided
    }
  }
  EXPECT_TRUE(sawMesh);
  EXPECT_TRUE(sawBox);
}

// Rotational friction was hard-coded to MuJoCo's defaults, so a model that
// tuned it (a ball meant to keep rolling, a joint meant to hold) silently got
// the stock values.
TEST(PhantomMujocoImportTest, CarriesRotationalFrictionFromTheModel) {
  constexpr const char *kFrictionMjcf = R"MJCF(
<mujoco model="friction">
  <worldbody>
    <body name="ball" pos="0 0 1"><freejoint/>
      <geom name="g" type="sphere" size=".1" friction="0.3 0.02 0.004"/></body>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kFrictionMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.materials.size(), 1u);
  EXPECT_NEAR(snapshot.materials[0].friction, 0.3f, 1e-5f);
  EXPECT_NEAR(snapshot.materials[0].torsionalFriction, 0.02f, 1e-5f);
  EXPECT_NEAR(snapshot.materials[0].rollingFriction, 0.004f, 1e-5f);
}

TEST(PhantomMujocoImportTest, ImportsFlexSkinAsRenderableMesh) {
  constexpr const char *kFlexMjcf = R"MJCF(
<mujoco model="flex">
  <option solver="CG"/>
  <worldbody>
    <flexcomp type="box" count="4 4 4" spacing=".1 .1 .1" pos="0 0 1"
              radius=".01" rgba=".68 .53 .38 1" name="box" dim="2" mass=".25">
      <contact condim="3" selfcollide="none"/>
      <edge equality="true" damping="1"/>
      <elasticity young="6e6" poisson=".2" thickness=".008"
                  elastic2d="bend" damping="1e-5"/>
    </flexcomp>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kFlexMjcf);

  auto container = std::make_shared<PhMujocoContainer3dResource>();
  ASSERT_TRUE(container->loadSource(path));
  auto published =
      container->getMesh(PhMujocoContainer3dResource::flexMeshId(0));
  ASSERT_NE(published, nullptr);
  EXPECT_GT(published->getVertexCount(), 100u);
  const uint32_t publishedVertexCount = published->getVertexCount();
  ASSERT_TRUE(published->getLocalBounds().isValid());
  EXPECT_GT(published->getLocalBounds().max.x() -
                published->getLocalBounds().min.x(),
            0.25f);
  EXPECT_GT(published->getLocalBounds().min.y(), 0.5f);
  EXPECT_LT(published->getLocalBounds().max.y(), 1.5f);
  EXPECT_NE(
      pbr(container->getMaterial(PhMujocoContainer3dResource::flexMaterialId(0))),
      nullptr);

  PhScene3d scene;
  auto *root = importMujocoScene(path, container.get());
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  std::remove(path.c_str());
  auto *flexNode = findDescendant(root, "box");
  ASSERT_NE(flexNode, nullptr);
  auto *mesh = flexNode->getComponent<PhMeshComponent3d>();
  auto *renderer = flexNode->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(mesh, nullptr);
  ASSERT_NE(renderer, nullptr);
  auto *deformable = flexNode->getComponent<PhDeformableComponent3d>();
  ASSERT_NE(deformable, nullptr);
  EXPECT_EQ(deformable->getDimension(), 2);
  EXPECT_EQ(deformable->getSelfCollision(),
            PhPhysicsDeformableSelfCollision::None);
  EXPECT_EQ(deformable->getEquality(), PhPhysicsDeformableEquality::Edge);
  EXPECT_NEAR(deformable->getYoung(), 6e6f, 1.0f);
  EXPECT_NEAR(deformable->getPoisson(), 0.2f, 1e-5f);
  EXPECT_NEAR(deformable->getThickness(), 0.008f, 1e-6f);
  EXPECT_EQ(deformable->getElastic2d(), PhPhysicsDeformableElastic2d::Bend);
  EXPECT_NE(mesh->getMesh().get(), published.get())
      << "dynamic Flex state must be instance-local, not mutate the asset";
  ASSERT_EQ(renderer->getMaterials().size(), 1u);
  auto flexMaterial = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      renderer->getMaterials()[0]);
  ASSERT_NE(flexMaterial, nullptr);
  EXPECT_NEAR(flexMaterial->getBaseColor().r, 0.68f, 1e-5f);
  EXPECT_NEAR(flexMaterial->getBaseColor().g, 0.53f, 1e-5f);
  EXPECT_NEAR(flexMaterial->getBaseColor().b, 0.38f, 1e-5f);

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  EXPECT_EQ(snapshot.bodies.size(), 1u)
      << "flexcomp implementation-detail point bodies must not be imported";
  EXPECT_GT(snapshot.deformables[0].vertices.size(), 50u);
  EXPECT_GT(snapshot.deformables[0].elements.size(), 100u);

  PhScene3d reloaded;
  PhScene3dArchive::loadScene(reloaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);
  const auto reloadedSnapshot = reloaded.buildPhysicsSnapshot();
  ASSERT_EQ(reloadedSnapshot.deformables.size(), 1u);
  EXPECT_EQ(reloadedSnapshot.deformables[0].vertices.size(),
            snapshot.deformables[0].vertices.size());
  EXPECT_EQ(reloadedSnapshot.deformables[0].elements,
            snapshot.deformables[0].elements);
  EXPECT_NEAR(reloadedSnapshot.deformables[0].young, 6e6f, 1.0f);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  PhPhysicsWriteBack initial;
  world->writeBack(initial);
  ASSERT_EQ(initial.deformables.size(), 1u)
      << "the portable snapshot must compile back into a native MuJoCo Flex";
  ASSERT_EQ(initial.deformables[0].worldVertices.size(),
            snapshot.deformables[0].vertices.size());
  const float initialY = initial.deformables[0].worldVertices.front().y();
  for (int i = 0; i < 100; ++i)
    world->step(0.001);
  PhPhysicsWriteBack moved;
  world->writeBack(moved);
  ASSERT_EQ(moved.deformables.size(), 1u);
  EXPECT_LT(moved.deformables[0].worldVertices.front().y(), initialY - 0.001f);
  scene.applyPhysicsWriteBack(moved);
  EXPECT_EQ(mesh->getMesh()->getVertexCount(),
            2 * snapshot.deformables[0].vertices.size());
  EXPECT_EQ(published->getVertexCount(), publishedVertexCount);
}

TEST(PhantomMujocoImportTest,
     ImportsTrilinearMeshFlexWithoutGeneratedNodeBodies) {
  TempMjcfDirectory source;
  const std::string path = writeTrilinearTestScene(source);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_interp[0], 1);
  EXPECT_EQ(native->flex_nodenum[0], 8);
  EXPECT_EQ(native->flex_vertnum[0], 34);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);

  auto *softbodyNode = findDescendant(root, "softbody");
  ASSERT_NE(softbodyNode, nullptr);
  auto *deformable = softbodyNode->getComponent<PhDeformableComponent3d>();
  ASSERT_NE(deformable, nullptr);
  EXPECT_EQ(deformable->getDimension(), 2);
  EXPECT_EQ(deformable->getDof(), PhPhysicsDeformableDof::Trilinear);
  EXPECT_EQ(deformable->getVertices().size(), 34u);
  EXPECT_EQ(deformable->getElements().size(), 192u);
  EXPECT_NEAR(deformable->getMass(), 0.05f, 1e-6f);
  EXPECT_NEAR(deformable->getYoung(), 1000.0f, 1e-3f);
  EXPECT_NEAR(deformable->getPoisson(), 0.1f, 1e-6f);
  EXPECT_NEAR(deformable->getElasticDamping(), 0.001f, 1e-7f);
  EXPECT_EQ(deformable->getElastic2d(), PhPhysicsDeformableElastic2d::None);
  EXPECT_EQ(deformable->getSelfCollision(),
            PhPhysicsDeformableSelfCollision::None);
  EXPECT_FALSE(deformable->getInternalCollision());

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  EXPECT_EQ(snapshot.bodies.size(), 2u)
      << "the eight trilinear interpolation nodes are native implementation "
         "details";
  ASSERT_EQ(snapshot.joints.size(), 1u);
  EXPECT_EQ(snapshot.joints[0].type, PhPhysicsJointType::Slider);
  EXPECT_NEAR(snapshot.joints[0].damping, 500.0f, 1e-4f);
  ASSERT_EQ(snapshot.actuators.size(), 1u);
  EXPECT_EQ(snapshot.actuators[0].type, PhPhysicsActuatorType::Position);
  EXPECT_NEAR(snapshot.actuators[0].gear, -1.0f, 1e-6f);
  EXPECT_NEAR(snapshot.actuators[0].ctrlMin, -1.0f, 1e-6f);
  EXPECT_NEAR(snapshot.actuators[0].ctrlMax, 1.0f, 1e-6f);
  EXPECT_NEAR(snapshot.actuators[0].gain, 1000.0f, 1e-4f);
  EXPECT_EQ(snapshot.deformables[0].dof, PhPhysicsDeformableDof::Trilinear);
  EXPECT_NEAR(snapshot.deformables[0].mass, 0.05f, 1e-6f);

  PhScene3d reloaded;
  PhScene3dArchive::loadScene(reloaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);
  const auto reloadedSnapshot = reloaded.buildPhysicsSnapshot();
  ASSERT_EQ(reloadedSnapshot.deformables.size(), 1u);
  EXPECT_EQ(reloadedSnapshot.deformables[0].dof,
            PhPhysicsDeformableDof::Trilinear);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  PhPhysicsWriteBack initial;
  world->writeBack(initial);
  ASSERT_EQ(initial.deformables.size(), 1u)
      << "the portable scene must rebuild as a native trilinear Flex";
  ASSERT_EQ(initial.deformables[0].worldVertices.size(), 34u);
  for (int i = 0; i < 20; ++i)
    world->step(0.001);
  PhPhysicsWriteBack moved;
  world->writeBack(moved);
  ASSERT_EQ(moved.deformables.size(), 1u);
  ASSERT_EQ(moved.deformables[0].worldVertices.size(), 34u);
  for (const auto &vertex : moved.deformables[0].worldVertices)
    EXPECT_TRUE(std::isfinite(vertex.x()) && std::isfinite(vertex.y()) &&
                std::isfinite(vertex.z()));
}

TEST(PhantomMujocoImportTest,
     ImportsTexturedFlexAndPreservesUvsWhileDeforming) {
  TempMjcfDirectory source;
  const std::string path = writeTexturedTrilinearTestScene(source);

  auto container = std::make_shared<PhMujocoContainer3dResource>();
  ASSERT_TRUE(container->loadSource(path));
  auto material =
      pbr(container->getMaterial(PhMujocoContainer3dResource::flexMaterialId(0)));
  ASSERT_NE(material, nullptr);
  ASSERT_NE(material->getBaseColorMap().get(), nullptr);
  EXPECT_EQ(container->getTextureCount(), 1u);

  PhScene3d scene;
  auto *root = importMujocoScene(path, container.get());
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *softbodyNode = findDescendant(root, "softbody");
  ASSERT_NE(softbodyNode, nullptr);
  auto *deformable = softbodyNode->getComponent<PhDeformableComponent3d>();
  auto *meshComponent = softbodyNode->getComponent<PhMeshComponent3d>();
  auto *renderer = softbodyNode->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(deformable, nullptr);
  ASSERT_NE(meshComponent, nullptr);
  ASSERT_NE(renderer, nullptr);
  ASSERT_EQ(renderer->getMaterials().size(), 1u);
  auto directMaterial = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      renderer->getMaterials()[0]);
  ASSERT_NE(directMaterial, nullptr);
  EXPECT_NE(directMaterial->getBaseColorMap().get(), nullptr);

  const auto &textureCoordinates = deformable->getTextureCoordinates();
  const auto &elementTextureCoordinates =
      deformable->getElementTextureCoordinates();
  ASSERT_FALSE(textureCoordinates.empty());
  EXPECT_EQ(elementTextureCoordinates.size(), deformable->getElements().size());
  EXPECT_GT(textureCoordinates.size(), deformable->getVertices().size())
      << "the OBJ seam must remain a per-corner UV mapping";

  const auto expectVariedUvs = [](const PhMesh3dResource &mesh) {
    ASSERT_EQ(mesh.getVertexData().size(),
              mesh.getVertexCount() * sizeof(PhMesh3d::Vertex));
    const auto *vertices =
        reinterpret_cast<const PhMesh3d::Vertex *>(mesh.getVertexData().data());
    float minimumU = std::numeric_limits<float>::max();
    float maximumU = std::numeric_limits<float>::lowest();
    float minimumV = std::numeric_limits<float>::max();
    float maximumV = std::numeric_limits<float>::lowest();
    for (uint32_t i = 0; i < mesh.getVertexCount(); ++i) {
      minimumU = std::min(minimumU, vertices[i].texCoord.x());
      maximumU = std::max(maximumU, vertices[i].texCoord.x());
      minimumV = std::min(minimumV, vertices[i].texCoord.y());
      maximumV = std::max(maximumV, vertices[i].texCoord.y());
    }
    EXPECT_GT(maximumU - minimumU, 0.5f);
    EXPECT_GT(maximumV - minimumV, 0.5f);
  };

  auto renderMesh = meshComponent->getMesh().get();
  ASSERT_NE(renderMesh, nullptr);
  EXPECT_EQ(renderMesh->getVertexCount(), 2 * deformable->getElements().size());
  expectVariedUvs(*renderMesh);

  auto movedVertices = deformable->getVertices();
  for (auto &vertex : movedVertices)
    vertex.y() += 0.01f;
  deformable->applyWorldVertices(movedVertices);
  renderMesh = meshComponent->getMesh().get();
  ASSERT_NE(renderMesh, nullptr);
  EXPECT_EQ(renderMesh->getVertexCount(), 2 * deformable->getElements().size());
  expectVariedUvs(*renderMesh);

  PhScene3d reloaded;
  PhScene3dArchive::loadScene(reloaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);
  auto *reloadedSoftbody = findDescendant(reloaded.getRootNode(), "softbody");
  ASSERT_NE(reloadedSoftbody, nullptr);
  auto *reloadedDeformable =
      reloadedSoftbody->getComponent<PhDeformableComponent3d>();
  ASSERT_NE(reloadedDeformable, nullptr);
  EXPECT_EQ(reloadedDeformable->getTextureCoordinates(), textureCoordinates);
  EXPECT_EQ(reloadedDeformable->getElementTextureCoordinates(),
            elementTextureCoordinates);
}

TEST(PhantomMujocoImportTest,
     ImportsRadialSoftBoxAndPreservesItsMaterialAndDof) {
  TempMjcfDirectory source;
  const std::string path = writeRadialSoftBoxTestScene(source);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_dim[0], 3);
  EXPECT_EQ(native->flex_interp[0], 0);
  EXPECT_EQ(native->flex_vertnum[0], 219);
  EXPECT_EQ(native->flex_elemnum[0], 432);
  const int firstVertexBody = native->flex_vertbodyid[native->flex_vertadr[0]];
  ASSERT_GT(firstVertexBody, 0);
  EXPECT_EQ(native->body_jntnum[firstVertexBody], 1);

  auto container = std::make_shared<PhMujocoContainer3dResource>();
  ASSERT_TRUE(container->loadSource(path));
  auto material =
      pbr(container->getMaterial(PhMujocoContainer3dResource::flexMaterialId(0)));
  ASSERT_NE(material, nullptr);
  ASSERT_NE(material->getBaseColorMap().get(), nullptr);
  auto texturedMesh =
      container->getMesh(PhMujocoContainer3dResource::flexMeshId(0));
  ASSERT_NE(texturedMesh, nullptr);
  const auto expectVariedUvs = [](const PhMesh3dResource &mesh) {
    ASSERT_GT(mesh.getVertexCount(), 0u);
    const auto *vertices =
        reinterpret_cast<const PhMesh3d::Vertex *>(mesh.getVertexData().data());
    float minimumU = std::numeric_limits<float>::max();
    float maximumU = std::numeric_limits<float>::lowest();
    float minimumV = std::numeric_limits<float>::max();
    float maximumV = std::numeric_limits<float>::lowest();
    for (uint32_t i = 0; i < mesh.getVertexCount(); ++i) {
      minimumU = std::min(minimumU, vertices[i].texCoord.x());
      maximumU = std::max(maximumU, vertices[i].texCoord.x());
      minimumV = std::min(minimumV, vertices[i].texCoord.y());
      maximumV = std::max(maximumV, vertices[i].texCoord.y());
    }
    EXPECT_GT(maximumU - minimumU, 0.5f);
    EXPECT_GT(maximumV - minimumV, 0.5f);
  };
  expectVariedUvs(*texturedMesh);

  PhScene3d scene;
  auto *root = importMujocoScene(path, container.get());
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *softboxNode = findDescendant(root, "softbox");
  ASSERT_NE(softboxNode, nullptr);
  auto *deformable = softboxNode->getComponent<PhDeformableComponent3d>();
  auto *meshComponent = softboxNode->getComponent<PhMeshComponent3d>();
  auto *renderer = softboxNode->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(deformable, nullptr);
  ASSERT_NE(meshComponent, nullptr);
  ASSERT_NE(renderer, nullptr);
  EXPECT_EQ(deformable->getDimension(), 3);
  EXPECT_EQ(deformable->getDof(), PhPhysicsDeformableDof::Radial);
  EXPECT_EQ(deformable->getVertices().size(), 219u);
  EXPECT_EQ(deformable->getElements().size(), 1728u);
  EXPECT_GT(deformable->getMass(), 0.9f);
  EXPECT_LT(deformable->getMass(), 1.1f)
      << "the parent body's sphere mass must not be counted as Flex mass";
  EXPECT_EQ(deformable->getEquality(), PhPhysicsDeformableEquality::Edge);
  EXPECT_EQ(deformable->getSelfCollision(),
            PhPhysicsDeformableSelfCollision::None);
  EXPECT_FALSE(deformable->getInternalCollision());
  ASSERT_FALSE(deformable->getTextureCoordinates().empty());
  EXPECT_EQ(deformable->getElementTextureCoordinates().size(),
            deformable->getElements().size());
  ASSERT_EQ(renderer->getMaterials().size(), 1u);
  auto importedMaterial = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      renderer->getMaterials()[0]);
  ASSERT_NE(importedMaterial, nullptr);
  EXPECT_NE(importedMaterial->getBaseColorMap().get(), nullptr);
  deformable->applyWorldVertices(deformable->getVertices());
  ASSERT_NE(meshComponent->getMesh().get(), nullptr);
  expectVariedUvs(*meshComponent->getMesh().get());

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  EXPECT_EQ(snapshot.deformables[0].dof, PhPhysicsDeformableDof::Radial);
  EXPECT_TRUE(snapshot.deformables[0].fixedVertices.empty());
  ASSERT_EQ(snapshot.deformables[0].pins.size(), 1u);
  EXPECT_EQ(snapshot.deformables[0].pins[0].vertex, 0u);
  EXPECT_EQ(snapshot.bodies.size(), 2u)
      << "radial flex implementation bodies must not become rigid bodies";

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  PhPhysicsWriteBack initial;
  world->writeBack(initial);
  const auto *initialSoftbox = findDeformable(initial, "mjdef_0");
  ASSERT_NE(initialSoftbox, nullptr)
      << "the portable snapshot must rebuild as a native radial Flex";
  ASSERT_EQ(initialSoftbox->worldVertices.size(),
            snapshot.deformables[0].vertices.size());
  for (int i = 0; i < 100; ++i)
    world->step(0.002);
  PhPhysicsWriteBack moved;
  world->writeBack(moved);
  const auto *movedSoftbox = findDeformable(moved, "mjdef_0");
  ASSERT_NE(movedSoftbox, nullptr);
  ASSERT_EQ(movedSoftbox->worldVertices.size(),
            initialSoftbox->worldVertices.size());
  for (const auto &vertex : movedSoftbox->worldVertices)
    EXPECT_TRUE(std::isfinite(vertex.x()) && std::isfinite(vertex.y()) &&
                std::isfinite(vertex.z()));

  PhScene3d reloaded;
  PhScene3dArchive::loadScene(reloaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);
  const auto reloadedSnapshot = reloaded.buildPhysicsSnapshot();
  ASSERT_EQ(reloadedSnapshot.deformables.size(), 1u);
  EXPECT_EQ(reloadedSnapshot.deformables[0].dof,
            PhPhysicsDeformableDof::Radial);
}

TEST(PhantomMujocoImportTest, ImportsPinnedFlagAndAmbientWind) {
  TempMjcfDirectory source;
  const std::string path = writeFlagTestScene(source);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_vertnum[0], 171);
  const int firstFlagBody = mj_name2id(native.get(), mjOBJ_BODY, "flag_0");
  ASSERT_GT(firstFlagBody, 0);
  int connectEquality = -1;
  for (int e = 0; e < native->neq; ++e)
    if (native->eq_type[e] == mjEQ_CONNECT)
      connectEquality = e;
  ASSERT_GE(connectEquality, 0);
  EXPECT_EQ(native->eq_obj1id[connectEquality], firstFlagBody);
  EXPECT_EQ(native->eq_obj2id[connectEquality], 0);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *world = root->getComponent<PhPhysicsWorldComponent3d>();
  ASSERT_NE(world, nullptr);
  EXPECT_FLOAT_EQ(world->getFluidDensity(), 10.0f);
  EXPECT_TRUE(
      world->getFluidVelocity().isApprox(PhVector3f(5.0f, 0.0f, -5.0f), 1e-6f));

  auto *flagNode = findDescendant(root, "flag");
  ASSERT_NE(flagNode, nullptr);
  auto *deformable = flagNode->getComponent<PhDeformableComponent3d>();
  ASSERT_NE(deformable, nullptr);
  EXPECT_EQ(deformable->getVertices().size(), 171u);
  EXPECT_EQ(deformable->getFixedVertices(), std::vector<uint32_t>({0}));
  EXPECT_EQ(deformable->getEquality(), PhPhysicsDeformableEquality::Edge);
  EXPECT_EQ(deformable->getElastic2d(), PhPhysicsDeformableElastic2d::None);

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  EXPECT_TRUE(snapshot.world.fluidVelocity.isApprox(
      PhVector3f(5.0f, 0.0f, -5.0f), 1e-6f));
  EXPECT_EQ(snapshot.deformables[0].fixedVertices, std::vector<uint32_t>({0}));
  EXPECT_TRUE(snapshot.joints.empty())
      << "the flex pin belongs to the deformable, not a duplicate rigid joint";

  PhScene3d reloaded;
  PhScene3dArchive::loadScene(reloaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);
  const auto reloadedSnapshot = reloaded.buildPhysicsSnapshot();
  ASSERT_EQ(reloadedSnapshot.deformables.size(), 1u);
  EXPECT_TRUE(reloadedSnapshot.world.fluidVelocity.isApprox(
      snapshot.world.fluidVelocity, 1e-6f));
  EXPECT_EQ(reloadedSnapshot.deformables[0].fixedVertices,
            snapshot.deformables[0].fixedVertices);

  PhMujocoProvider provider;
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  PhPhysicsWriteBack initial;
  physics->writeBack(initial);
  ASSERT_EQ(initial.deformables.size(), 1u);
  ASSERT_EQ(initial.deformables[0].worldVertices.size(), 171u);
  const auto initialVertices = initial.deformables[0].worldVertices;
  for (int i = 0; i < 500; ++i)
    physics->step(0.002);
  PhPhysicsWriteBack moved;
  physics->writeBack(moved);
  ASSERT_EQ(moved.deformables.size(), 1u);
  ASSERT_EQ(moved.deformables[0].worldVertices.size(), 171u);
  EXPECT_LT((moved.deformables[0].worldVertices[0] - initialVertices[0]).norm(),
            0.05f);
  float maximumFreeDisplacement = 0.0f;
  for (size_t i = 1; i < initialVertices.size(); ++i)
    maximumFreeDisplacement = std::max(
        maximumFreeDisplacement,
        (moved.deformables[0].worldVertices[i] - initialVertices[i]).norm());
  EXPECT_GT(maximumFreeDisplacement, 0.01f);
}

TEST(PhantomMujocoImportTest, MovingBodyPinsFollowTheirRigidBody) {
  TempMjcfDirectory source;
  PhScene3d scene;
  scene.getRootNode()->addChild(
      importMujocoScene(writeMovingPinnedFlexTestScene(source)));

  auto *pad = findDescendant(scene.getRootNode(), "pad");
  auto *finger = findDescendant(scene.getRootNode(), "finger");
  auto *hand = findDescendant(scene.getRootNode(), "hand");
  ASSERT_NE(pad, nullptr);
  ASSERT_NE(finger, nullptr);
  ASSERT_NE(hand, nullptr);
  auto *deformable = pad->getComponent<PhDeformableComponent3d>();
  auto *fingerBody = finger->getComponent<PhRigidBodyComponent3d>();
  auto *actuator = hand->getComponent<PhActuatorComponent3d>();
  ASSERT_NE(deformable, nullptr);
  ASSERT_NE(fingerBody, nullptr);
  ASSERT_NE(actuator, nullptr);
  ASSERT_EQ(deformable->getPins().size(), 2u);
  EXPECT_TRUE(deformable->getFixedVertices().empty());
  for (const auto &pin : deformable->getPins())
    EXPECT_EQ(pin.bodyId, fingerBody->getId());

  actuator->setControl(0.2f);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  ASSERT_EQ(snapshot.deformables[0].pins.size(), 2u);

  PhScene3d reloaded;
  PhScene3dArchive::loadScene(reloaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);
  const auto reloadedSnapshot = reloaded.buildPhysicsSnapshot();
  ASSERT_EQ(reloadedSnapshot.deformables.size(), 1u);
  ASSERT_EQ(reloadedSnapshot.deformables[0].pins.size(), 2u);
  for (size_t i = 0; i < snapshot.deformables[0].pins.size(); ++i) {
    EXPECT_EQ(reloadedSnapshot.deformables[0].pins[i].vertex,
              snapshot.deformables[0].pins[i].vertex);
    EXPECT_EQ(reloadedSnapshot.deformables[0].pins[i].bodyId,
              snapshot.deformables[0].pins[i].bodyId);
    EXPECT_TRUE(reloadedSnapshot.deformables[0].pins[i].localAnchor.isApprox(
        snapshot.deformables[0].pins[i].localAnchor, 1e-6f));
  }

  PhMujocoProvider provider;
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  for (int i = 0; i < 300; ++i)
    physics->step(0.001);

  PhPhysicsWriteBack writeBack;
  physics->writeBack(writeBack);
  const auto *fingerState = findBody(writeBack, fingerBody->getId());
  const auto *padState =
      findDeformable(writeBack, snapshot.deformables[0].deformableId);
  ASSERT_NE(fingerState, nullptr);
  ASSERT_NE(padState, nullptr);
  for (const auto &pin : snapshot.deformables[0].pins) {
    ASSERT_LT(pin.vertex, padState->worldVertices.size());
    const PhVector4f expected(fingerState->worldTransform.toMatrix() *
                              PhVector4f(pin.localAnchor.x(),
                                         pin.localAnchor.y(),
                                         pin.localAnchor.z(), 1.0f));
    EXPECT_NEAR((padState->worldVertices[pin.vertex] -
                 PhVector3f(expected.x(), expected.y(), expected.z()))
                    .norm(),
                0.0f, 0.002f);
  }
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltMovingBodyPinsFollowTheirRigidBody) {
  PhJoltProvider provider;
  expectMovingBodyPinsFollow(provider, 0.003f);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletMovingBodyPinsFollowTheirRigidBody) {
  PhBulletProvider provider;
  expectMovingBodyPinsFollow(provider, 0.003f);
}
#endif

TEST(PhantomMujocoImportTest, FixedTendonPositionActuatorDrivesSliders) {
  PhMujocoProvider provider;
  expectSliderTendonClosesSymmetrically(provider, 0.005f);
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltFixedTendonPositionActuatorDrivesSliders) {
  PhJoltProvider provider;
  expectSliderTendonClosesSymmetrically(provider, 0.01f);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletFixedTendonPositionActuatorDrivesSliders) {
  PhBulletProvider provider;
  expectSliderTendonClosesSymmetrically(provider, 0.015f);
}
#endif

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltUsesMujocoEitherCollisionFilter) {
  PhJoltProvider provider;
  expectMujocoEitherCollisionFilter(provider);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletUsesMujocoEitherCollisionFilter) {
  PhBulletProvider provider;
  expectMujocoEitherCollisionFilter(provider);
}
#endif

TEST(PhantomMujocoImportTest, PreservesTrilinearControlPins) {
  TempMjcfDirectory source;
  PhScene3d scene;
  auto *root = importMujocoScene(writePinnedVolumePadTestScene(source));
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *finger = findDescendant(root, "finger");
  auto *pad = findDescendant(root, "pad");
  ASSERT_NE(finger, nullptr);
  ASSERT_NE(pad, nullptr);
  auto *fingerBody = finger->getComponent<PhRigidBodyComponent3d>();
  auto *deformable = pad->getComponent<PhDeformableComponent3d>();
  ASSERT_NE(fingerBody, nullptr);
  ASSERT_NE(deformable, nullptr);
  ASSERT_EQ(deformable->getControlPins().size(), 4u);
  for (uint32_t i = 0; i < 4; ++i) {
    EXPECT_EQ(deformable->getControlPins()[i].controlPoint, i);
    EXPECT_EQ(deformable->getControlPins()[i].bodyId, fingerBody->getId());
  }
  ASSERT_GE(deformable->getPins().size(), 4u);

  PhScene3d reloaded;
  PhScene3dArchive::loadScene(reloaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);
  const auto reloadedSnapshot = reloaded.buildPhysicsSnapshot();
  ASSERT_EQ(reloadedSnapshot.deformables.size(), 1u);
  ASSERT_EQ(reloadedSnapshot.deformables[0].controlPins.size(), 4u);
  for (size_t i = 0; i < 4; ++i) {
    EXPECT_EQ(reloadedSnapshot.deformables[0].controlPins[i].controlPoint, i);
    EXPECT_EQ(reloadedSnapshot.deformables[0].controlPins[i].bodyId,
              deformable->getControlPins()[i].bodyId);
  }
}

TEST(PhantomMujocoImportTest, MujocoKeepsPinnedVolumePadShape) {
  PhMujocoProvider provider;
  expectPinnedVolumePadKeepsShape(provider);
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltKeepsPinnedVolumePadShape) {
  PhJoltProvider provider;
  expectPinnedVolumePadKeepsShape(provider);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletKeepsPinnedVolumePadShape) {
  PhBulletProvider provider;
  expectPinnedVolumePadKeepsShape(provider);
}
#endif

TEST(PhantomMujocoImportTest, MujocoSupportsStrainGripperPayload) {
  PhMujocoProvider provider;
  expectStrainGripperSupportsPayload(provider);
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltSupportsStrainGripperPayload) {
  PhJoltProvider provider;
  expectStrainGripperSupportsPayload(provider);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletSupportsStrainGripperPayload) {
  PhBulletProvider provider;
  expectStrainGripperSupportsPayload(provider);
}
#endif

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltKeepsImportedFlagPinnedAndAppliesWind) {
  PhJoltProvider provider;
  const auto snapshot = makeImportedFlagSnapshot();
  PhPhysicsWriteBack windy;
  expectImportedFlagFlaps(provider, 0.001f, &windy);
  ASSERT_EQ(windy.deformables.size(), 1u);
  EXPECT_LT(flagSpanRatio(snapshot, windy), 0.95f);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletKeepsImportedFlagPinnedAndAppliesWind) {
  PhBulletProvider provider;
  expectImportedFlagFlaps(provider, 0.001f);
}
#endif

TEST(PhantomMujocoImportTest, ImportsMocapJellyInsideOrientedWalls) {
  TempMjcfDirectory source;
  const std::string path = writeJellyTestScene(source);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_dim[0], 3);
  EXPECT_EQ(native->flex_vertnum[0], 512);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  EXPECT_EQ(snapshot.deformables[0].vertices.size(), 512u);
  EXPECT_EQ(snapshot.deformables[0].dimension, 3);
  EXPECT_NEAR(snapshot.deformables[0].mass, 5.0f, 1.0e-5f);
  EXPECT_NEAR(snapshot.deformables[0].young, 5.0e4f, 1.0f);
  EXPECT_NEAR(snapshot.deformables[0].edgeDamping, 1.0f, 1.0e-6f);

  const PhPhysicsBodyDesc *mocap = nullptr;
  for (const auto &body : snapshot.bodies)
    if (body.motion == PhPhysicsBodyMotion::Kinematic) {
      ASSERT_EQ(mocap, nullptr);
      mocap = &body;
    }
  ASSERT_NE(mocap, nullptr);

  auto *ground = findDescendant(root, "ground");
  ASSERT_NE(ground, nullptr);
  auto *groundRenderer = ground->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(groundRenderer, nullptr);
  ASSERT_EQ(groundRenderer->getMaterials().size(), 1u);
  auto *groundMaterial = dynamic_cast<PhPbrMaterial3dResource *>(
      groundRenderer->getMaterials()[0].get());
  ASSERT_NE(groundMaterial, nullptr);
  ASSERT_TRUE(groundMaterial->getBaseColorMap().isValid());
  EXPECT_TRUE(groundMaterial->getUvScale().isApprox({500.0f, 500.0f}));

  const std::array<std::pair<const char *, PhVector3f>, 4> wallNormals{{
      {"+x", {1.0f, 0.0f, 0.0f}},
      {"-x", {-1.0f, 0.0f, 0.0f}},
      {"+y", {0.0f, 0.0f, -1.0f}},
      {"-y", {0.0f, 0.0f, 1.0f}},
  }};
  for (const auto &[name, expected] : wallNormals) {
    auto *wall = findDescendant(root, name);
    ASSERT_NE(wall, nullptr);
    const PhTransformf transform(wall->getWorldMatrix());
    EXPECT_TRUE((transform.rotation() * PhVector3f(0.0f, 1.0f, 0.0f))
                    .isApprox(expected, 1.0e-5f))
        << name;
  }

  PhMujocoProvider provider;
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    physics->step(1.0 / 60.0);
  PhPhysicsWriteBack writeBack;
  physics->writeBack(writeBack);
  const auto *jelly =
      findDeformable(writeBack, snapshot.deformables[0].deformableId);
  ASSERT_NE(jelly, nullptr);
  PhVector3f minimum{std::numeric_limits<float>::max(),
                     std::numeric_limits<float>::max(),
                     std::numeric_limits<float>::max()};
  PhVector3f maximum{std::numeric_limits<float>::lowest(),
                     std::numeric_limits<float>::lowest(),
                     std::numeric_limits<float>::lowest()};
  for (const auto &vertex : jelly->worldVertices)
    for (int axis = 0; axis < 3; ++axis) {
      ASSERT_TRUE(std::isfinite(vertex[axis]));
      minimum[axis] = std::min(minimum[axis], vertex[axis]);
      maximum[axis] = std::max(maximum[axis], vertex[axis]);
    }
  EXPECT_GT(minimum.x(), -0.51f);
  EXPECT_LT(maximum.x(), 0.51f);
  EXPECT_GT(minimum.z(), -0.51f);
  EXPECT_LT(maximum.z(), 0.51f);
  EXPECT_GT(minimum.y(), -0.05f);

  auto moved = snapshot;
  auto movedMocap = std::find_if(
      moved.bodies.begin(), moved.bodies.end(),
      [&](const auto &body) { return body.bodyId == mocap->bodyId; });
  ASSERT_NE(movedMocap, moved.bodies.end());
  const PhVector3f target =
      movedMocap->worldTransform.position() + PhVector3f(0.1f, 0.0f, 0.0f);
  movedMocap->worldTransform.setPosition(target);
  physics->syncFromScene(moved);
  physics->step(0.001);
  writeBack = {};
  physics->writeBack(writeBack);
  const auto *movedBody = findBody(writeBack, mocap->bodyId);
  ASSERT_NE(movedBody, nullptr);
  EXPECT_TRUE(movedBody->worldTransform.position().isApprox(target, 1.0e-4f));
}

template <typename Provider>
void expectImportedJellySettlesOnFloor(Provider &provider,
                                       float maximumAllowedSpan) {
  TempMjcfDirectory source;
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(writeJellyTestScene(source)));
  const auto snapshot = scene.buildPhysicsSnapshot();
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);

  physics->rebuild(snapshot);
  for (int i = 0; i < 120; ++i)
    physics->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  physics->writeBack(writeBack);
  ASSERT_EQ(writeBack.deformables.size(), 1u);
  ASSERT_EQ(writeBack.deformables[0].worldVertices.size(), 512u);
  PhVector3f minimum = writeBack.deformables[0].worldVertices.front();
  PhVector3f maximum = minimum;
  for (const auto &vertex : writeBack.deformables[0].worldVertices) {
    for (int axis = 0; axis < 3; ++axis) {
      ASSERT_TRUE(std::isfinite(vertex[axis]));
      minimum[axis] = std::min(minimum[axis], vertex[axis]);
      maximum[axis] = std::max(maximum[axis], vertex[axis]);
    }
  }
  EXPECT_GE(minimum.x(), -0.501f);
  EXPECT_LE(maximum.x(), 0.501f);
  EXPECT_GE(minimum.z(), -0.501f);
  EXPECT_LE(maximum.z(), 0.501f);
  EXPECT_GE(minimum.y(), -0.001f);
  EXPECT_LT(minimum.y(), 0.012f);
  for (int axis = 0; axis < 3; ++axis)
    EXPECT_LT(maximum[axis] - minimum[axis], maximumAllowedSpan);
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltKeepsImportedJellyFirmAndInsideWalls) {
  PhJoltProvider provider;
  expectImportedJellySettlesOnFloor(provider, 0.75f);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletSettlesImportedJellyOnTheFloor) {
  PhBulletProvider provider;
  expectImportedJellySettlesOnFloor(provider, 0.68f);
}
#endif

TEST(PhantomMujocoImportTest, ImportsDiscFlexPancakeWithAuthoredMaterial) {
  TempMjcfDirectory source;
  const std::string path = writePancakeTestScene(source);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_dim[0], 2);
  EXPECT_EQ(native->flex_vertnum[0], 81);
  EXPECT_EQ(native->flex_edgenum[0], 208);
  EXPECT_EQ(native->flex_elemnum[0], 128);
  EXPECT_EQ(native->flex_edgeequality[0], 1);
  EXPECT_NEAR(native->flex_edgedamping[0], 10.0, 1.0e-8);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  const auto &plate = snapshot.deformables[0];
  EXPECT_EQ(plate.dimension, 2);
  EXPECT_EQ(plate.dof, PhPhysicsDeformableDof::Vertex);
  EXPECT_EQ(plate.vertices.size(), 81u);
  EXPECT_EQ(plate.elements.size(), 384u);
  EXPECT_NEAR(plate.mass, 0.5f, 1.0e-6f);
  EXPECT_NEAR(plate.radius, 0.01f, 1.0e-6f);
  EXPECT_EQ(plate.equality, PhPhysicsDeformableEquality::Edge);
  EXPECT_NEAR(plate.edgeDamping, 10.0f, 1.0e-6f);
  EXPECT_NEAR(plate.young, 3.0e5f, 1.0f);
  EXPECT_NEAR(plate.poisson, 0.0f, 1.0e-6f);
  EXPECT_NEAR(plate.thickness, 0.008f, 1.0e-6f);
  EXPECT_EQ(plate.elastic2d, PhPhysicsDeformableElastic2d::Bend);

  auto *ground = findDescendant(root, "ground");
  ASSERT_NE(ground, nullptr);
  auto *renderer = ground->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  ASSERT_EQ(renderer->getMaterials().size(), 1u);
  auto *material = dynamic_cast<PhPbrMaterial3dResource *>(
      renderer->getMaterials()[0].get());
  ASSERT_NE(material, nullptr);
  ASSERT_TRUE(material->getBaseColorMap().isValid());
  EXPECT_TRUE(material->getUvScale().isApprox({500.0f, 500.0f}));

  auto *groundCollider = ground->getComponent<PhColliderComponent3d>();
  ASSERT_NE(groundCollider, nullptr);
  const auto collider =
      std::ranges::find_if(snapshot.colliders, [&](const auto &value) {
        return value.colliderId == groundCollider->getId();
      });
  ASSERT_NE(collider, snapshot.colliders.end());
  const auto physicsMaterial =
      std::ranges::find_if(snapshot.materials, [&](const auto &value) {
        return value.materialId == collider->materialId;
      });
  ASSERT_NE(physicsMaterial, snapshot.materials.end());
  EXPECT_FLOAT_EQ(physicsMaterial->friction, 1.0f);
  EXPECT_EQ(physicsMaterial->contactDimensions, 1)
      << "condim=1 exposes only the normal contact dimension";
}

struct DeformableBounds {
  PhVector3f minimum;
  PhVector3f maximum;
  PhVector3f center;
};

DeformableBounds
deformableBounds(const PhPhysicsDeformableWriteBack &deformable) {
  DeformableBounds bounds{{std::numeric_limits<float>::max(),
                           std::numeric_limits<float>::max(),
                           std::numeric_limits<float>::max()},
                          {std::numeric_limits<float>::lowest(),
                           std::numeric_limits<float>::lowest(),
                           std::numeric_limits<float>::lowest()},
                          PhVector3f::Zero()};
  for (const auto &vertex : deformable.worldVertices) {
    for (int axis = 0; axis < 3; ++axis) {
      bounds.minimum[axis] = std::min(bounds.minimum[axis], vertex[axis]);
      bounds.maximum[axis] = std::max(bounds.maximum[axis], vertex[axis]);
    }
    bounds.center += vertex;
  }
  bounds.center /= static_cast<float>(deformable.worldVertices.size());
  return bounds;
}

template <class Provider>
void expectImportedTrampolineSupportsBall(Provider &provider,
                                          bool compareNative = false) {
  TempMjcfDirectory source;
  const std::string path = writeTrampolineTestScene(source);
  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_dim[0], 2);
  EXPECT_EQ(native->flex_vertnum[0], 256);
  EXPECT_EQ(native->flex_edgeequality[0], 0);
  EXPECT_NEAR(native->flex_edgedamping[0], 10.0, 1.0e-8);
  std::unique_ptr<mjData, decltype(&mj_deleteData)> nativeData(
      mj_makeData(native.get()), &mj_deleteData);
  ASSERT_NE(nativeData, nullptr);
  const int nativeBall = mj_name2id(native.get(), mjOBJ_BODY, "ball");
  ASSERT_GT(nativeBall, 0);
  float nativeMinimumBallY = std::numeric_limits<float>::max();
  for (int step = 0; step < 2000; ++step) {
    mj_step(native.get(), nativeData.get());
    if (step % 5 != 4)
      continue;
    const float ballZ =
        static_cast<float>(nativeData->xpos[3 * nativeBall + 2]);
    nativeMinimumBallY = std::min(nativeMinimumBallY, ballZ);
  }
  EXPECT_GT(nativeMinimumBallY, 0.15f);
  EXPECT_LT(nativeMinimumBallY, 0.4f);

  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  const auto &plate = snapshot.deformables[0];
  EXPECT_EQ(plate.dimension, 2);
  EXPECT_EQ(plate.dof, PhPhysicsDeformableDof::Vertex);
  EXPECT_EQ(plate.vertices.size(), 256u);
  EXPECT_EQ(plate.elements.size(), 1350u);
  EXPECT_EQ(plate.equality, PhPhysicsDeformableEquality::None);
  EXPECT_EQ(plate.elastic2d, PhPhysicsDeformableElastic2d::Stretch);
  EXPECT_NEAR(plate.edgeDamping, 10.0f, 1.0e-6f);
  EXPECT_NEAR(plate.young, 3.0e5f, 1.0f);
  EXPECT_NEAR(plate.thickness, 0.01f, 1.0e-6f);
  EXPECT_EQ(plate.fixedVertices, std::vector<uint32_t>({0, 15, 240, 255}));

  const PhPhysicsBodyDesc *ball = nullptr;
  for (const auto &body : snapshot.bodies) {
    if (body.motion != PhPhysicsBodyMotion::Dynamic)
      continue;
    ASSERT_EQ(ball, nullptr);
    ball = &body;
  }
  ASSERT_NE(ball, nullptr);

  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  PhPhysicsWriteBack initial;
  physics->writeBack(initial);
  const auto *initialPlate = findDeformable(initial, plate.deformableId);
  ASSERT_NE(initialPlate, nullptr);
  ASSERT_EQ(initialPlate->worldVertices.size(), 256u);

  float minimumBallY = std::numeric_limits<float>::max();
  float minimumPlateY = std::numeric_limits<float>::max();
  for (int step = 0; step < 2000; ++step) {
    physics->step(0.001);
    if (step % 5 != 4)
      continue;
    PhPhysicsWriteBack sample;
    physics->writeBack(sample);
    const auto *ballState = findBody(sample, ball->bodyId);
    const auto *plateState = findDeformable(sample, plate.deformableId);
    ASSERT_NE(ballState, nullptr);
    ASSERT_NE(plateState, nullptr);
    const float ballY = ballState->worldTransform.position().y();
    minimumBallY = std::min(minimumBallY, ballY);
    for (const auto &vertex : plateState->worldVertices)
      minimumPlateY = std::min(minimumPlateY, vertex.y());
  }

  PhPhysicsWriteBack final;
  physics->writeBack(final);
  const auto *finalPlate = findDeformable(final, plate.deformableId);
  ASSERT_NE(finalPlate, nullptr);
  ASSERT_EQ(finalPlate->worldVertices.size(), 256u);
  EXPECT_GT(minimumBallY, 0.15f);
  EXPECT_LT(minimumBallY, 1.15f);
  if (compareNative)
    EXPECT_NEAR(minimumBallY, nativeMinimumBallY, 0.03f);
  EXPECT_LT(minimumPlateY, 0.98f);
  for (uint32_t vertex : plate.fixedVertices) {
    ASSERT_LT(vertex, finalPlate->worldVertices.size());
    EXPECT_LT((finalPlate->worldVertices[vertex] -
               initialPlate->worldVertices[vertex])
                  .norm(),
              0.005f);
  }
}

TEST(PhantomMujocoImportTest, MujocoSimulatesImportedTrampoline) {
  PhMujocoProvider provider;
  expectImportedTrampolineSupportsBall(provider, true);
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltSimulatesImportedTrampoline) {
  PhJoltProvider provider;
  expectImportedTrampolineSupportsBall(provider);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletSimulatesImportedTrampoline) {
  PhBulletProvider provider;
  expectImportedTrampolineSupportsBall(provider);
}
#endif

template <class Provider>
void expectImportedPancakeFallsAndSettles(Provider &provider) {
  TempMjcfDirectory source;
  PhScene3d scene;
  scene.getRootNode()->addChild(
      importMujocoScene(writePancakeTestScene(source)));
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);

  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  PhPhysicsWriteBack initial;
  physics->writeBack(initial);
  ASSERT_EQ(initial.deformables.size(), 1u);
  ASSERT_EQ(initial.deformables[0].worldVertices.size(), 81u);
  const DeformableBounds initialBounds =
      deformableBounds(initial.deformables[0]);

  for (int i = 0; i < 12; ++i)
    physics->step(1.0 / 60.0);
  PhPhysicsWriteBack falling;
  physics->writeBack(falling);
  ASSERT_EQ(falling.deformables.size(), 1u);
  const DeformableBounds fallingBounds =
      deformableBounds(falling.deformables[0]);
  constexpr float elapsed = 0.2f;
  const float expectedFallingY =
      initialBounds.center.y() +
      0.5f * snapshot.world.gravity.y() * elapsed * elapsed;
  EXPECT_NEAR(fallingBounds.center.y(), expectedFallingY, 0.025f)
      << "edge damping must not damp the plate's center-of-mass motion";
  EXPECT_LT((fallingBounds.center - initialBounds.center)
                .cwiseProduct({1.0f, 0.0f, 1.0f})
                .norm(),
            0.005f);

  for (int i = 12; i < 120; ++i)
    physics->step(1.0 / 60.0);
  PhPhysicsWriteBack settled;
  physics->writeBack(settled);
  ASSERT_EQ(settled.deformables.size(), 1u);
  ASSERT_EQ(settled.deformables[0].worldVertices.size(), 81u)
      << "backends must retain the source MuJoCo topology";
  const DeformableBounds bounds = deformableBounds(settled.deformables[0]);
  const PhVector3f span = bounds.maximum - bounds.minimum;
  for (const auto &vertex : settled.deformables[0].worldVertices)
    for (int axis = 0; axis < 3; ++axis)
      EXPECT_TRUE(std::isfinite(vertex[axis]));
  EXPECT_GE(bounds.minimum.y(), -0.005f);
  EXPECT_LT(bounds.minimum.y(), 0.03f);
  EXPECT_GT(span.x(), 0.27f);
  EXPECT_LT(span.x(), 0.38f);
  EXPECT_GT(span.z(), 0.27f);
  EXPECT_LT(span.z(), 0.38f);
  EXPECT_LT(span.y(), 0.08f);
  EXPECT_LT(std::hypot(bounds.center.x(), bounds.center.z()), 0.03f);
}

TEST(PhantomMujocoImportTest, MujocoDropsImportedPancake) {
  PhMujocoProvider provider;
  expectImportedPancakeFallsAndSettles(provider);
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltDropsImportedPancake) {
  PhJoltProvider provider;
  expectImportedPancakeFallsAndSettles(provider);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletDropsImportedPancake) {
  PhBulletProvider provider;
  expectImportedPancakeFallsAndSettles(provider);
}
#endif

TEST(PhantomMujocoImportTest, ImportsOfficialPlateAndMocapCapsule) {
  TempMjcfDirectory source;
  const std::string path = writePlateTestScene(source);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_dim[0], 2);
  EXPECT_EQ(native->flex_vertnum[0], 256);
  EXPECT_EQ(native->flex_edgenum[0], 705);
  EXPECT_EQ(native->flex_elemnum[0], 450);
  EXPECT_EQ(native->flex_edgeequality[0], 1);
  EXPECT_NEAR(native->flex_edgedamping[0], 0.001, 1.0e-9);
  EXPECT_EQ(native->nmocap, 1);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  const auto &plate = snapshot.deformables[0];
  EXPECT_EQ(plate.dimension, 2);
  EXPECT_EQ(plate.dof, PhPhysicsDeformableDof::Vertex);
  EXPECT_EQ(plate.vertices.size(), 256u);
  EXPECT_EQ(plate.elements.size(), 1350u);
  EXPECT_NEAR(plate.mass, 100.0f, 1.0e-5f);
  EXPECT_NEAR(plate.radius, 0.001f, 1.0e-7f);
  EXPECT_EQ(plate.equality, PhPhysicsDeformableEquality::Edge);
  EXPECT_NEAR(plate.edgeDamping, 0.001f, 1.0e-7f);
  EXPECT_NEAR(plate.young, 3.0e7f, 1.0f);
  EXPECT_NEAR(plate.poisson, 0.0f, 1.0e-6f);
  EXPECT_NEAR(plate.thickness, 0.01f, 1.0e-6f);
  EXPECT_EQ(plate.elastic2d, PhPhysicsDeformableElastic2d::Bend);

  const auto mocap =
      std::ranges::find_if(snapshot.bodies, [](const auto &body) {
        return body.motion == PhPhysicsBodyMotion::Kinematic;
      });
  ASSERT_NE(mocap, snapshot.bodies.end());
  const auto capsuleCollider =
      std::ranges::find_if(snapshot.colliders, [&](const auto &collider) {
        return collider.bodyId == mocap->bodyId;
      });
  ASSERT_NE(capsuleCollider, snapshot.colliders.end());
  const auto capsuleMaterial =
      std::ranges::find_if(snapshot.materials, [&](const auto &material) {
        return material.materialId == capsuleCollider->materialId;
      });
  ASSERT_NE(capsuleMaterial, snapshot.materials.end());
  EXPECT_NEAR(plate.friction.x(), 1.0f, 1.0e-6f);
  EXPECT_NEAR(capsuleMaterial->friction, 1.0f, 1.0e-6f);
  const auto capsule =
      std::ranges::find_if(snapshot.shapes, [&](const auto &shape) {
        return shape.shapeId == capsuleCollider->shapeId;
      });
  ASSERT_NE(capsule, snapshot.shapes.end());
  EXPECT_EQ(capsule->type, PhCollisionShapeType::Capsule);
  EXPECT_NEAR(capsule->radius, 0.1f, 1.0e-6f);
  EXPECT_NEAR(capsule->height, 0.4f, 1.0e-6f);

  auto *ground = findDescendant(root, "ground");
  ASSERT_NE(ground, nullptr);
  auto *renderer = ground->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  ASSERT_EQ(renderer->getMaterials().size(), 1u);
  auto *material = dynamic_cast<PhPbrMaterial3dResource *>(
      renderer->getMaterials()[0].get());
  ASSERT_NE(material, nullptr);
  ASSERT_TRUE(material->getBaseColorMap().isValid());
  EXPECT_TRUE(material->getUvScale().isApprox({500.0f, 500.0f}));
}

template <class Provider>
void expectImportedPlateDrapesOverMocapCapsule(Provider &provider) {
  TempMjcfDirectory source;
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(writePlateTestScene(source)));
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);

  const auto mocap =
      std::ranges::find_if(snapshot.bodies, [](const auto &body) {
        return body.motion == PhPhysicsBodyMotion::Kinematic;
      });
  ASSERT_NE(mocap, snapshot.bodies.end());
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);

  PhPhysicsWriteBack initial;
  physics->writeBack(initial);
  ASSERT_EQ(initial.deformables.size(), 1u);
  ASSERT_EQ(initial.deformables[0].worldVertices.size(), 256u);
  const DeformableBounds initialBounds =
      deformableBounds(initial.deformables[0]);

  for (int i = 0; i < 12; ++i)
    physics->step(1.0 / 60.0);
  PhPhysicsWriteBack falling;
  physics->writeBack(falling);
  ASSERT_EQ(falling.deformables.size(), 1u);
  const DeformableBounds fallingBounds =
      deformableBounds(falling.deformables[0]);
  constexpr float elapsed = 0.2f;
  const float expectedFallingY =
      initialBounds.center.y() +
      0.5f * snapshot.world.gravity.y() * elapsed * elapsed;
  EXPECT_NEAR(fallingBounds.center.y(), expectedFallingY, 0.025f)
      << "internal damping must not slow the plate's center-of-mass fall";

  for (int i = 12; i < 120; ++i)
    physics->step(1.0 / 60.0);
  PhPhysicsWriteBack settled;
  physics->writeBack(settled);
  ASSERT_EQ(settled.deformables.size(), 1u);
  ASSERT_EQ(settled.deformables[0].worldVertices.size(), 256u)
      << "backends must retain the source MuJoCo topology";
  const DeformableBounds bounds = deformableBounds(settled.deformables[0]);
  const PhVector3f span = bounds.maximum - bounds.minimum;
  for (const auto &vertex : settled.deformables[0].worldVertices)
    for (int axis = 0; axis < 3; ++axis)
      EXPECT_TRUE(std::isfinite(vertex[axis]));
  EXPECT_GE(bounds.minimum.y(), -0.01f);
  EXPECT_LT(bounds.minimum.y(), 0.03f);
  EXPECT_GT(bounds.maximum.y(), 0.12f)
      << "the plate should remain draped over the capsule";
  EXPECT_LT(bounds.maximum.y(), 0.3f);
  EXPECT_GT(span.x(), 0.68f);
  EXPECT_LT(span.x(), 0.85f);
  EXPECT_GT(span.z(), 0.68f);
  EXPECT_LT(span.z(), 0.85f);
  EXPECT_LT(std::hypot(bounds.center.x(), bounds.center.z()), 0.12f);

  auto moved = snapshot;
  const auto movedMocap =
      std::ranges::find_if(moved.bodies, [&](const auto &body) {
        return body.bodyId == mocap->bodyId;
      });
  ASSERT_NE(movedMocap, moved.bodies.end());
  const PhVector3f target =
      movedMocap->worldTransform.position() + PhVector3f(0.1f, 0.0f, 0.0f);
  movedMocap->worldTransform.setPosition(target);
  physics->syncFromScene(moved);
  physics->step(1.0 / 60.0);
  PhPhysicsWriteBack movedWriteBack;
  physics->writeBack(movedWriteBack);
  const auto *movedBody = findBody(movedWriteBack, mocap->bodyId);
  ASSERT_NE(movedBody, nullptr);
  EXPECT_TRUE(movedBody->worldTransform.position().isApprox(target, 1.0e-4f));
}

TEST(PhantomMujocoImportTest, MujocoDrapesImportedPlateOverMocapCapsule) {
  PhMujocoProvider provider;
  expectImportedPlateDrapesOverMocapCapsule(provider);
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltDrapesImportedPlateOverMocapCapsule) {
  PhJoltProvider provider;
  expectImportedPlateDrapesOverMocapCapsule(provider);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletDrapesImportedPlateOverMocapCapsule) {
  PhBulletProvider provider;
  expectImportedPlateDrapesOverMocapCapsule(provider);
}
#endif

TEST(PhantomMujocoImportTest, ImportsOfficialPinchGripperAndCloth) {
  TempMjcfDirectory source;
  const std::string path = writePinchTestScene(source);
  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_dim[0], 2);
  EXPECT_EQ(native->flex_vertnum[0], 81);
  EXPECT_EQ(native->flex_edgenum[0], 208);
  EXPECT_EQ(native->flex_elemnum[0], 128);
  EXPECT_EQ(native->flex_edgeequality[0], 1);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  EXPECT_EQ(snapshot.deformables[0].vertices.size(), 81u);
  EXPECT_EQ(snapshot.deformables[0].elements.size(), 384u);
  EXPECT_EQ(snapshot.deformables[0].dimension, 2);
  EXPECT_EQ(snapshot.deformables[0].equality,
            PhPhysicsDeformableEquality::Edge);
  EXPECT_EQ(snapshot.bodies.size(), 4u)
      << "generated Flex vertex bodies must not enter the portable scene";
  EXPECT_EQ(snapshot.joints.size(), 3u);
  EXPECT_EQ(snapshot.jointCouplings.size(), 1u);
  ASSERT_EQ(snapshot.tendons.size(), 1u);
  EXPECT_EQ(snapshot.tendons[0].jointTerms.size(), 2u);
  ASSERT_EQ(snapshot.actuators.size(), 2u);
  EXPECT_EQ(std::ranges::count_if(snapshot.actuators,
                                  [](const auto &actuator) {
                                    return actuator.target ==
                                           PhPhysicsActuatorTarget::Joint;
                                  }),
            1);
  EXPECT_EQ(std::ranges::count_if(snapshot.actuators,
                                  [](const auto &actuator) {
                                    return actuator.target ==
                                           PhPhysicsActuatorTarget::Tendon;
                                  }),
            1);

  auto *ground = findDescendant(root, "ground");
  ASSERT_NE(ground, nullptr);
  auto *renderer = ground->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  ASSERT_EQ(renderer->getMaterials().size(), 1u);
  auto *material = dynamic_cast<PhPbrMaterial3dResource *>(
      renderer->getMaterials()[0].get());
  ASSERT_NE(material, nullptr);
  ASSERT_TRUE(material->getBaseColorMap().isValid());
  EXPECT_TRUE(material->getUvScale().isApprox({500.0f, 500.0f}));
}

template <class Provider>
void expectImportedPinchSimulates(Provider &provider, bool expectLiftedStrip) {
  TempMjcfDirectory source;
  PhScene3d scene;
  auto *root = importMujocoScene(writePinchTestScene(source));
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *gripperNode = findDescendant(root, "gripper");
  auto *leftNode = findDescendant(root, "left_finger");
  auto *rightNode = findDescendant(root, "right_finger");
  ASSERT_NE(gripperNode, nullptr);
  ASSERT_NE(leftNode, nullptr);
  ASSERT_NE(rightNode, nullptr);
  auto *gripper = gripperNode->getComponent<PhRigidBodyComponent3d>();
  auto *left = leftNode->getComponent<PhRigidBodyComponent3d>();
  auto *right = rightNode->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(gripper, nullptr);
  ASSERT_NE(left, nullptr);
  ASSERT_NE(right, nullptr);

  auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  ASSERT_EQ(snapshot.actuators.size(), 2u);
  const auto setControls = [](PhPhysicsSceneSnapshot &value, float lift,
                              float grasp) {
    for (auto &actuator : value.actuators)
      actuator.control =
          actuator.target == PhPhysicsActuatorTarget::Tendon ? grasp : lift;
  };
  setControls(snapshot, -0.25f, 0.0f);
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  for (int i = 0; i < 120; ++i)
    physics->step(1.0 / 60.0);

  PhPhysicsWriteBack lowered;
  physics->writeBack(lowered);
  const auto *loweredGripper = findBody(lowered, gripper->getId());
  ASSERT_NE(loweredGripper, nullptr);
  EXPECT_GT(loweredGripper->worldTransform.position().y(), 0.1f);
  EXPECT_LT(loweredGripper->worldTransform.position().y(), 0.35f);

  setControls(snapshot, -0.25f, 0.12f);
  physics->syncFromScene(snapshot);
  for (int i = 0; i < 120; ++i)
    physics->step(1.0 / 60.0);
  PhPhysicsWriteBack closed;
  physics->writeBack(closed);
  const auto *closedLeft = findBody(closed, left->getId());
  const auto *closedRight = findBody(closed, right->getId());
  ASSERT_NE(closedLeft, nullptr);
  ASSERT_NE(closedRight, nullptr);
  const float closedSeparation = closedRight->worldTransform.position().x() -
                                 closedLeft->worldTransform.position().x();
  EXPECT_GT(closedSeparation, 0.03f);
  EXPECT_LT(closedSeparation, 0.16f);
  EXPECT_NEAR(closedRight->worldTransform.position().x(),
              -closedLeft->worldTransform.position().x(), 0.02f);
  scene.applyPhysicsWriteBack(closed);
  EXPECT_TRUE(PhTransformf(leftNode->getWorldMatrix())
                  .position()
                  .isApprox(closedLeft->worldTransform.position(), 1.0e-4f));
  EXPECT_TRUE(PhTransformf(rightNode->getWorldMatrix())
                  .position()
                  .isApprox(closedRight->worldTransform.position(), 1.0e-4f));
  const auto *closedCloth =
      findDeformable(closed, snapshot.deformables[0].deformableId);
  ASSERT_NE(closedCloth, nullptr);
  ASSERT_EQ(closedCloth->worldVertices.size(), 81u);
  const DeformableBounds closedBounds = deformableBounds(*closedCloth);
  EXPECT_LT(closedBounds.maximum.y(), 0.15f)
      << "the closing fingers must not launch the cloth";

  setControls(snapshot, 0.15f, 0.12f);
  physics->syncFromScene(snapshot);
  for (int i = 0; i < 180; ++i)
    physics->step(1.0 / 60.0);
  PhPhysicsWriteBack lifted;
  physics->writeBack(lifted);
  const auto *liftedGripper = findBody(lifted, gripper->getId());
  const auto *liftedCloth =
      findDeformable(lifted, snapshot.deformables[0].deformableId);
  ASSERT_NE(liftedGripper, nullptr);
  ASSERT_NE(liftedCloth, nullptr);
  ASSERT_EQ(liftedCloth->worldVertices.size(), 81u);
  EXPECT_GT(liftedGripper->worldTransform.position().y(),
            loweredGripper->worldTransform.position().y() + 0.15f);
  const DeformableBounds liftedBounds = deformableBounds(*liftedCloth);
  for (const auto &vertex : liftedCloth->worldVertices)
    for (int axis = 0; axis < 3; ++axis)
      EXPECT_TRUE(std::isfinite(vertex[axis]));
  EXPECT_GE(liftedBounds.minimum.y(), -0.01f);
  EXPECT_LT(liftedBounds.maximum.y(), 0.15f);
  if (expectLiftedStrip)
    EXPECT_GT(liftedBounds.maximum.y(), closedBounds.maximum.y() + 0.005f)
        << "the native pinched strip should follow the lifting fingers";
  EXPECT_LT(liftedBounds.center.y(), 0.1f)
      << "the ungripped cloth should remain near the floor";
}

TEST(PhantomMujocoImportTest, MujocoPinchesImportedCloth) {
  PhMujocoProvider provider;
  expectImportedPinchSimulates(provider, true);
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltPinchesImportedCloth) {
  PhJoltProvider provider;
  expectImportedPinchSimulates(provider, false);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletPinchesImportedCloth) {
  PhBulletProvider provider;
  expectImportedPinchSimulates(provider, false);
}
#endif

TEST(PhantomMujocoImportTest, WeldedMannequinImportsAsOneCompoundBody) {
  TempMjcfDirectory source;
  const std::string path = writeWeldedMannequinTestScene(source);
  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;

  float expectedMass = 0.0f;
  for (int body = 1; body < native->nbody; ++body)
    expectedMass += static_cast<float>(native->body_mass[body]);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.bodies.size(), 2u);

  const auto dynamic = std::find_if(
      snapshot.bodies.begin(), snapshot.bodies.end(), [](const auto &body) {
        return body.motion == PhPhysicsBodyMotion::Dynamic;
      });
  ASSERT_NE(dynamic, snapshot.bodies.end());
  EXPECT_NEAR(dynamic->mass, expectedMass, 1.0e-4f);
  for (int axis = 0; axis < 3; ++axis)
    EXPECT_GT(dynamic->inertiaDiagonal[axis], 0.0f);

  size_t compoundColliderCount = 0;
  for (const auto &collider : snapshot.colliders)
    if (collider.bodyId == dynamic->bodyId)
      ++compoundColliderCount;
  EXPECT_EQ(compoundColliderCount, static_cast<size_t>(native->ngeom - 1));

  auto *torso = findDescendant(root, "torso");
  auto *head = findDescendant(root, "head");
  auto *leg = findDescendant(root, "leg_left");
  ASSERT_NE(torso, nullptr);
  ASSERT_NE(head, nullptr);
  ASSERT_NE(leg, nullptr);
  EXPECT_NE(torso->getComponent<PhRigidBodyComponent3d>(), nullptr);
  EXPECT_EQ(head->getComponent<PhRigidBodyComponent3d>(), nullptr);
  EXPECT_EQ(leg->getComponent<PhRigidBodyComponent3d>(), nullptr);

  auto *headGeom = findDescendant(root, "head_geom");
  ASSERT_NE(headGeom, nullptr);
  auto *renderer = headGeom->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  ASSERT_EQ(renderer->getMaterials().size(), 1u);
  auto *material = dynamic_cast<PhPbrMaterial3dResource *>(
      renderer->getMaterials()[0].get());
  ASSERT_NE(material, nullptr);
  EXPECT_TRUE(material->getBaseColorMap().isValid());
}

TEST(PhantomMujocoImportTest, LoadsOfficialMannequinAsOneCompoundBody) {
  const std::string path = officialMujocoModelPath("flex/mannequin.xml");
  if (!std::filesystem::exists(path))
    GTEST_SKIP() << "official mannequin.xml not present";

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  float expectedMass = 0.0f;
  for (int body = 1; body < native->nbody; ++body)
    expectedMass += static_cast<float>(native->body_mass[body]);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.bodies.size(), 2u);

  const auto dynamic = std::find_if(
      snapshot.bodies.begin(), snapshot.bodies.end(), [](const auto &body) {
        return body.motion == PhPhysicsBodyMotion::Dynamic;
      });
  ASSERT_NE(dynamic, snapshot.bodies.end());
  EXPECT_NEAR(dynamic->mass, expectedMass, 1.0e-4f);
  EXPECT_EQ(std::count_if(snapshot.colliders.begin(), snapshot.colliders.end(),
                          [&](const auto &collider) {
                            return collider.bodyId == dynamic->bodyId;
                          }),
            20);
}

const std::string kOfficialPonchoPath =
    officialMujocoModelPath("flex/poncho.xml");
const std::string kOfficialHammockPath =
    officialMujocoModelPath("hammock/hammock.xml");
const std::string kOfficialHundredHumanoidsPath =
    officialMujocoModelPath("humanoid/100_humanoids.xml");

TEST(PhantomMujocoImportTest,
     ImportsOfficialHundredHumanoidsWithSharedResources) {
  if (!std::filesystem::exists(kOfficialHundredHumanoidsPath))
    GTEST_SKIP() << "official 100_humanoids.xml not present";

  PhMujocoContainer3dResource visuals;
  ASSERT_TRUE(visuals.loadSource(kOfficialHundredHumanoidsPath));
  std::unordered_set<const PhMesh3dResource *> uniqueMeshes;
  for (const auto &entry : visuals.getMeshes())
    uniqueMeshes.insert(entry.mesh.get());
  std::unordered_set<const PhMaterial3dResource *> uniqueMaterials;
  for (const auto &entry : visuals.getMaterials())
    uniqueMaterials.insert(entry.material.get());
  EXPECT_LE(visuals.getMeshCount(), 16u);
  EXPECT_EQ(uniqueMeshes.size(), visuals.getMeshCount());
  EXPECT_LE(visuals.getMaterialCount(), 4u);
  EXPECT_EQ(uniqueMaterials.size(), visuals.getMaterialCount());
  EXPECT_NE(visuals.getMesh(PhMujocoContainer3dResource::meshId(1900)),
            nullptr);
  EXPECT_NE(visuals.getMaterial(PhMujocoContainer3dResource::materialId(1900)),
            nullptr);

  PhScene3d scene;
  auto *root = importMujocoScene(kOfficialHundredHumanoidsPath, &visuals);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  EXPECT_EQ(snapshot.bodies.size(), 1301u);
  EXPECT_EQ(snapshot.colliders.size(), 1901u);
  EXPECT_EQ(snapshot.joints.size(), 2100u);
  EXPECT_LE(snapshot.shapes.size(), 16u);
  EXPECT_LE(snapshot.materials.size(), 4u);
  const auto *settings = dynamic_cast<const PhMujocoSettingsResource *>(
      snapshot.world.settings.get());
  ASSERT_NE(settings, nullptr);
  EXPECT_GE(settings->getMemoryMegabytes(), 95);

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

TEST(PhantomMujocoImportTest, ImportsOfficialAttachedHumanoidHammock) {
  if (!std::filesystem::exists(kOfficialHammockPath))
    GTEST_SKIP() << "official hammock.xml not present";

  PhScene3d scene;
  auto *root = importMujocoScene(kOfficialHammockPath);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *hammockNode = findDescendant(root, "hammock");
  ASSERT_NE(hammockNode, nullptr);
  auto *deformable = hammockNode->getComponent<PhDeformableComponent3d>();
  ASSERT_NE(deformable, nullptr);
  auto *renderer = hammockNode->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  ASSERT_FALSE(renderer->getMaterials().empty());
  auto *material = dynamic_cast<PhPbrMaterial3dResource *>(
      renderer->getMaterials()[0].get());
  ASSERT_NE(material, nullptr);
  EXPECT_TRUE(material->getBaseColorMap().isValid());
  auto *hammockTexture =
      dynamic_cast<PhImageTextureResource *>(material->getBaseColorMap().get());
  ASSERT_NE(hammockTexture, nullptr);
  ASSERT_NE(hammockTexture->getImage(), nullptr);
  EXPECT_TRUE(hammockTexture->getImage()->isValid());
  EXPECT_FALSE(deformable->getTextureCoordinates().empty());
  EXPECT_EQ(deformable->getElementTextureCoordinates().size(), 480u);
  PhVector2f minimumUv = deformable->getTextureCoordinates().front();
  PhVector2f maximumUv = minimumUv;
  for (const auto &uv : deformable->getTextureCoordinates()) {
    for (int axis = 0; axis < 2; ++axis) {
      minimumUv[axis] = std::min(minimumUv[axis], uv[axis]);
      maximumUv[axis] = std::max(maximumUv[axis], uv[axis]);
    }
  }
  EXPECT_GT((maximumUv - minimumUv).minCoeff(), 0.9f);

  auto *floorNode = findDescendant(root, "floor");
  ASSERT_NE(floorNode, nullptr);
  auto *floorRenderer = floorNode->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(floorRenderer, nullptr);
  ASSERT_FALSE(floorRenderer->getMaterials().empty());
  auto *floorMaterial = dynamic_cast<PhPbrMaterial3dResource *>(
      floorRenderer->getMaterials()[0].get());
  ASSERT_NE(floorMaterial, nullptr);
  auto *floorTexture = dynamic_cast<PhImageTextureResource *>(
      floorMaterial->getBaseColorMap().get());
  ASSERT_NE(floorTexture, nullptr);
  ASSERT_NE(floorTexture->getImage(), nullptr);
  EXPECT_TRUE(floorTexture->getImage()->isValid());
  EXPECT_TRUE(floorMaterial->getUvScale().isApprox({50.0f, 50.0f}));

  const auto hasMultipleColors = [](const PhImage &image) {
    std::set<uint32_t> colors;
    const int bytesPerPixel = image.bytesPerPixel();
    if (bytesPerPixel < 3)
      return false;
    for (size_t offset = 0; offset + 2 < image.totalBytes();
         offset += static_cast<size_t>(bytesPerPixel)) {
      const uint8_t *pixel = image.data() + offset;
      colors.insert((static_cast<uint32_t>(pixel[0]) << 16) |
                    (static_cast<uint32_t>(pixel[1]) << 8) | pixel[2]);
      if (colors.size() > 1)
        return true;
    }
    return false;
  };
  EXPECT_TRUE(hasMultipleColors(*hammockTexture->getImage()));
  EXPECT_TRUE(hasMultipleColors(*floorTexture->getImage()));

  auto *torsoNode = findDescendant(root, "humanoid_torso");
  ASSERT_NE(torsoNode, nullptr) << "<model>/<attach> humanoid was dropped";
  auto *torso = torsoNode->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(torso, nullptr);
  EXPECT_TRUE(PhTransformf(torsoNode->getWorldMatrix())
                  .position()
                  .isApprox({-0.4f, 0.718f, 0.2f}, 1.0e-4f))
      << "an attached model's private keyframe replaced its frame pose";

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  const auto &hammock = snapshot.deformables[0];
  EXPECT_EQ(hammock.dimension, 2);
  EXPECT_EQ(hammock.vertices.size(), 99u);
  EXPECT_EQ(hammock.elements.size(), 480u);
  EXPECT_EQ(hammock.fixedVertices, std::vector<uint32_t>({0, 8, 90, 98}));
  EXPECT_EQ(hammock.equality, PhPhysicsDeformableEquality::Edge);
  EXPECT_NEAR(hammock.edgeSolref[0], 0.002f, 1.0e-6f);
  EXPECT_NEAR(hammock.edgeSolref[1], 5.0f, 1.0e-6f);
  EXPECT_NEAR(hammock.radius, 0.04f, 1.0e-6f);
  EXPECT_EQ(snapshot.bodies.size(), 14u);
  EXPECT_EQ(snapshot.joints.size(), 21u);
  EXPECT_EQ(snapshot.tendons.size(), 2u);
  EXPECT_EQ(snapshot.actuators.size(), 21u);
}

template <typename Provider>
void expectOfficialHammockSupportsHumanoid(Provider &provider) {
  SCOPED_TRACE(provider.name());
  PhScene3d scene;
  auto *root = importMujocoScene(kOfficialHammockPath);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *torsoNode = findDescendant(root, "humanoid_torso");
  ASSERT_NE(torsoNode, nullptr);
  auto *torso = torsoNode->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(torso, nullptr);

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  const auto &hammock = snapshot.deformables[0];
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  for (int i = 0; i < 180; ++i)
    physics->step(1.0 / 60.0);

  PhPhysicsWriteBack settled;
  physics->writeBack(settled);
  const auto *cloth = findDeformable(settled, hammock.deformableId);
  ASSERT_NE(cloth, nullptr);
  ASSERT_EQ(cloth->worldVertices.size(), 99u);
  for (const auto &vertex : cloth->worldVertices) {
    for (int axis = 0; axis < 3; ++axis)
      EXPECT_TRUE(std::isfinite(vertex[axis]));
    EXPECT_LT(vertex.norm(), 10.0f);
  }
  for (uint32_t vertex : hammock.fixedVertices) {
    ASSERT_LT(vertex, cloth->worldVertices.size());
    EXPECT_LT((cloth->worldVertices[vertex] - hammock.vertices[vertex]).norm(),
              0.02f);
  }
  const DeformableBounds bounds = deformableBounds(*cloth);
  const auto &centerVertex = cloth->worldVertices[49];
  EXPECT_GT(bounds.minimum.y(), -0.95f);
  EXPECT_LT(bounds.maximum.y(), 0.15f);
  EXPECT_GT(centerVertex.y(), -0.8f);
  EXPECT_LT(centerVertex.y(), -0.15f);
  EXPECT_GT(bounds.maximum.x() - bounds.minimum.x(), 1.5f);
  EXPECT_GT(bounds.maximum.z() - bounds.minimum.z(), 1.2f);
  float maximumEdgeStretch = 1.0f;
  for (size_t element = 0; element + 2 < hammock.elements.size();
       element += 3) {
    for (int edge = 0; edge < 3; ++edge) {
      const uint32_t a = hammock.elements[element + edge];
      const uint32_t b = hammock.elements[element + (edge + 1) % 3];
      ASSERT_LT(a, cloth->worldVertices.size());
      ASSERT_LT(b, cloth->worldVertices.size());
      const float restLength =
          (hammock.vertices[b] - hammock.vertices[a]).norm();
      if (restLength > 1.0e-6f)
        maximumEdgeStretch = std::max(
            maximumEdgeStretch,
            (cloth->worldVertices[b] - cloth->worldVertices[a]).norm() /
                restLength);
    }
  }
  EXPECT_LT(maximumEdgeStretch, 1.35f);

  const auto *settledTorso = findBody(settled, torso->getId());
  ASSERT_NE(settledTorso, nullptr);
  for (int axis = 0; axis < 3; ++axis)
    EXPECT_TRUE(std::isfinite(settledTorso->worldTransform.position()[axis]));
  EXPECT_GT(settledTorso->worldTransform.position().y(), -0.8f);
  EXPECT_LT(std::hypot(settledTorso->worldTransform.position().x(),
                       settledTorso->worldTransform.position().z()),
            1.5f);
  EXPECT_LT(settledTorso->worldTransform.position().norm(), 10.0f);
}

TEST(PhantomMujocoImportTest, OfficialHammockSupportsHumanoid) {
  if (!std::filesystem::exists(kOfficialHammockPath))
    GTEST_SKIP() << "official hammock.xml not present";
  PhMujocoProvider mujoco;
  expectOfficialHammockSupportsHumanoid(mujoco);
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, OfficialHammockSupportsHumanoidWithJolt) {
  if (!std::filesystem::exists(kOfficialHammockPath))
    GTEST_SKIP() << "official hammock.xml not present";
  PhJoltProvider jolt;
  expectOfficialHammockSupportsHumanoid(jolt);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, OfficialHammockSupportsHumanoidWithBullet) {
  if (!std::filesystem::exists(kOfficialHammockPath))
    GTEST_SKIP() << "official hammock.xml not present";
  PhBulletProvider bullet;
  expectOfficialHammockSupportsHumanoid(bullet);
}
#endif

TEST(PhantomMujocoImportTest, ImportsOfficialPonchoVertexEquality) {
  if (!std::filesystem::exists(kOfficialPonchoPath))
    GTEST_SKIP() << "official poncho.xml not present";

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(kOfficialPonchoPath.c_str(), nullptr, error, sizeof(error)),
      &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_dim[0], 2);
  EXPECT_EQ(native->flex_vertnum[0], 484);
  EXPECT_EQ(native->flex_edgenum[0], 1376);
  EXPECT_EQ(native->flex_elemnum[0], 892);
  EXPECT_EQ(native->flex_edgeequality[0], 2);
  EXPECT_NEAR(native->flex_edgedamping[0], 0.1, 1.0e-9);
  EXPECT_EQ(native->opt.viscosity, 0.0);

  PhScene3d scene;
  auto *root = importMujocoScene(kOfficialPonchoPath);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  const auto &poncho = snapshot.deformables[0];
  EXPECT_EQ(poncho.dimension, 2);
  EXPECT_EQ(poncho.dof, PhPhysicsDeformableDof::Vertex);
  EXPECT_EQ(poncho.vertices.size(), 484u);
  EXPECT_EQ(poncho.elements.size(), 2676u);
  EXPECT_EQ(poncho.equality, PhPhysicsDeformableEquality::Vertex);
  EXPECT_NEAR(poncho.mass, 1.0f, 1.0e-5f);
  EXPECT_NEAR(poncho.radius, 0.01f, 1.0e-6f);
  EXPECT_NEAR(poncho.edgeDamping, 0.1f, 1.0e-6f);
  EXPECT_NEAR(poncho.young, 3.0e5f, 1.0f);
  EXPECT_NEAR(poncho.poisson, 0.0f, 1.0e-6f);
  EXPECT_NEAR(poncho.thickness, 0.008f, 1.0e-6f);
  EXPECT_EQ(poncho.elastic2d, PhPhysicsDeformableElastic2d::Bend);
  EXPECT_EQ(snapshot.world.fluidViscosity, 0.0f);

  EXPECT_EQ(snapshot.bodies.size(), 2u);
  const auto mannequin =
      std::ranges::find_if(snapshot.bodies, [](const auto &body) {
        return body.motion == PhPhysicsBodyMotion::Dynamic;
      });
  ASSERT_NE(mannequin, snapshot.bodies.end());
  EXPECT_EQ(std::count_if(snapshot.colliders.begin(), snapshot.colliders.end(),
                          [&](const auto &collider) {
                            return collider.bodyId == mannequin->bodyId;
                          }),
            20);
}

template <typename Provider>
void expectOfficialPonchoDrapesOverMannequin(Provider &provider) {
  SCOPED_TRACE(provider.name());
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(kOfficialPonchoPath));
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  const auto mannequin =
      std::ranges::find_if(snapshot.bodies, [](const auto &body) {
        return body.motion == PhPhysicsBodyMotion::Dynamic;
      });
  ASSERT_NE(mannequin, snapshot.bodies.end());

  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  for (int i = 0; i < 30; ++i)
    physics->step(1.0 / 60.0);
  PhPhysicsWriteBack falling;
  physics->writeBack(falling);
  const auto *fallingPoncho =
      findDeformable(falling, snapshot.deformables[0].deformableId);
  ASSERT_NE(fallingPoncho, nullptr);
  ASSERT_EQ(fallingPoncho->worldVertices.size(), 484u);
  const DeformableBounds fallingBounds = deformableBounds(*fallingPoncho);
  EXPECT_GT(fallingBounds.center.y(), 0.7f);
  EXPECT_LT(fallingBounds.center.y(), 1.4f)
      << "the MuJoCo 3.10 poncho must fall without the removed viscosity";

  for (int i = 30; i < 180; ++i)
    physics->step(1.0 / 60.0);
  PhPhysicsWriteBack draped;
  physics->writeBack(draped);
  const auto *poncho =
      findDeformable(draped, snapshot.deformables[0].deformableId);
  ASSERT_NE(poncho, nullptr);
  ASSERT_EQ(poncho->worldVertices.size(), 484u)
      << "backends must retain the official direct-flex topology";
  const DeformableBounds bounds = deformableBounds(*poncho);
  const PhVector3f span = bounds.maximum - bounds.minimum;
  for (const auto &vertex : poncho->worldVertices)
    for (int axis = 0; axis < 3; ++axis)
      EXPECT_TRUE(std::isfinite(vertex[axis]));
  EXPECT_GE(bounds.minimum.y(), -0.02f);
  EXPECT_LT(bounds.minimum.y(), 0.55f);
  EXPECT_GT(bounds.maximum.y(), 1.25f);
  EXPECT_LT(bounds.maximum.y(), 1.65f);
  EXPECT_GT(span.x(), 0.45f);
  EXPECT_LT(span.x(), 1.55f);
  EXPECT_GT(span.z(), 1.4f);
  EXPECT_LT(span.z(), 2.3f);
  EXPECT_LT(std::hypot(bounds.center.x(), bounds.center.z()), 0.3f);

  const auto *body = findBody(draped, mannequin->bodyId);
  ASSERT_NE(body, nullptr);
  for (int axis = 0; axis < 3; ++axis)
    EXPECT_TRUE(std::isfinite(body->worldTransform.position()[axis]));
  EXPECT_NEAR(body->worldTransform.position().x(),
              mannequin->worldTransform.position().x(), 0.01f);
  EXPECT_NEAR(body->worldTransform.position().y(),
              mannequin->worldTransform.position().y(), 0.01f);
  EXPECT_NEAR(body->worldTransform.position().z(),
              mannequin->worldTransform.position().z(), 0.01f);
  EXPECT_LT(body->worldTransform.rotation().angularDistance(
                mannequin->worldTransform.rotation()),
            0.08f);
}

TEST(PhantomMujocoImportTest, OfficialPonchoSimulatesOnAllProviders) {
  if (!std::filesystem::exists(kOfficialPonchoPath))
    GTEST_SKIP() << "official poncho.xml not present";
  PhMujocoProvider mujoco;
  expectOfficialPonchoDrapesOverMannequin(mujoco);
#if defined(PH_TEST_JOLT)
  PhJoltProvider jolt;
  expectOfficialPonchoDrapesOverMannequin(jolt);
#endif
#if defined(PH_TEST_BULLET)
  PhBulletProvider bullet;
  expectOfficialPonchoDrapesOverMannequin(bullet);
#endif
}

template <typename Provider>
void expectCompoundBodyFalls(Provider &provider,
                             const PhPhysicsSceneSnapshot &snapshot) {
  const auto dynamic = std::find_if(
      snapshot.bodies.begin(), snapshot.bodies.end(), [](const auto &body) {
        return body.motion == PhPhysicsBodyMotion::Dynamic;
      });
  ASSERT_NE(dynamic, snapshot.bodies.end());

  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);
  PhPhysicsWriteBack initial;
  physics->writeBack(initial);
  const auto *initialBody = findBody(initial, dynamic->bodyId);
  ASSERT_NE(initialBody, nullptr);
  const PhVector3f initialPosition = initialBody->worldTransform.position();

  for (int i = 0; i < 3; ++i)
    physics->step(1.0 / 60.0);
  PhPhysicsWriteBack airborne;
  physics->writeBack(airborne);
  const auto *airborneBody = findBody(airborne, dynamic->bodyId);
  ASSERT_NE(airborneBody, nullptr);
  const PhVector3f airbornePosition = airborneBody->worldTransform.position();
  EXPECT_NEAR(airbornePosition.y(), initialPosition.y() - 0.01226f, 0.008f);
  EXPECT_LT((airbornePosition - initialPosition)
                .cwiseProduct({1.0f, 0.0f, 1.0f})
                .norm(),
            0.02f);

  for (int i = 0; i < 120; ++i)
    physics->step(1.0 / 60.0);
  PhPhysicsWriteBack settled;
  physics->writeBack(settled);
  const auto *settledBody = findBody(settled, dynamic->bodyId);
  ASSERT_NE(settledBody, nullptr);
  for (int axis = 0; axis < 3; ++axis)
    EXPECT_TRUE(std::isfinite(settledBody->worldTransform.position()[axis]));
  EXPECT_GT(settledBody->worldTransform.position().y(), 0.03f);
}

template <typename Provider>
void expectWeldedMannequinFallsAsOneBody(Provider &provider) {
  TempMjcfDirectory source;
  PhScene3d scene;
  scene.getRootNode()->addChild(
      importMujocoScene(writeWeldedMannequinTestScene(source)));
  expectCompoundBodyFalls(provider, scene.buildPhysicsSnapshot());
}

TEST(PhantomMujocoImportTest, MujocoDropsWeldedMannequinAsOneBody) {
  PhMujocoProvider provider;
  expectWeldedMannequinFallsAsOneBody(provider);
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltDropsWeldedMannequinAsOneBody) {
  PhJoltProvider provider;
  expectWeldedMannequinFallsAsOneBody(provider);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletDropsWeldedMannequinAsOneBody) {
  PhBulletProvider provider;
  expectWeldedMannequinFallsAsOneBody(provider);
}
#endif

TEST(PhantomMujocoImportTest, OfficialMannequinSimulatesOnAllProviders) {
  const std::string path = officialMujocoModelPath("flex/mannequin.xml");
  if (!std::filesystem::exists(path))
    GTEST_SKIP() << "official mannequin.xml not present";
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  const auto snapshot = scene.buildPhysicsSnapshot();
  const auto simulate = [&](auto &provider) {
    auto physics = provider.createWorld(snapshot.world);
    ASSERT_NE(physics, nullptr);
    physics->rebuild(snapshot);
    for (int i = 0; i < 120; ++i)
      physics->step(1.0 / 60.0);
    PhPhysicsWriteBack writeBack;
    physics->writeBack(writeBack);
    const auto dynamic = std::find_if(
        snapshot.bodies.begin(), snapshot.bodies.end(), [](const auto &body) {
          return body.motion == PhPhysicsBodyMotion::Dynamic;
        });
    ASSERT_NE(dynamic, snapshot.bodies.end());
    const auto *body = findBody(writeBack, dynamic->bodyId);
    ASSERT_NE(body, nullptr);
    for (int axis = 0; axis < 3; ++axis)
      EXPECT_TRUE(std::isfinite(body->worldTransform.position()[axis]));
    EXPECT_GT(body->worldTransform.position().y(), 0.03f);
  };
  PhMujocoProvider mujoco;
  simulate(mujoco);
#if defined(PH_TEST_JOLT)
  PhJoltProvider jolt;
  simulate(jolt);
#endif
#if defined(PH_TEST_BULLET)
  PhBulletProvider bullet;
  simulate(bullet);
#endif
}

TEST(PhantomMujocoImportTest, ImportsAndSimulatesVolumetricFloppyGrid) {
  TempMjcfDirectory source;
  const std::string path = writeFloppyTestScene(source);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_dim[0], 3);
  EXPECT_EQ(native->flex_vertnum[0], 384);
  EXPECT_GT(native->flex_elemnum[0], 0);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *softbodyNode = findDescendant(root, "softbody");
  ASSERT_NE(softbodyNode, nullptr);
  auto *deformable = softbodyNode->getComponent<PhDeformableComponent3d>();
  auto *mesh = softbodyNode->getComponent<PhMeshComponent3d>();
  ASSERT_NE(deformable, nullptr);
  ASSERT_NE(mesh, nullptr);
  EXPECT_EQ(deformable->getDimension(), 3);
  EXPECT_EQ(deformable->getVertices().size(), 384u);
  EXPECT_EQ(deformable->getElements().size() % 4, 0u);
  EXPECT_NEAR(deformable->getMass(), 25.0f, 1.0e-4f);
  EXPECT_NEAR(deformable->getYoung(), 5.0e4f, 1.0f);
  EXPECT_NEAR(deformable->getPoisson(), 0.2f, 1.0e-6f);
  EXPECT_NEAR(deformable->getElasticDamping(), 0.002f, 1.0e-7f);

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  const auto surface =
      phPhysicsDeformableSurfaceTriangles(snapshot.deformables[0]);
  ASSERT_FALSE(surface.empty());
  EXPECT_EQ(surface.size() % 3, 0u);
  deformable->applyWorldVertices(deformable->getVertices());
  ASSERT_NE(mesh->getMesh().get(), nullptr);
  EXPECT_EQ(mesh->getMesh()->getIndexCount(), 2 * surface.size());

  EXPECT_EQ(snapshot.deformables[0].dimension, 3);
  EXPECT_EQ(snapshot.deformables[0].vertices.size(), 384u);
  const auto *settings = dynamic_cast<const PhMujocoSettingsResource *>(
      snapshot.world.settings.get());
  ASSERT_NE(settings, nullptr);
  EXPECT_NEAR(settings->getTimestep(), 0.001, 1.0e-9);
  EXPECT_GE(settings->getMemoryMegabytes(), 95);

  PhScene3d reloaded;
  PhScene3dArchive::loadScene(reloaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);
  const auto reloadedSnapshot = reloaded.buildPhysicsSnapshot();
  const auto *reloadedSettings = dynamic_cast<const PhMujocoSettingsResource *>(
      reloadedSnapshot.world.settings.get());
  ASSERT_NE(reloadedSettings, nullptr);
  EXPECT_NEAR(reloadedSettings->getTimestep(), 0.001, 1.0e-9);
  EXPECT_EQ(reloadedSettings->getMemoryMegabytes(),
            settings->getMemoryMegabytes());
  EXPECT_LT(snapshot.bodies.size(), 10u)
      << "generated volumetric flex particles must not become rigid bodies";
  ASSERT_EQ(snapshot.joints.size(), 1u);
  EXPECT_EQ(snapshot.joints[0].type, PhPhysicsJointType::Hinge);
  EXPECT_NEAR(snapshot.joints[0].damping, 50.0f, 1.0e-5f);
  ASSERT_EQ(snapshot.actuators.size(), 1u);
  EXPECT_EQ(snapshot.actuators[0].type, PhPhysicsActuatorType::Motor);
  EXPECT_NEAR(snapshot.actuators[0].ctrlMin, -100.0f, 1.0e-5f);
  EXPECT_NEAR(snapshot.actuators[0].ctrlMax, 100.0f, 1.0e-5f);

  PhMujocoProvider provider;
  expectImportedFloppySimulates(provider);
}

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltSimulatesImportedVolumetricFloppyGrid) {
  PhJoltProvider provider;
  expectImportedFloppySimulates(provider);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletSimulatesImportedVolumetricFloppyGrid) {
  PhBulletProvider provider;
  expectImportedFloppySimulates(provider);
}
#endif

const std::string kOfficialPressPath =
    officialMujocoModelPath("flex/press.xml");

TEST(PhantomMujocoImportTest, ImportsOfficialVolumetricPressComparison) {
  if (!std::filesystem::exists(kOfficialPressPath))
    GTEST_SKIP() << "official press.xml not present";

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(kOfficialPressPath.c_str(), nullptr, error, sizeof(error)),
      &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 2);
  for (int flex = 0; flex < native->nflex; ++flex) {
    EXPECT_EQ(native->flex_dim[flex], 3);
    EXPECT_EQ(native->flex_vertnum[flex], 64);
    EXPECT_EQ(native->flex_elemnum[flex], 162);
  }

  PhScene3d scene;
  auto *root = importMujocoScene(kOfficialPressPath);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 2u);
  EXPECT_EQ(snapshot.deformables[0].vertices.size(), 64u);
  EXPECT_EQ(snapshot.deformables[1].vertices.size(), 64u);
  EXPECT_EQ(snapshot.deformables[0].elements.size(), 648u);
  EXPECT_EQ(snapshot.deformables[1].elements.size(), 648u);
  EXPECT_NEAR(snapshot.deformables[0].young, 1.0e4f, 1.0f);
  EXPECT_NEAR(snapshot.deformables[0].poisson, 0.4f, 1.0e-6f);
  EXPECT_NEAR(snapshot.deformables[1].young, 5.0e4f, 1.0f);
  EXPECT_NEAR(snapshot.deformables[1].poisson, 0.0f, 1.0e-6f);

  ASSERT_EQ(snapshot.joints.size(), 2u);
  ASSERT_EQ(snapshot.actuators.size(), 2u);
  for (const auto &joint : snapshot.joints) {
    EXPECT_EQ(joint.type, PhPhysicsJointType::Slider);
    EXPECT_NEAR(joint.axis.y(), 1.0f, 1.0e-6f);
    EXPECT_NEAR(joint.damping, 500.0f, 1.0e-5f);
  }
  for (const auto &actuator : snapshot.actuators) {
    EXPECT_EQ(actuator.type, PhPhysicsActuatorType::Motor);
    EXPECT_NEAR(actuator.gear, -1.0f, 1.0e-6f);
  }
  EXPECT_NEAR(snapshot.actuators[0].ctrlMin, -150.0f, 1.0e-5f);
  EXPECT_NEAR(snapshot.actuators[0].ctrlMax, 300.0f, 1.0e-5f);
  EXPECT_NEAR(snapshot.actuators[1].ctrlMin, -150.0f, 1.0e-5f);
  EXPECT_NEAR(snapshot.actuators[1].ctrlMax, 1600.0f, 1.0e-5f);
}

template <typename Provider>
void expectOfficialVolumetricPressComparison(Provider &provider,
                                             int simulationFrames = 120) {
  SCOPED_TRACE(provider.name());
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(kOfficialPressPath));
  auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 2u);
  ASSERT_EQ(snapshot.joints.size(), 2u);
  ASSERT_EQ(snapshot.actuators.size(), 2u);
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);

  PhPhysicsWriteBack initialWriteBack;
  physics->writeBack(initialWriteBack);
  const auto *initialSoft =
      findDeformable(initialWriteBack, snapshot.deformables[0].deformableId);
  const auto *initialStiff =
      findDeformable(initialWriteBack, snapshot.deformables[1].deformableId);
  ASSERT_NE(initialSoft, nullptr);
  ASSERT_NE(initialStiff, nullptr);
  EXPECT_NEAR(deformableBounds(*initialSoft).center.x(), 0.0f, 1.0e-4f);
  EXPECT_NEAR(deformableBounds(*initialStiff).center.x(), 1.0f, 1.0e-4f);

  PhPhysicsWriteBack writeBack;
  const auto simulateFrames = [&](int frames) {
    for (int frame = 0; frame < frames; ++frame) {
      physics->syncFromScene(scene.buildPhysicsSnapshot());
      physics->step(1.0 / 60.0);
      writeBack = {};
      physics->writeBack(writeBack);
      scene.applyPhysicsWriteBack(writeBack);
    }
  };
  const int comparisonFrames = std::min(simulationFrames, 120);
  simulateFrames(comparisonFrames);

  ASSERT_EQ(writeBack.deformables.size(), 2u);
  const auto *soft =
      findDeformable(writeBack, snapshot.deformables[0].deformableId);
  const auto *stiff =
      findDeformable(writeBack, snapshot.deformables[1].deformableId);
  ASSERT_NE(soft, nullptr);
  ASSERT_NE(stiff, nullptr);
  ASSERT_EQ(soft->worldVertices.size(), 64u);
  ASSERT_EQ(stiff->worldVertices.size(), 64u);
  const DeformableBounds softBounds = deformableBounds(*soft);
  const DeformableBounds stiffBounds = deformableBounds(*stiff);
  const float softHeight = softBounds.maximum.y() - softBounds.minimum.y();
  const float stiffHeight = stiffBounds.maximum.y() - stiffBounds.minimum.y();
  std::ostringstream diagnostics;
  diagnostics << "soft min=" << softBounds.minimum.transpose()
              << " max=" << softBounds.maximum.transpose()
              << ", stiff min=" << stiffBounds.minimum.transpose()
              << " max=" << stiffBounds.maximum.transpose();
  std::vector<float> pressPositions;
  for (const auto &joint : snapshot.joints) {
    const auto *press = findBody(writeBack, joint.bodyId);
    if (press) {
      pressPositions.push_back(press->worldTransform.position().y());
      diagnostics << ", press=" << press->worldTransform.position().transpose();
    }
  }
  EXPECT_GE(softBounds.minimum.y(), -0.02f);
  EXPECT_GE(stiffBounds.minimum.y(), -0.02f);
  EXPECT_GT(softHeight, 0.3f) << diagnostics.str();
  EXPECT_GT(stiffHeight, 0.3f) << diagnostics.str();
  EXPECT_LT(softHeight, 1.0f) << diagnostics.str();
  EXPECT_LT(stiffHeight, 1.0f) << diagnostics.str();
  EXPECT_NEAR(softBounds.center.x(), 0.0f, 0.2f) << diagnostics.str();
  EXPECT_NEAR(stiffBounds.center.x(), 1.0f, 0.2f) << diagnostics.str();
  EXPECT_NEAR(softBounds.center.z(), 0.0f, 0.25f) << diagnostics.str();
  EXPECT_NEAR(stiffBounds.center.z(), 0.0f, 0.25f) << diagnostics.str();

  for (const auto &joint : snapshot.joints) {
    const auto *press = findBody(writeBack, joint.bodyId);
    ASSERT_NE(press, nullptr);
    EXPECT_LT(press->worldTransform.position().y(), -0.2f)
        << "the motor did not drive its slide press downward";
    EXPECT_GT(press->worldTransform.position().y(), -0.8f)
        << "the press passed through its deformable block; "
        << diagnostics.str();
  }
  ASSERT_EQ(pressPositions.size(), 2u);
  EXPECT_TRUE(softHeight < stiffHeight - 0.01f ||
              pressPositions[0] < pressPositions[1] - 0.005f)
      << "the lower Young modulus must produce visibly more compression; "
      << diagnostics.str();

  if (simulationFrames <= comparisonFrames)
    return;
  simulateFrames(simulationFrames - comparisonFrames);

  const PhPhysicsWriteBack &settledWriteBack = writeBack;
  const auto *settledSoft =
      findDeformable(settledWriteBack, snapshot.deformables[0].deformableId);
  const auto *settledStiff =
      findDeformable(settledWriteBack, snapshot.deformables[1].deformableId);
  ASSERT_NE(settledSoft, nullptr);
  ASSERT_NE(settledStiff, nullptr);
  const DeformableBounds settledSoftBounds = deformableBounds(*settledSoft);
  const DeformableBounds settledStiffBounds = deformableBounds(*settledStiff);
  const PhVector3f settledSoftSize =
      settledSoftBounds.maximum - settledSoftBounds.minimum;
  const PhVector3f settledStiffSize =
      settledStiffBounds.maximum - settledStiffBounds.minimum;
  const auto volumeRatio = [](const PhPhysicsDeformableWriteBack &reference,
                              const PhPhysicsDeformableWriteBack &current,
                              const PhPhysicsDeformableDesc &deformable) {
    double referenceVolume = 0.0;
    double currentVolume = 0.0;
    for (size_t i = 0; i + 3 < deformable.elements.size(); i += 4) {
      const std::array<uint32_t, 4> tetra = {
          deformable.elements[i], deformable.elements[i + 1],
          deformable.elements[i + 2], deformable.elements[i + 3]};
      referenceVolume += std::abs((reference.worldVertices[tetra[1]] -
                                   reference.worldVertices[tetra[0]])
                                      .cross(reference.worldVertices[tetra[2]] -
                                             reference.worldVertices[tetra[0]])
                                      .dot(reference.worldVertices[tetra[3]] -
                                           reference.worldVertices[tetra[0]]));
      currentVolume += std::abs(
          (current.worldVertices[tetra[1]] - current.worldVertices[tetra[0]])
              .cross(current.worldVertices[tetra[2]] -
                     current.worldVertices[tetra[0]])
              .dot(current.worldVertices[tetra[3]] -
                   current.worldVertices[tetra[0]]));
    }
    return referenceVolume > 1.0e-12 ? currentVolume / referenceVolume : 0.0;
  };
  const double settledSoftVolumeRatio =
      volumeRatio(*initialSoft, *settledSoft, snapshot.deformables[0]);
  const double settledStiffVolumeRatio =
      volumeRatio(*initialStiff, *settledStiff, snapshot.deformables[1]);
  std::ostringstream settledDiagnostics;
  settledDiagnostics << "soft center=" << settledSoftBounds.center.transpose()
                     << " size=" << settledSoftSize.transpose()
                     << " volume=" << settledSoftVolumeRatio
                     << ", stiff center="
                     << settledStiffBounds.center.transpose()
                     << " size=" << settledStiffSize.transpose()
                     << " volume=" << settledStiffVolumeRatio;
  EXPECT_NEAR(settledSoftBounds.center.x(), 0.0f, 0.1f)
      << settledDiagnostics.str();
  EXPECT_NEAR(settledSoftBounds.center.z(), 0.0f, 0.1f)
      << settledDiagnostics.str();
  EXPECT_NEAR(settledStiffBounds.center.x(), 1.0f, 0.1f)
      << settledDiagnostics.str();
  EXPECT_NEAR(settledStiffBounds.center.z(), 0.0f, 0.1f)
      << settledDiagnostics.str();
  EXPECT_GT(settledSoftSize.y(), 0.8f * softHeight)
      << "the soft block kept collapsing; " << settledDiagnostics.str();
  EXPECT_GT(settledStiffSize.y(), 0.8f * stiffHeight)
      << "the stiff block kept collapsing; " << settledDiagnostics.str();
  EXPECT_GT(settledSoftVolumeRatio, 0.5) << settledDiagnostics.str();
  EXPECT_GT(settledStiffVolumeRatio, 0.5) << settledDiagnostics.str();
  for (const auto &joint : snapshot.joints) {
    const auto *press = findBody(settledWriteBack, joint.bodyId);
    ASSERT_NE(press, nullptr);
    EXPECT_GT(press->worldTransform.position().y(), -0.8f)
        << "the press slid off its deformable block; "
        << settledDiagnostics.str();
  }
}

TEST(PhantomMujocoImportTest,
     OfficialVolumetricPressComparisonSimulatesOnAllProviders) {
  if (!std::filesystem::exists(kOfficialPressPath))
    GTEST_SKIP() << "official press.xml not present";
  PhMujocoProvider mujoco;
  expectOfficialVolumetricPressComparison(mujoco);
#if defined(PH_TEST_JOLT)
  PhJoltProvider jolt;
  expectOfficialVolumetricPressComparison(jolt, 1800);
#endif
#if defined(PH_TEST_BULLET)
  PhBulletProvider bullet;
  expectOfficialVolumetricPressComparison(bullet, 1800);
#endif
}

TEST(PhantomMujocoImportTest, ImportsAndSimulatesActuatedPulleyCable) {
  TempMjcfDirectory source;
  const std::string path = writePulleyCableTestScene(source);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_dim[0], 1);
  EXPECT_EQ(native->flex_vertnum[0], 39);
  EXPECT_EQ(native->flex_elemnum[0], 39);
  ASSERT_EQ(native->nu, 3);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *cableNode = findDescendant(root, "cable");
  ASSERT_NE(cableNode, nullptr);
  auto *cable = cableNode->getComponent<PhDeformableComponent3d>();
  auto *cableMesh = cableNode->getComponent<PhMeshComponent3d>();
  ASSERT_NE(cable, nullptr);
  ASSERT_NE(cableMesh, nullptr);
  ASSERT_NE(cableMesh->getMesh().get(), nullptr);
  EXPECT_EQ(cable->getDimension(), 1);
  EXPECT_EQ(cable->getVertices().size(), 39u);
  EXPECT_EQ(cable->getElements().size(), 78u);
  EXPECT_EQ(cable->getEquality(), PhPhysicsDeformableEquality::Edge);
  EXPECT_GT(cableMesh->getMesh()->getVertexCount(), 40u);
  EXPECT_GT(cableMesh->getMesh()->getIndexCount(), 0u);

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  EXPECT_TRUE(snapshot.world.gravity.isZero(1.0e-6f));
  EXPECT_EQ(snapshot.joints.size(), 4u);
  ASSERT_EQ(snapshot.actuators.size(), 3u);
  int positionActuators = 0;
  int velocityActuators = 0;
  std::vector<float> controls;
  for (const auto &actuator : snapshot.actuators) {
    controls.push_back(actuator.control);
    positionActuators +=
        actuator.type == PhPhysicsActuatorType::Position ? 1 : 0;
    velocityActuators +=
        actuator.type == PhPhysicsActuatorType::Velocity ? 1 : 0;
  }
  std::sort(controls.begin(), controls.end());
  EXPECT_EQ(positionActuators, 2);
  EXPECT_EQ(velocityActuators, 1);
  EXPECT_NEAR(controls[0], 0.7f, 1.0e-6f);
  EXPECT_NEAR(controls[1], 0.7f, 1.0e-6f);
  EXPECT_NEAR(controls[2], 8.0f, 1.0e-6f);
  std::vector<const PhPhysicsBodyDesc *> pulleyBodies;
  for (const auto &body : snapshot.bodies)
    if (body.motion == PhPhysicsBodyMotion::Dynamic)
      pulleyBodies.push_back(&body);
  ASSERT_EQ(pulleyBodies.size(), 2u);
  const auto velocityActuator =
      std::ranges::find_if(snapshot.actuators, [](const auto &actuator) {
        return actuator.type == PhPhysicsActuatorType::Velocity &&
               actuator.target == PhPhysicsActuatorTarget::Joint;
      });
  ASSERT_NE(velocityActuator, snapshot.actuators.end());
  const auto drivenJoint =
      std::ranges::find_if(snapshot.joints, [&](const auto &joint) {
        return joint.jointId == velocityActuator->targetId;
      });
  ASSERT_NE(drivenJoint, snapshot.joints.end());
  std::unordered_map<std::string, PhVector3f> pulleyLocalAxes;
  std::unordered_map<std::string, PhVector3f> pulleyInitialWorldAxes;
  for (const auto *body : pulleyBodies) {
    const auto hinge =
        std::ranges::find_if(snapshot.joints, [&](const auto &joint) {
          return joint.bodyId == body->bodyId &&
                 joint.type == PhPhysicsJointType::Hinge;
        });
    ASSERT_NE(hinge, snapshot.joints.end());
    pulleyLocalAxes[body->bodyId] = hinge->axis.normalized();
    pulleyInitialWorldAxes[body->bodyId] =
        (body->worldTransform.rotation() * hinge->axis).normalized();
  }
  std::vector<std::vector<uint32_t>> cableNeighbors(
      snapshot.deformables[0].vertices.size());
  for (size_t edge = 0; edge + 1 < snapshot.deformables[0].elements.size();
       edge += 2) {
    const uint32_t a = snapshot.deformables[0].elements[edge];
    const uint32_t b = snapshot.deformables[0].elements[edge + 1];
    ASSERT_LT(a, cableNeighbors.size());
    ASSERT_LT(b, cableNeighbors.size());
    cableNeighbors[a].push_back(b);
    cableNeighbors[b].push_back(a);
  }
  std::vector<uint32_t> cableLoop;
  cableLoop.reserve(cableNeighbors.size());
  uint32_t previousVertex = std::numeric_limits<uint32_t>::max();
  uint32_t currentVertex = 0;
  do {
    ASSERT_EQ(cableNeighbors[currentVertex].size(), 2u);
    cableLoop.push_back(currentVertex);
    const auto &neighbors = cableNeighbors[currentVertex];
    const uint32_t next =
        neighbors[0] != previousVertex ? neighbors[0] : neighbors[1];
    previousVertex = currentVertex;
    currentVertex = next;
  } while (currentVertex != cableLoop.front() &&
           cableLoop.size() <= cableNeighbors.size());
  ASSERT_EQ(cableLoop.size(), cableNeighbors.size());
  ASSERT_EQ(currentVertex, cableLoop.front());

  const auto simulate = [&](auto &provider) {
    SCOPED_TRACE(provider.name());
    auto physics = provider.createWorld(snapshot.world);
    ASSERT_NE(physics, nullptr);
    physics->rebuild(snapshot);
    PhPhysicsWriteBack initial;
    physics->writeBack(initial);
    const auto *initialCable =
        findDeformable(initial, snapshot.deformables[0].deformableId);
    ASSERT_NE(initialCable, nullptr);
    const DeformableBounds initialBounds = deformableBounds(*initialCable);
    std::vector<PhVector3f> previousCableVertices = initialCable->worldVertices;
    float maximumCenterError = 0.0f;
    float maximumPlaneThickness = 0.0f;
    float maximumAngularSpeed = 0.0f;
    float maximumLateLinearSpeed = 0.0f;
    float maximumLateAxisAngle = 0.0f;
    float minimumLatePulleySeparation = std::numeric_limits<float>::max();
    float maximumLatePulleySeparation = 0.0f;
    float lateDrivenAngularSpeed = 0.0f;
    float lateFollowerAngularSpeed = 0.0f;
    float maximumLateAngularSpeedDifference = 0.0f;
    float lateCableCirculationSpeed = 0.0f;
    float latePulleySurfaceSpeed = 0.0f;
    float lateSurfaceSlip = 0.0f;
    float maximumLateSurfaceSlip = 0.0f;
    int lateAngularSamples = 0;
    bool stayedWrapped = true;
    for (int frame = 0; frame < 1200; ++frame) {
      physics->syncFromScene(snapshot);
      physics->step(1.0 / 60.0);
      PhPhysicsWriteBack sample;
      physics->writeBack(sample);
      const auto *sampleCable =
          findDeformable(sample, snapshot.deformables[0].deformableId);
      ASSERT_NE(sampleCable, nullptr);
      const auto sampleBounds = deformableBounds(*sampleCable);
      maximumPlaneThickness =
          std::max(maximumPlaneThickness,
                   sampleBounds.maximum.y() - sampleBounds.minimum.y());
      float minimumPulleyX = std::numeric_limits<float>::max();
      float maximumPulleyX = std::numeric_limits<float>::lowest();
      std::array<float, 2> frameAngularSpeeds{};
      for (size_t bodyIndex = 0; bodyIndex < pulleyBodies.size(); ++bodyIndex) {
        const auto *body = pulleyBodies[bodyIndex];
        const auto *moved = findBody(sample, body->bodyId);
        ASSERT_NE(moved, nullptr);
        minimumPulleyX =
            std::min(minimumPulleyX, moved->worldTransform.position().x());
        maximumPulleyX =
            std::max(maximumPulleyX, moved->worldTransform.position().x());
        maximumAngularSpeed =
            std::max(maximumAngularSpeed, moved->angularVelocity.norm());
        if (frame >= 600) {
          maximumLateLinearSpeed =
              std::max(maximumLateLinearSpeed, moved->linearVelocity.norm());
          const PhVector3f currentAxis = (moved->worldTransform.rotation() *
                                          pulleyLocalAxes.at(body->bodyId))
                                             .normalized();
          const float alignment = std::clamp(
              currentAxis.dot(pulleyInitialWorldAxes.at(body->bodyId)), -1.0f,
              1.0f);
          maximumLateAxisAngle =
              std::max(maximumLateAxisAngle, std::acos(alignment));
          const float angularSpeed =
              std::abs(moved->angularVelocity.dot(currentAxis));
          frameAngularSpeeds[bodyIndex] = angularSpeed;
          if (body->bodyId == drivenJoint->bodyId)
            lateDrivenAngularSpeed += angularSpeed;
          else
            lateFollowerAngularSpeed += angularSpeed;
        }
      }
      if (frame >= 600) {
        float circulationSpeed = 0.0f;
        for (size_t i = 0; i < cableLoop.size(); ++i) {
          const uint32_t vertex = cableLoop[i];
          const uint32_t before =
              cableLoop[(i + cableLoop.size() - 1) % cableLoop.size()];
          const uint32_t after = cableLoop[(i + 1) % cableLoop.size()];
          const PhVector3f tangent = (sampleCable->worldVertices[after] -
                                      sampleCable->worldVertices[before])
                                         .normalized();
          const PhVector3f velocity =
              60.0f * (sampleCable->worldVertices[vertex] -
                       previousCableVertices[vertex]);
          circulationSpeed += velocity.dot(tangent);
        }
        circulationSpeed =
            std::abs(circulationSpeed / static_cast<float>(cableLoop.size()));
        constexpr float effectivePulleyRadius = 0.22f;
        const float firstSurfaceSpeed =
            effectivePulleyRadius * frameAngularSpeeds[0];
        const float secondSurfaceSpeed =
            effectivePulleyRadius * frameAngularSpeeds[1];
        maximumLateAngularSpeedDifference =
            std::max(maximumLateAngularSpeedDifference,
                     std::abs(frameAngularSpeeds[0] - frameAngularSpeeds[1]));
        lateCableCirculationSpeed += circulationSpeed;
        latePulleySurfaceSpeed +=
            0.5f * (firstSurfaceSpeed + secondSurfaceSpeed);
        const float frameSurfaceSlip =
            0.5f * (std::abs(firstSurfaceSpeed - circulationSpeed) +
                    std::abs(secondSurfaceSpeed - circulationSpeed));
        lateSurfaceSlip += frameSurfaceSlip;
        maximumLateSurfaceSlip =
            std::max(maximumLateSurfaceSlip, frameSurfaceSlip);
        ++lateAngularSamples;
      }
      previousCableVertices = sampleCable->worldVertices;
      const float pulleyCenter = 0.5f * (minimumPulleyX + maximumPulleyX);
      if (frame >= 600) {
        const float separation = maximumPulleyX - minimumPulleyX;
        minimumLatePulleySeparation =
            std::min(minimumLatePulleySeparation, separation);
        maximumLatePulleySeparation =
            std::max(maximumLatePulleySeparation, separation);
      }
      maximumCenterError = std::max(
          maximumCenterError, std::abs(sampleBounds.center.x() - pulleyCenter));
      stayedWrapped = stayedWrapped &&
                      sampleBounds.minimum.x() < minimumPulleyX &&
                      sampleBounds.maximum.x() > maximumPulleyX;
    }
    PhPhysicsWriteBack result;
    physics->writeBack(result);
    const auto *resultCable =
        findDeformable(result, snapshot.deformables[0].deformableId);
    ASSERT_NE(resultCable, nullptr);
    ASSERT_EQ(resultCable->worldVertices.size(), 39u);
    for (const auto &vertex : resultCable->worldVertices)
      for (int axis = 0; axis < 3; ++axis)
        EXPECT_TRUE(std::isfinite(vertex[axis]));
    const DeformableBounds bounds = deformableBounds(*resultCable);
    EXPECT_GT(bounds.maximum.x() - bounds.minimum.x(),
              initialBounds.maximum.x() - initialBounds.minimum.x());
    EXPECT_LT(bounds.maximum.x() - bounds.minimum.x(), 5.0f);
    EXPECT_TRUE(stayedWrapped);
    EXPECT_LT(maximumCenterError, 0.35f);
    EXPECT_LT(maximumPlaneThickness, 0.25f);
    EXPECT_LT(maximumAngularSpeed, 20.0f);
    EXPECT_LT(maximumLateLinearSpeed, 0.1f);
    EXPECT_LT(maximumLatePulleySeparation - minimumLatePulleySeparation, 0.02f);
    ASSERT_GT(lateAngularSamples, 0);
    lateDrivenAngularSpeed /= static_cast<float>(lateAngularSamples);
    lateFollowerAngularSpeed /= static_cast<float>(lateAngularSamples);
    lateCableCirculationSpeed /= static_cast<float>(lateAngularSamples);
    latePulleySurfaceSpeed /= static_cast<float>(lateAngularSamples);
    lateSurfaceSlip /= static_cast<float>(lateAngularSamples);
    EXPECT_LT(maximumLateAxisAngle, 0.01f) << "maximum late hinge-axis error";
    EXPECT_GT(lateFollowerAngularSpeed, 0.7f * lateDrivenAngularSpeed)
        << "driven=" << lateDrivenAngularSpeed
        << " follower=" << lateFollowerAngularSpeed;
    EXPECT_LT(lateFollowerAngularSpeed, 1.3f * lateDrivenAngularSpeed)
        << "driven=" << lateDrivenAngularSpeed
        << " follower=" << lateFollowerAngularSpeed;
    EXPECT_LT(maximumLateAngularSpeedDifference, 0.5f)
        << "maximum instantaneous pulley speed difference";
    EXPECT_GT(lateCableCirculationSpeed, 0.7f * latePulleySurfaceSpeed)
        << "cable=" << lateCableCirculationSpeed
        << " pulley=" << latePulleySurfaceSpeed;
    EXPECT_LT(lateSurfaceSlip, 0.4f) << "cable=" << lateCableCirculationSpeed
                                     << " pulley=" << latePulleySurfaceSpeed;
    EXPECT_LT(maximumLateSurfaceSlip, 0.5f)
        << "maximum instantaneous cable/pulley slip";

    float finalMinimumPulleyX = std::numeric_limits<float>::max();
    float finalMaximumPulleyX = std::numeric_limits<float>::lowest();
    for (const auto *body : pulleyBodies) {
      const auto *moved = findBody(result, body->bodyId);
      ASSERT_NE(moved, nullptr);
      for (int axis = 0; axis < 3; ++axis)
        EXPECT_TRUE(std::isfinite(moved->worldTransform.position()[axis]));
      finalMinimumPulleyX =
          std::min(finalMinimumPulleyX, moved->worldTransform.position().x());
      finalMaximumPulleyX =
          std::max(finalMaximumPulleyX, moved->worldTransform.position().x());
    }
    EXPECT_GT(finalMaximumPulleyX - finalMinimumPulleyX, 1.45f);
    EXPECT_GT(maximumAngularSpeed, 1.0f);
  };

  PhMujocoProvider mujoco;
  simulate(mujoco);
#if defined(PH_TEST_JOLT)
  PhJoltProvider jolt;
  simulate(jolt);
#endif
#if defined(PH_TEST_BULLET)
  PhBulletProvider bullet;
  simulate(bullet);
#endif
}

TEST(PhantomMujocoImportTest,
     ImportsQuadraticMeshFlexWithoutGeneratedNodeBodies) {
  TempMjcfDirectory source;
  const std::string path = writeQuadraticTestScene(source);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_interp[0], 2);
  EXPECT_EQ(native->flex_nodenum[0], 27);
  EXPECT_EQ(native->flex_vertnum[0], 178);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);

  auto *softbodyNode = findDescendant(root, "softbody");
  ASSERT_NE(softbodyNode, nullptr);
  auto *deformable = softbodyNode->getComponent<PhDeformableComponent3d>();
  ASSERT_NE(deformable, nullptr);
  EXPECT_EQ(deformable->getDof(), PhPhysicsDeformableDof::Quadratic);
  EXPECT_EQ(deformable->getVertices().size(), 178u);
  EXPECT_EQ(deformable->getElements().size(), 1056u);
  EXPECT_NEAR(deformable->getMass(), 0.05f, 1e-6f);
  EXPECT_NEAR(deformable->getRadius(), 0.002f, 1e-7f);
  EXPECT_NEAR(deformable->getYoung(), 1000.0f, 1e-3f);
  EXPECT_NEAR(deformable->getPoisson(), 0.1f, 1e-6f);
  EXPECT_NEAR(deformable->getElasticDamping(), 0.0001f, 1e-8f);
  EXPECT_EQ(deformable->getElastic2d(), PhPhysicsDeformableElastic2d::None);

  auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  EXPECT_EQ(snapshot.bodies.size(), 2u)
      << "the 27 quadratic interpolation nodes are native implementation "
         "details";
  EXPECT_EQ(snapshot.deformables[0].dof, PhPhysicsDeformableDof::Quadratic);
  ASSERT_EQ(snapshot.joints.size(), 1u);
  ASSERT_EQ(snapshot.actuators.size(), 1u);

  PhScene3d reloaded;
  PhScene3dArchive::loadScene(reloaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);
  const auto reloadedSnapshot = reloaded.buildPhysicsSnapshot();
  ASSERT_EQ(reloadedSnapshot.deformables.size(), 1u);
  EXPECT_EQ(reloadedSnapshot.deformables[0].dof,
            PhPhysicsDeformableDof::Quadratic);

  snapshot.actuators[0].control = 0.25f;
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  PhPhysicsWriteBack initial;
  world->writeBack(initial);
  ASSERT_EQ(initial.deformables.size(), 1u)
      << "the portable scene must rebuild as a native quadratic Flex";
  ASSERT_EQ(initial.deformables[0].worldVertices.size(), 178u);
  const auto *initialPress = findBody(initial, snapshot.joints[0].bodyId);
  ASSERT_NE(initialPress, nullptr);

  for (int i = 0; i < 2000; ++i)
    world->step(0.0005);
  PhPhysicsWriteBack moved;
  world->writeBack(moved);
  const auto *movedPress = findBody(moved, snapshot.joints[0].bodyId);
  const auto *movedSoftbody =
      findDeformable(moved, snapshot.deformables[0].deformableId);
  ASSERT_NE(movedPress, nullptr);
  ASSERT_NE(movedSoftbody, nullptr);
  ASSERT_EQ(movedSoftbody->worldVertices.size(), 178u);
  EXPECT_LT(movedPress->worldTransform.position().y(),
            initialPress->worldTransform.position().y() - 0.05f);
  for (const auto &vertex : movedSoftbody->worldVertices)
    EXPECT_TRUE(std::isfinite(vertex.x()) && std::isfinite(vertex.y()) &&
                std::isfinite(vertex.z()));
}

#if defined(PH_TEST_JOLT) && defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, RadialSoftBoxFallsStablyAcrossBackends) {
  TempMjcfDirectory source;
  PhScene3d scene;
  auto *root = importMujocoScene(writeRadialSoftBoxTestScene(source));
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  ASSERT_EQ(snapshot.deformables[0].dof, PhPhysicsDeformableDof::Radial);
  std::set<std::pair<uint32_t, uint32_t>> uniqueEdges;
  const auto surface =
      phPhysicsDeformableSurfaceTriangles(snapshot.deformables[0]);
  for (size_t triangle = 0; triangle < surface.size(); triangle += 3) {
    const std::array<uint32_t, 3> vertices{
        surface[triangle],
        surface[triangle + 1],
        surface[triangle + 2],
    };
    for (size_t edge = 0; edge < vertices.size(); ++edge) {
      const uint32_t a = vertices[edge];
      const uint32_t b = vertices[(edge + 1) % vertices.size()];
      uniqueEdges.emplace(std::min(a, b), std::max(a, b));
    }
  }

  const auto simulate = [&](auto &provider) {
    SCOPED_TRACE(provider.name());
    auto physics = provider.createWorld(snapshot.world);
    ASSERT_NE(physics, nullptr);
    physics->rebuild(snapshot);
    PhPhysicsWriteBack initial;
    physics->writeBack(initial);
    const auto *initialBox =
        findDeformable(initial, snapshot.deformables[0].deformableId);
    ASSERT_NE(initialBox, nullptr);
    ASSERT_EQ(initialBox->worldVertices.size(), 219u);
    const DeformableBounds initialBounds = deformableBounds(*initialBox);
    const PhVector3f initialExtent =
        initialBounds.maximum - initialBounds.minimum;
    std::vector<float> restEdgeLengths;
    restEdgeLengths.reserve(uniqueEdges.size());
    for (const auto &[a, b] : uniqueEdges)
      restEdgeLengths.push_back(
          (initialBox->worldVertices[a] - initialBox->worldVertices[b]).norm());

    float lowestCenter = initialBounds.center.y();
    float earlyCenter = initialBounds.center.y();
    float maximumPreImpactEdgeStrain = 0.0f;
    float maximumEdgeStrain = 0.0f;
    float maximumHorizontalDrift = 0.0f;
    float maximumPreImpactHorizontalDrift = 0.0f;
    int maximumStrainFrame = -1;
    std::pair<uint32_t, uint32_t> maximumStrainEdge{};
    bool beforeImpact = true;
    for (int frame = 0; frame < 240; ++frame) {
      physics->syncFromScene(snapshot);
      physics->step(1.0 / 120.0);
      PhPhysicsWriteBack sample;
      physics->writeBack(sample);
      const auto *box =
          findDeformable(sample, snapshot.deformables[0].deformableId);
      ASSERT_NE(box, nullptr);
      ASSERT_EQ(box->worldVertices.size(), 219u);
      const DeformableBounds bounds = deformableBounds(*box);
      const PhVector2f horizontalOffset{
          bounds.center.x() - initialBounds.center.x(),
          bounds.center.z() - initialBounds.center.z(),
      };
      maximumHorizontalDrift =
          std::max(maximumHorizontalDrift, horizontalOffset.norm());
      lowestCenter = std::min(lowestCenter, bounds.center.y());
      if (frame == 23)
        earlyCenter = bounds.center.y();
      for (const auto &vertex : box->worldVertices)
        for (int axis = 0; axis < 3; ++axis)
          EXPECT_TRUE(std::isfinite(vertex[axis]));
      EXPECT_GT(bounds.minimum.y(), -0.1f);
      EXPECT_LT((bounds.maximum - bounds.minimum).maxCoeff(), 0.5f);
      beforeImpact = beforeImpact && bounds.minimum.y() > 0.35f;
      if (beforeImpact)
        maximumPreImpactHorizontalDrift =
            std::max(maximumPreImpactHorizontalDrift, horizontalOffset.norm());
      size_t edge = 0;
      for (const auto &[a, b] : uniqueEdges) {
        const float length =
            (box->worldVertices[a] - box->worldVertices[b]).norm();
        const float strain = std::abs(length / restEdgeLengths[edge] - 1.0f);
        maximumEdgeStrain = std::max(maximumEdgeStrain, strain);
        if (beforeImpact && strain > maximumPreImpactEdgeStrain) {
          maximumPreImpactEdgeStrain = strain;
          maximumStrainFrame = frame;
          maximumStrainEdge = {a, b};
        }
        ++edge;
      }
    }

    PhPhysicsWriteBack settled;
    physics->writeBack(settled);
    const auto *settledBox =
        findDeformable(settled, snapshot.deformables[0].deformableId);
    ASSERT_NE(settledBox, nullptr);
    const DeformableBounds settledBounds = deformableBounds(*settledBox);
    const PhVector3f settledExtent =
        settledBounds.maximum - settledBounds.minimum;
    EXPECT_LT(earlyCenter, initialBounds.center.y() - 0.1f);
    EXPECT_GT(earlyCenter, initialBounds.center.y() - 0.4f);
    EXPECT_LT(lowestCenter, initialBounds.center.y() - 0.5f);
    EXPECT_GT(settledBounds.minimum.y(), -0.05f);
    EXPECT_LT(maximumPreImpactEdgeStrain, 0.15f)
        << "frame " << maximumStrainFrame << ", edge "
        << maximumStrainEdge.first << '-' << maximumStrainEdge.second;
    EXPECT_LT(maximumEdgeStrain, 0.25f);
    EXPECT_LT(maximumPreImpactHorizontalDrift, 0.02f);
    EXPECT_LT(maximumHorizontalDrift, 0.1f);
    for (int axis = 0; axis < 3; ++axis) {
      EXPECT_GT(settledExtent[axis], 0.7f * initialExtent[axis]);
      EXPECT_LT(settledExtent[axis], 1.6f * initialExtent[axis]);
    }
  };

  PhMujocoProvider mujoco;
  PhJoltProvider jolt;
  PhBulletProvider bullet;
  simulate(mujoco);
  simulate(jolt);
  simulate(bullet);
}

TEST(PhantomMujocoImportTest,
     RadialFlexSphereRollsAndPreservesEdgeSolverAcrossBackends) {
  TempMjcfDirectory source;
  const std::string path = writeRadialFlexSphereTestScene(source);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_interp[0], 0);
  int flexEquality = -1;
  for (int equality = 0; equality < native->neq; ++equality)
    if (native->eq_type[equality] == mjEQ_FLEX &&
        native->eq_obj1id[equality] == 0) {
      flexEquality = equality;
      break;
    }
  ASSERT_GE(flexEquality, 0);
  EXPECT_FLOAT_EQ(native->eq_solref[mjNREF * flexEquality], 0.02);
  EXPECT_FLOAT_EQ(native->eq_solref[mjNREF * flexEquality + 1], 1.0);
  EXPECT_FLOAT_EQ(native->eq_solimp[mjNIMP * flexEquality], 0.0);
  EXPECT_FLOAT_EQ(native->eq_solimp[mjNIMP * flexEquality + 1], 0.9);
  EXPECT_FLOAT_EQ(native->eq_solimp[mjNIMP * flexEquality + 2], 0.01);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *radialNode = findDescendant(root, "radial");
  ASSERT_NE(radialNode, nullptr);
  auto *component = radialNode->getComponent<PhDeformableComponent3d>();
  ASSERT_NE(component, nullptr);
  EXPECT_EQ(component->getDof(), PhPhysicsDeformableDof::Radial);
  EXPECT_EQ(component->getEdgeSolref(), (std::array<float, 2>{0.02f, 1.0f}));
  EXPECT_EQ(component->getEdgeSolimp(),
            (std::array<float, 5>{0.0f, 0.9f, 0.01f, 0.5f, 2.0f}));

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  const auto &sphere = snapshot.deformables[0];
  ASSERT_EQ(sphere.dof, PhPhysicsDeformableDof::Radial);
  ASSERT_EQ(sphere.pins.size(), 1u);
  EXPECT_EQ(sphere.pins[0].vertex, 0u);
  EXPECT_EQ(sphere.edgeSolref, component->getEdgeSolref());
  EXPECT_EQ(sphere.edgeSolimp, component->getEdgeSolimp());

  PhScene3d reloaded;
  PhScene3dArchive::loadScene(reloaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);
  const auto reloadedSnapshot = reloaded.buildPhysicsSnapshot();
  ASSERT_EQ(reloadedSnapshot.deformables.size(), 1u);
  EXPECT_EQ(reloadedSnapshot.deformables[0].edgeSolref, sphere.edgeSolref);
  EXPECT_EQ(reloadedSnapshot.deformables[0].edgeSolimp, sphere.edgeSolimp);

  std::set<std::pair<uint32_t, uint32_t>> uniqueEdges;
  const auto surface = phPhysicsDeformableSurfaceTriangles(sphere);
  for (size_t triangle = 0; triangle < surface.size(); triangle += 3)
    for (size_t edge = 0; edge < 3; ++edge) {
      const uint32_t a = surface[triangle + edge];
      const uint32_t b = surface[triangle + (edge + 1) % 3];
      uniqueEdges.emplace(std::min(a, b), std::max(a, b));
    }
  ASSERT_FALSE(uniqueEdges.empty());

  struct StaticBox {
    PhTransformf worldTransform;
    PhVector3f halfExtents;
  };
  std::vector<StaticBox> staticBoxes;
  for (const auto &collider : snapshot.colliders) {
    const auto shape =
        std::ranges::find_if(snapshot.shapes, [&](const auto &value) {
          return value.shapeId == collider.shapeId;
        });
    const auto body =
        std::ranges::find_if(snapshot.bodies, [&](const auto &value) {
          return value.bodyId == collider.bodyId;
        });
    if (shape == snapshot.shapes.end() || body == snapshot.bodies.end() ||
        shape->type != PhCollisionShapeType::Box ||
        body->motion != PhPhysicsBodyMotion::Static)
      continue;
    staticBoxes.push_back(
        {body->worldTransform * collider.localTransform,
         shape->halfExtents +
             PhVector3f(sphere.radius, sphere.radius, sphere.radius)});
  }
  ASSERT_EQ(staticBoxes.size(), 2u);

  const auto simulate = [&](auto &provider) {
    SCOPED_TRACE(provider.name());
    auto physics = provider.createWorld(snapshot.world);
    ASSERT_NE(physics, nullptr);
    physics->rebuild(snapshot);
    PhPhysicsWriteBack initial;
    physics->writeBack(initial);
    const auto *initialSphere = findDeformable(initial, sphere.deformableId);
    ASSERT_NE(initialSphere, nullptr);
    const DeformableBounds initialBounds = deformableBounds(*initialSphere);
    const PhVector3f initialExtent =
        initialBounds.maximum - initialBounds.minimum;
    std::vector<float> restEdgeLengths;
    restEdgeLengths.reserve(uniqueEdges.size());
    for (const auto &[a, b] : uniqueEdges)
      restEdgeLengths.push_back(
          (initialSphere->worldVertices[a] - initialSphere->worldVertices[b])
              .norm());

    float lowestCenter = initialBounds.center.y();
    float maximumEdgeStrain = 0.0f;
    float maximumDownhillTravel = 0.0f;
    float maximumLateralTravel = 0.0f;
    float maximumPostStopTravel = 0.0f;
    float maximumBoxPenetration = 0.0f;
    float minimumExtentRatio = 1.0f;
    float maximumExtentRatio = 1.0f;
    bool reachedStop = false;
    PhVector3f stopCenter = initialBounds.center;
    for (int frame = 0; frame < 720; ++frame) {
      physics->syncFromScene(snapshot);
      physics->step(1.0 / 120.0);
      PhPhysicsWriteBack sample;
      physics->writeBack(sample);
      const auto *current = findDeformable(sample, sphere.deformableId);
      ASSERT_NE(current, nullptr);
      const DeformableBounds bounds = deformableBounds(*current);
      lowestCenter = std::min(lowestCenter, bounds.center.y());
      const float downhillTravel = bounds.center.x() - initialBounds.center.x();
      maximumDownhillTravel = std::max(maximumDownhillTravel, downhillTravel);
      maximumLateralTravel =
          std::max(maximumLateralTravel,
                   std::abs(bounds.center.z() - initialBounds.center.z()));
      if (!reachedStop && downhillTravel > 0.8f) {
        reachedStop = true;
        stopCenter = bounds.center;
      } else if (reachedStop) {
        const PhVector2f postStopTravel{bounds.center.x() - stopCenter.x(),
                                        bounds.center.z() - stopCenter.z()};
        maximumPostStopTravel =
            std::max(maximumPostStopTravel, postStopTravel.norm());
      }
      const PhVector3f extent = bounds.maximum - bounds.minimum;
      const PhVector3f extentRatio = extent.cwiseQuotient(initialExtent);
      minimumExtentRatio = std::min(minimumExtentRatio, extentRatio.minCoeff());
      maximumExtentRatio = std::max(maximumExtentRatio, extentRatio.maxCoeff());
      for (const auto &vertex : current->worldVertices)
        for (const auto &box : staticBoxes) {
          const PhVector3f local = box.worldTransform.worldToLocal(vertex);
          const PhVector3f clearance =
              box.halfExtents - PhVector3f(std::abs(local.x()),
                                           std::abs(local.y()),
                                           std::abs(local.z()));
          if (clearance.minCoeff() > 0.0f)
            maximumBoxPenetration =
                std::max(maximumBoxPenetration, clearance.minCoeff());
        }
      size_t edgeIndex = 0;
      for (const auto &[a, b] : uniqueEdges) {
        const float length =
            (current->worldVertices[a] - current->worldVertices[b]).norm();
        maximumEdgeStrain =
            std::max(maximumEdgeStrain,
                     std::abs(length / restEdgeLengths[edgeIndex] - 1.0f));
        ++edgeIndex;
      }
    }

    EXPECT_LT(lowestCenter, initialBounds.center.y() - 0.25f);
    EXPECT_GT(maximumDownhillTravel, 0.1f);
    EXPECT_LT(maximumDownhillTravel, 1.5f);
    EXPECT_TRUE(reachedStop);
    EXPECT_LT(maximumLateralTravel, 0.3f);
    EXPECT_LT(maximumPostStopTravel, 0.6f);
    if (provider.name() == "Bullet")
      EXPECT_LT(maximumBoxPenetration, 0.002f);
    EXPECT_GT(minimumExtentRatio, 0.75f);
    EXPECT_LT(maximumExtentRatio, 1.25f);
    EXPECT_LT(maximumEdgeStrain, 0.3f);
  };

  PhMujocoProvider mujoco;
  PhJoltProvider jolt;
  PhBulletProvider bullet;
  simulate(mujoco);
  simulate(jolt);
  simulate(bullet);
}

TEST(PhantomMujocoImportTest,
     TrilinearFlexSpheresRetainDistinctElasticityAndRollAcrossBackends) {
  TempMjcfDirectory source;
  const std::string path = writeTrilinearFlexSpheresTestScene(source);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 2);
  EXPECT_EQ(native->flex_interp[0], 1);
  EXPECT_EQ(native->flex_interp[1], 1);
  EXPECT_FLOAT_EQ(native->flex_solref[mjNREF], -5000.0);
  EXPECT_FLOAT_EQ(native->flex_solref[mjNREF + 1], -10.0);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *softNode = findDescendant(root, "soft");
  auto *rubberNode = findDescendant(root, "rubber");
  ASSERT_NE(softNode, nullptr);
  ASSERT_NE(rubberNode, nullptr);
  auto *soft = softNode->getComponent<PhDeformableComponent3d>();
  auto *rubber = rubberNode->getComponent<PhDeformableComponent3d>();
  ASSERT_NE(soft, nullptr);
  ASSERT_NE(rubber, nullptr);
  EXPECT_EQ(soft->getDof(), PhPhysicsDeformableDof::Trilinear);
  EXPECT_EQ(rubber->getDof(), PhPhysicsDeformableDof::Trilinear);
  EXPECT_FLOAT_EQ(soft->getYoung(), 1000.0f);
  EXPECT_FLOAT_EQ(soft->getPoisson(), 0.49f);
  EXPECT_FLOAT_EQ(soft->getElasticDamping(), 0.1f);
  EXPECT_FLOAT_EQ(rubber->getYoung(), 10000.0f);
  EXPECT_FLOAT_EQ(rubber->getPoisson(), 0.4f);
  EXPECT_FLOAT_EQ(rubber->getElasticDamping(), 0.003f);
  EXPECT_EQ(rubber->getContactSolref(),
            (std::array<float, 2>{-5000.0f, -10.0f}));

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 2u);
  const auto findDesc = [&](const std::string &id) {
    return std::ranges::find_if(snapshot.deformables, [&](const auto &value) {
      return value.deformableId == id;
    });
  };
  const auto softDesc = findDesc(soft->getId());
  const auto rubberDesc = findDesc(rubber->getId());
  ASSERT_NE(softDesc, snapshot.deformables.end());
  ASSERT_NE(rubberDesc, snapshot.deformables.end());
  EXPECT_EQ(rubberDesc->contactSolref, rubber->getContactSolref());
  const std::array<const PhPhysicsDeformableDesc *, 2> descriptions{
      &*softDesc, &*rubberDesc};
  std::array<std::vector<std::pair<uint32_t, uint32_t>>, 2> surfaceEdges;
  for (size_t index = 0; index < descriptions.size(); ++index) {
    std::set<std::pair<uint32_t, uint32_t>> uniqueEdges;
    const auto surface =
        phPhysicsDeformableSurfaceTriangles(*descriptions[index]);
    for (size_t triangle = 0; triangle < surface.size(); triangle += 3)
      for (size_t edge = 0; edge < 3; ++edge) {
        const uint32_t a = surface[triangle + edge];
        const uint32_t b = surface[triangle + (edge + 1) % 3];
        uniqueEdges.emplace(std::min(a, b), std::max(a, b));
      }
    surfaceEdges[index].assign(uniqueEdges.begin(), uniqueEdges.end());
    ASSERT_FALSE(surfaceEdges[index].empty());
  }

  const auto simulate = [&](auto &provider) {
    SCOPED_TRACE(provider.name());
    auto physics = provider.createWorld(snapshot.world);
    ASSERT_NE(physics, nullptr);
    physics->rebuild(snapshot);
    PhPhysicsWriteBack initial;
    physics->writeBack(initial);
    std::array<DeformableBounds, 2> initialBounds{};
    std::array<std::vector<float>, 2> restEdgeLengths;
    std::array<std::vector<float>, 2> previousEdgeLengths;
    for (size_t index = 0; index < descriptions.size(); ++index) {
      const auto *state =
          findDeformable(initial, descriptions[index]->deformableId);
      ASSERT_NE(state, nullptr);
      initialBounds[index] = deformableBounds(*state);
      restEdgeLengths[index].reserve(surfaceEdges[index].size());
      for (const auto &[a, b] : surfaceEdges[index])
        restEdgeLengths[index].push_back(
            (state->worldVertices[a] - state->worldVertices[b]).norm());
      previousEdgeLengths[index] = restEdgeLengths[index];
    }

    std::array<float, 2> lowestCenter{initialBounds[0].center.y(),
                                      initialBounds[1].center.y()};
    std::array<float, 2> maximumDownhillTravel{};
    std::array<float, 2> maximumLateralTravel{};
    std::array<float, 2> minimumExtentRatio{1.0f, 1.0f};
    std::array<float, 2> maximumExtentRatio{1.0f, 1.0f};
    std::array<float, 2> maximumSurfaceEdgeStrain{};
    std::array<float, 2> maximumLateEdgeStep{};
    for (int frame = 0; frame < 720; ++frame) {
      physics->syncFromScene(snapshot);
      physics->step(1.0 / 120.0);
      PhPhysicsWriteBack sample;
      physics->writeBack(sample);
      for (size_t index = 0; index < descriptions.size(); ++index) {
        const auto *current =
            findDeformable(sample, descriptions[index]->deformableId);
        ASSERT_NE(current, nullptr);
        const DeformableBounds bounds = deformableBounds(*current);
        lowestCenter[index] = std::min(lowestCenter[index], bounds.center.y());
        maximumDownhillTravel[index] =
            std::max(maximumDownhillTravel[index],
                     bounds.center.x() - initialBounds[index].center.x());
        maximumLateralTravel[index] = std::max(
            maximumLateralTravel[index],
            std::abs(bounds.center.z() - initialBounds[index].center.z()));
        const PhVector3f initialExtent =
            initialBounds[index].maximum - initialBounds[index].minimum;
        const PhVector3f extentRatio =
            (bounds.maximum - bounds.minimum).cwiseQuotient(initialExtent);
        minimumExtentRatio[index] =
            std::min(minimumExtentRatio[index], extentRatio.minCoeff());
        maximumExtentRatio[index] =
            std::max(maximumExtentRatio[index], extentRatio.maxCoeff());
        for (size_t edge = 0; edge < surfaceEdges[index].size(); ++edge) {
          const auto [a, b] = surfaceEdges[index][edge];
          const float length =
              (current->worldVertices[a] - current->worldVertices[b]).norm();
          maximumSurfaceEdgeStrain[index] =
              std::max(maximumSurfaceEdgeStrain[index],
                       std::abs(length / restEdgeLengths[index][edge] - 1.0f));
          if (frame >= 360)
            maximumLateEdgeStep[index] =
                std::max(maximumLateEdgeStep[index],
                         std::abs(length - previousEdgeLengths[index][edge]) /
                             restEdgeLengths[index][edge]);
          previousEdgeLengths[index][edge] = length;
        }
        for (const auto &vertex : current->worldVertices)
          EXPECT_TRUE(std::isfinite(vertex.x()) && std::isfinite(vertex.y()) &&
                      std::isfinite(vertex.z()));
      }
    }

    for (size_t index = 0; index < descriptions.size(); ++index) {
      SCOPED_TRACE(index == 0 ? "soft" : "rubber");
      EXPECT_LT(lowestCenter[index], initialBounds[index].center.y() - 0.25f);
      EXPECT_GT(maximumDownhillTravel[index], 0.1f);
      EXPECT_LT(maximumDownhillTravel[index], 1.7f);
      EXPECT_LT(maximumLateralTravel[index], 0.35f);
      EXPECT_GT(minimumExtentRatio[index], 0.5f);
      EXPECT_LT(maximumExtentRatio[index], 1.6f);
      EXPECT_LT(maximumSurfaceEdgeStrain[index], 0.6f);
      if (provider.name() == "Jolt" && index == 1)
        EXPECT_LT(maximumLateEdgeStep[index], 0.01f);
    }
    EXPECT_LT(minimumExtentRatio[0], minimumExtentRatio[1] - 0.005f)
        << "soft and rubber lost their authored stiffness difference";
  };

  PhMujocoProvider mujoco;
  PhJoltProvider jolt;
  PhBulletProvider bullet;
  simulate(mujoco);
  simulate(jolt);
  simulate(bullet);
}

TEST(PhantomMujocoImportTest,
     ImportsPassiveFullFlexSphereContactAcrossBackends) {
  TempMjcfDirectory source;
  const std::string path = writeFullFlexSphereTestScene(source, true);

  char error[1024]{};
  std::unique_ptr<mjModel, decltype(&mj_deleteModel)> native(
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error)), &mj_deleteModel);
  ASSERT_NE(native, nullptr) << error;
  ASSERT_EQ(native->nflex, 1);
  EXPECT_EQ(native->flex_passive[0], 1);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  auto *sphereNode = findDescendant(root, "slow");
  ASSERT_NE(sphereNode, nullptr);
  auto *deformable = sphereNode->getComponent<PhDeformableComponent3d>();
  ASSERT_NE(deformable, nullptr);
  EXPECT_TRUE(deformable->getPassiveContact());

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  EXPECT_TRUE(snapshot.deformables[0].passiveContact);

  const auto simulate = [&](auto &provider) {
    SCOPED_TRACE(provider.name());
    auto physics = provider.createWorld(snapshot.world);
    ASSERT_NE(physics, nullptr);
    physics->rebuild(snapshot);
    PhPhysicsWriteBack initial;
    physics->writeBack(initial);
    const auto *initialSphere =
        findDeformable(initial, snapshot.deformables[0].deformableId);
    ASSERT_NE(initialSphere, nullptr);
    const DeformableBounds initialBounds = deformableBounds(*initialSphere);
    const PhVector3f initialExtent =
        initialBounds.maximum - initialBounds.minimum;

    PhPhysicsWriteBack sample;
    float maximumDownhillTravel = 0.0f;
    float maximumLateralTravel = 0.0f;
    float maximumPostStopTravel = 0.0f;
    bool reachedStop = false;
    PhVector3f stopCenter = initialBounds.center;
    for (int frame = 0; frame < 720; ++frame) {
      physics->syncFromScene(snapshot);
      physics->step(1.0 / 120.0);
      sample = {};
      physics->writeBack(sample);
      const auto *current =
          findDeformable(sample, snapshot.deformables[0].deformableId);
      ASSERT_NE(current, nullptr);
      const DeformableBounds currentBounds = deformableBounds(*current);
      const float downhillTravel =
          currentBounds.center.x() - initialBounds.center.x();
      maximumDownhillTravel = std::max(maximumDownhillTravel, downhillTravel);
      maximumLateralTravel =
          std::max(maximumLateralTravel, std::abs(currentBounds.center.z() -
                                                  initialBounds.center.z()));
      if (!reachedStop && downhillTravel > 0.8f) {
        reachedStop = true;
        stopCenter = currentBounds.center;
      } else if (reachedStop) {
        const PhVector2f postStopTravel{
            currentBounds.center.x() - stopCenter.x(),
            currentBounds.center.z() - stopCenter.z()};
        maximumPostStopTravel =
            std::max(maximumPostStopTravel, postStopTravel.norm());
      }
    }
    const auto *moved =
        findDeformable(sample, snapshot.deformables[0].deformableId);
    ASSERT_NE(moved, nullptr);
    const DeformableBounds bounds = deformableBounds(*moved);
    const PhVector3f extentRatio =
        (bounds.maximum - bounds.minimum).cwiseQuotient(initialExtent);
    EXPECT_LT(bounds.center.y(), initialBounds.center.y() - 0.2f);
    EXPECT_GT(bounds.center.x(), initialBounds.center.x() + 0.05f);
    EXPECT_TRUE(reachedStop);
    EXPECT_LT(maximumDownhillTravel, 1.5f);
    EXPECT_LT(maximumLateralTravel, 0.3f);
    EXPECT_LT(maximumPostStopTravel, 0.6f);
    EXPECT_GT(extentRatio.minCoeff(), 0.75f);
    EXPECT_LT(extentRatio.maxCoeff(), 1.25f);
    for (const auto &vertex : moved->worldVertices)
      EXPECT_TRUE(std::isfinite(vertex.x()) && std::isfinite(vertex.y()) &&
                  std::isfinite(vertex.z()));
  };

  PhMujocoProvider mujoco;
  PhJoltProvider jolt;
  PhBulletProvider bullet;
  simulate(mujoco);
  simulate(jolt);
  simulate(bullet);
}

TEST(PhantomMujocoImportTest,
     FullFlexSphereRollsWithoutLosingItsSurfaceAcrossBackends) {
  TempMjcfDirectory source;
  PhScene3d scene;
  auto *root = importMujocoScene(writeFullFlexSphereTestScene(source));
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  const auto &sphere = snapshot.deformables[0];
  ASSERT_EQ(sphere.dimension, 3);
  ASSERT_EQ(sphere.equality, PhPhysicsDeformableEquality::Edge);
  ASSERT_GT(sphere.vertices.size(), 100u);

  std::set<std::pair<uint32_t, uint32_t>> uniqueEdges;
  const auto surface = phPhysicsDeformableSurfaceTriangles(sphere);
  for (size_t triangle = 0; triangle < surface.size(); triangle += 3) {
    for (size_t edge = 0; edge < 3; ++edge) {
      const uint32_t a = surface[triangle + edge];
      const uint32_t b = surface[triangle + (edge + 1) % 3];
      uniqueEdges.emplace(std::min(a, b), std::max(a, b));
    }
  }
  ASSERT_FALSE(uniqueEdges.empty());

  const auto simulate = [&](auto &provider) {
    SCOPED_TRACE(provider.name());
    auto physics = provider.createWorld(snapshot.world);
    ASSERT_NE(physics, nullptr);
    physics->rebuild(snapshot);
    const auto rampHeight = [&](float x) {
      PhPhysicsRaycastQuery query;
      query.origin = {x, 2.0f, 0.0f};
      query.direction = {0.0f, -1.0f, 0.0f};
      query.distance = 4.0f;
      const auto hit = physics->raycast(query);
      EXPECT_TRUE(hit.hit);
      return hit.closest.position.y();
    };
    EXPECT_GT(rampHeight(-1.0f), rampHeight(0.8f));
    PhPhysicsWriteBack initial;
    physics->writeBack(initial);
    const auto *initialSphere = findDeformable(initial, sphere.deformableId);
    ASSERT_NE(initialSphere, nullptr);
    const DeformableBounds initialBounds = deformableBounds(*initialSphere);
    const PhVector3f initialExtent =
        initialBounds.maximum - initialBounds.minimum;
    std::vector<float> restEdgeLengths;
    restEdgeLengths.reserve(uniqueEdges.size());
    for (const auto &[a, b] : uniqueEdges)
      restEdgeLengths.push_back(
          (initialSphere->worldVertices[a] - initialSphere->worldVertices[b])
              .norm());

    float lowestCenter = initialBounds.center.y();
    float maximumSurfaceEdgeStrain = 0.0f;
    float minimumExtentRatio = 1.0f;
    float maximumExtentRatio = 1.0f;
    float maximumDownhillTravel = 0.0f;
    float maximumUphillTravel = 0.0f;
    float maximumDownhillSpeed = 0.0f;
    float maximumLateralTravel = 0.0f;
    float maximumPostStopTravel = 0.0f;
    bool reachedStop = false;
    PhVector3f stopCenter = initialBounds.center;
    PhVector3f previousCenter = initialBounds.center;
    for (int frame = 0; frame < 720; ++frame) {
      physics->syncFromScene(snapshot);
      physics->step(1.0 / 120.0);
      PhPhysicsWriteBack sample;
      physics->writeBack(sample);
      const auto *current = findDeformable(sample, sphere.deformableId);
      ASSERT_NE(current, nullptr);
      const DeformableBounds bounds = deformableBounds(*current);
      lowestCenter = std::min(lowestCenter, bounds.center.y());
      maximumDownhillSpeed =
          std::max(maximumDownhillSpeed,
                   (bounds.center.x() - previousCenter.x()) * 120.0f);
      previousCenter = bounds.center;
      const float xTravel = bounds.center.x() - initialBounds.center.x();
      maximumDownhillTravel = std::max(maximumDownhillTravel, xTravel);
      maximumUphillTravel = std::max(maximumUphillTravel, -xTravel);
      maximumLateralTravel =
          std::max(maximumLateralTravel,
                   std::abs(bounds.center.z() - initialBounds.center.z()));
      if (!reachedStop && xTravel > 0.8f) {
        reachedStop = true;
        stopCenter = bounds.center;
      } else if (reachedStop) {
        const PhVector2f postStopTravel{bounds.center.x() - stopCenter.x(),
                                        bounds.center.z() - stopCenter.z()};
        maximumPostStopTravel =
            std::max(maximumPostStopTravel, postStopTravel.norm());
      }
      const PhVector3f extent = bounds.maximum - bounds.minimum;
      const PhVector3f extentRatio = extent.cwiseQuotient(initialExtent);
      minimumExtentRatio = std::min(minimumExtentRatio, extentRatio.minCoeff());
      maximumExtentRatio = std::max(maximumExtentRatio, extentRatio.maxCoeff());
      size_t edge = 0;
      for (const auto &[a, b] : uniqueEdges) {
        const float length =
            (current->worldVertices[a] - current->worldVertices[b]).norm();
        maximumSurfaceEdgeStrain =
            std::max(maximumSurfaceEdgeStrain,
                     std::abs(length / restEdgeLengths[edge] - 1.0f));
        ++edge;
      }
    }

    EXPECT_LT(lowestCenter, initialBounds.center.y() - 0.25f);
    EXPECT_GT(maximumDownhillTravel, 0.1f);
    EXPECT_LT(maximumDownhillTravel, 1.5f);
    EXPECT_LT(maximumUphillTravel, 0.05f);
    EXPECT_LT(maximumDownhillSpeed, 3.0f);
    EXPECT_TRUE(reachedStop);
    EXPECT_LT(maximumLateralTravel, 0.3f);
    EXPECT_LT(maximumPostStopTravel, 0.6f);
    EXPECT_GT(minimumExtentRatio, 0.9f);
    EXPECT_LT(maximumExtentRatio, 1.1f);
    EXPECT_LT(maximumSurfaceEdgeStrain, 0.2f);
  };

  PhMujocoProvider mujoco;
  PhJoltProvider jolt;
  PhBulletProvider bullet;
  simulate(mujoco);
  simulate(jolt);
  simulate(bullet);
}

void expectInterpolatedGridRetainsShapeAndRebounds(
    const std::string &path, PhPhysicsDeformableDof expectedDof,
    float expectedDamping) {
  PhScene3d scene;
  auto *root = importMujocoScene(path);
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  ASSERT_EQ(snapshot.deformables[0].dof, expectedDof);
  ASSERT_EQ(snapshot.deformables[0].dimension, 3);
  ASSERT_EQ(snapshot.deformables[0].vertices.size(), 512u);
  EXPECT_NEAR(snapshot.deformables[0].elasticDamping, expectedDamping, 1.0e-6f);

  const auto capsuleBody =
      std::ranges::find_if(snapshot.bodies, [](const auto &body) {
        return body.motion == PhPhysicsBodyMotion::Kinematic;
      });
  ASSERT_NE(capsuleBody, snapshot.bodies.end());
  const auto capsuleCollider =
      std::ranges::find_if(snapshot.colliders, [&](const auto &collider) {
        return collider.bodyId == capsuleBody->bodyId;
      });
  ASSERT_NE(capsuleCollider, snapshot.colliders.end());
  const auto capsuleShape =
      std::ranges::find_if(snapshot.shapes, [&](const auto &shape) {
        return shape.shapeId == capsuleCollider->shapeId;
      });
  ASSERT_NE(capsuleShape, snapshot.shapes.end());
  ASSERT_EQ(capsuleShape->type, PhCollisionShapeType::Capsule);
  const PhMatrix4f capsuleMatrix = capsuleBody->worldTransform.toMatrix() *
                                   capsuleCollider->localTransform.toMatrix();
  const PhVector4f capsuleCenter4(capsuleMatrix *
                                  PhVector4f(0.0f, 0.0f, 0.0f, 1.0f));
  const PhVector4f capsuleAxis4(capsuleMatrix *
                                PhVector4f(0.0f, 1.0f, 0.0f, 0.0f));
  const PhVector3f capsuleCenter{capsuleCenter4.x(), capsuleCenter4.y(),
                                 capsuleCenter4.z()};
  const PhVector3f capsuleAxis =
      PhVector3f(capsuleAxis4.x(), capsuleAxis4.y(), capsuleAxis4.z())
          .normalized();
  const float capsuleHalfSegment =
      std::max(0.0f, 0.5f * capsuleShape->height - capsuleShape->radius);
  const PhVector3f capsuleStart =
      capsuleCenter - capsuleHalfSegment * capsuleAxis;
  const PhVector3f capsuleSegment = 2.0f * capsuleHalfSegment * capsuleAxis;
  const float capsuleSegmentSquared = capsuleSegment.squaredNorm();
  std::set<uint32_t> surfaceVertices;
  for (uint32_t vertex :
       phPhysicsDeformableSurfaceTriangles(snapshot.deformables[0]))
    surfaceVertices.insert(vertex);

  struct Result {
    float initialExtent = 0.0f;
    float minimumExtent = std::numeric_limits<float>::max();
    float maximumUpwardSpeed = 0.0f;
    float maximumLateralTravel = 0.0f;
    float maximumSpan = 0.0f;
    float maximumCapsulePenetration = 0.0f;
  };
  const auto simulate = [&](auto &provider) {
    SCOPED_TRACE(provider.name());
    Result result;
    auto physics = provider.createWorld(snapshot.world);
    if (!physics) {
      ADD_FAILURE() << "failed to create physics world";
      return result;
    }
    physics->rebuild(snapshot);
    PhPhysicsWriteBack initial;
    physics->writeBack(initial);
    const auto *initialBody =
        findDeformable(initial, snapshot.deformables[0].deformableId);
    if (!initialBody) {
      ADD_FAILURE() << "missing initial deformable";
      return result;
    }
    const auto initialBounds = deformableBounds(*initialBody);
    result.initialExtent =
        initialBounds.maximum.y() - initialBounds.minimum.y();
    float previousCenter = initialBounds.center.y();
    bool descended = false;
    for (int frame = 0; frame < 300; ++frame) {
      physics->syncFromScene(snapshot);
      physics->step(1.0 / 60.0);
      PhPhysicsWriteBack sample;
      physics->writeBack(sample);
      const auto *body =
          findDeformable(sample, snapshot.deformables[0].deformableId);
      if (!body) {
        ADD_FAILURE() << "missing deformable writeback";
        break;
      }
      const auto bounds = deformableBounds(*body);
      const float extent = bounds.maximum.y() - bounds.minimum.y();
      result.maximumLateralTravel =
          std::max(result.maximumLateralTravel,
                   std::hypot(bounds.center.x() - initialBounds.center.x(),
                              bounds.center.z() - initialBounds.center.z()));
      result.maximumSpan = std::max(
          result.maximumSpan, (bounds.maximum - bounds.minimum).maxCoeff());
      for (uint32_t vertex : surfaceVertices) {
        if (vertex >= body->worldVertices.size()) {
          ADD_FAILURE() << "surface vertex index exceeds writeback topology";
          continue;
        }
        float fraction = 0.0f;
        if (capsuleSegmentSquared > 1.0e-8f)
          fraction = std::clamp(
              (body->worldVertices[vertex] - capsuleStart).dot(capsuleSegment) /
                  capsuleSegmentSquared,
              0.0f, 1.0f);
        const PhVector3f closest = capsuleStart + fraction * capsuleSegment;
        result.maximumCapsulePenetration =
            std::max(result.maximumCapsulePenetration,
                     capsuleShape->radius + snapshot.deformables[0].radius -
                         (body->worldVertices[vertex] - closest).norm());
      }
      const float verticalSpeed = 60.0f * (bounds.center.y() - previousCenter);
      previousCenter = bounds.center.y();
      descended = descended || verticalSpeed < -0.5f;
      if (descended && bounds.minimum.y() < 0.15f) {
        result.minimumExtent = std::min(result.minimumExtent, extent);
        result.maximumUpwardSpeed =
            std::max(result.maximumUpwardSpeed, verticalSpeed);
      }
    }
    return result;
  };

  PhMujocoProvider mujocoProvider;
  PhJoltProvider joltProvider;
  PhBulletProvider bulletProvider;
  const Result mujoco = simulate(mujocoProvider);
  const Result jolt = simulate(joltProvider);
  const Result bullet = simulate(bulletProvider);
  const float referenceExtent =
      std::min(mujoco.minimumExtent, jolt.minimumExtent);
  const float referenceRebound =
      std::min(mujoco.maximumUpwardSpeed, jolt.maximumUpwardSpeed);
  const auto expectStable = [](const Result &result, const char *backend) {
    SCOPED_TRACE(backend);
    EXPECT_TRUE(std::isfinite(result.minimumExtent));
    EXPECT_GT(result.minimumExtent, 0.05f);
    EXPECT_LT(result.maximumLateralTravel, 4.0f);
    EXPECT_LT(result.maximumSpan, 1.2f);
  };
  expectStable(mujoco, "MuJoCo");
  expectStable(jolt, "Jolt");
  expectStable(bullet, "Bullet");
  EXPECT_LT(bullet.maximumCapsulePenetration, 0.005f);
  EXPECT_GT(bullet.minimumExtent, 0.8f * referenceExtent)
      << "minimum extents: mujoco=" << mujoco.minimumExtent
      << " jolt=" << jolt.minimumExtent << " bullet=" << bullet.minimumExtent;
  EXPECT_GT(bullet.maximumUpwardSpeed, 0.65f * referenceRebound)
      << "maximum upward speeds: mujoco=" << mujoco.maximumUpwardSpeed
      << " jolt=" << jolt.maximumUpwardSpeed
      << " bullet=" << bullet.maximumUpwardSpeed;
}

TEST(PhantomMujocoImportTest,
     QuadraticGridRetainsShapeAndReboundsAcrossBackends) {
  TempMjcfDirectory source;
  expectInterpolatedGridRetainsShapeAndRebounds(
      writeQuadraticGridTestScene(source), PhPhysicsDeformableDof::Quadratic,
      0.0001f);
}

TEST(PhantomMujocoImportTest,
     TrilinearGridRetainsShapeAndReboundsAcrossBackends) {
  TempMjcfDirectory source;
  expectInterpolatedGridRetainsShapeAndRebounds(
      writeTrilinearGridTestScene(source), PhPhysicsDeformableDof::Trilinear,
      0.01f);
}
#endif

#if defined(PH_TEST_JOLT)
TEST(PhantomMujocoImportTest, JoltPressesImportedTrilinearMesh) {
  PhJoltProvider provider;
  expectTrilinearPressWorks(provider, false, false);
}
#endif

#if defined(PH_TEST_BULLET)
TEST(PhantomMujocoImportTest, BulletPressesImportedTrilinearMesh) {
  PhBulletProvider provider;
  expectTrilinearPressWorks(provider, true, true);
}
#endif

TEST(PhantomMujocoImportTest, RebuiltBasketMatchesNativeFlexDynamics) {
  constexpr const char *kBasketMjcf = R"MJCF(
<mujoco model="basket">
  <compiler autolimits="true"/>
  <option solver="CG" tolerance="1e-6" timestep=".001"/>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" condim="1"/>
    <flexcomp type="box" count="8 8 8" spacing=".1 .1 .1" pos="0 0 1"
              radius=".01" name="box" dim="2" mass=".25">
      <contact condim="3" solref=".01 1" solimp=".95 .99 .0001"
               selfcollide="none"/>
      <edge equality="true" damping="1"/>
      <elasticity young="6e6" poisson=".2" thickness=".008"
                  elastic2d="bend" damping="1e-5"/>
    </flexcomp>
    <body name="ball" pos="0 0 1.8">
      <freejoint/>
      <geom type="sphere" size=".1" mass=".03"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kBasketMjcf);
  char error[1024] = {};
  mjModel *nativeModel =
      mj_loadXML(path.c_str(), nullptr, error, sizeof(error));
  ASSERT_NE(nativeModel, nullptr) << error;
  mjData *nativeData = mj_makeData(nativeModel);
  ASSERT_NE(nativeData, nullptr);
  for (int i = 0; i < 2000; ++i)
    mj_step(nativeModel, nativeData);
  const int nativeBallId = mj_name2id(nativeModel, mjOBJ_BODY, "ball");
  ASSERT_GE(nativeBallId, 0);
  const float nativeBallY =
      static_cast<float>(nativeData->xpos[3 * nativeBallId + 2]);
  std::vector<PhVector3f> nativeFlexVertices;
  const int nativeFlexAddress = nativeModel->flex_vertadr[0];
  const int nativeFlexCount = nativeModel->flex_vertnum[0];
  nativeFlexVertices.reserve(static_cast<size_t>(nativeFlexCount));
  for (int i = 0; i < nativeFlexCount; ++i) {
    const mjtNum *p = nativeData->flexvert_xpos + 3 * (nativeFlexAddress + i);
    nativeFlexVertices.emplace_back(static_cast<float>(p[0]),
                                    static_cast<float>(p[2]),
                                    static_cast<float>(-p[1]));
  }
  mj_deleteData(nativeData);
  mj_deleteModel(nativeModel);

  PhScene3d scene;
  auto *root = importMujocoScene(path);
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);
  scene.getRootNode()->addChild(root);

  auto *ballNode = findDescendant(root, "ball");
  ASSERT_NE(ballNode, nullptr);
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  EXPECT_EQ(snapshot.bodies.size(), 2u); // authored world + ball only

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 2000; ++i)
    world->step(0.001);
  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  ASSERT_EQ(writeBack.deformables.size(), 1u);
  ASSERT_EQ(writeBack.deformables[0].worldVertices.size(),
            snapshot.deformables[0].vertices.size());

  auto *ballComponent = ballNode->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(ballComponent, nullptr);
  const auto *ball = findBody(writeBack, ballComponent->getId());
  ASSERT_NE(ball, nullptr);
  EXPECT_NEAR(ball->worldTransform.position().y(), nativeBallY, 0.05f)
      << "the reconstructed Flex basket diverged from the source model";
  ASSERT_EQ(writeBack.deformables[0].worldVertices.size(),
            nativeFlexVertices.size());
  float maximumVertexError = 0.0f;
  for (size_t i = 0; i < nativeFlexVertices.size(); ++i)
    maximumVertexError = std::max(
        maximumVertexError,
        (writeBack.deformables[0].worldVertices[i] - nativeFlexVertices[i])
            .norm());
  EXPECT_LT(maximumVertexError, 0.05f)
      << "Flex topology or elasticity changed across the scene round trip";
}

#if defined(PH_TEST_BULLET)
namespace {
constexpr const char *kBulletBasketMjcf = R"MJCF(
<mujoco model="basket">
  <compiler autolimits="true"/>
  <option solver="CG" tolerance="1e-6" timestep=".001"/>
  <worldbody>
    <geom name="ground" type="plane" size="0 0 1" condim="1"/>
    <flexcomp type="box" count="8 8 8" spacing=".1 .1 .1" pos="0 0 1"
              radius=".01" name="box" dim="2" mass=".25">
      <contact condim="3" solref=".01 1" solimp=".95 .99 .0001"
               selfcollide="none"/>
      <edge equality="true" damping="1"/>
      <elasticity young="6e6" poisson=".2" thickness=".008"
                  elastic2d="bend" damping="1e-5"/>
    </flexcomp>
    <replicate count="3" offset=".2 0 0">
      <replicate count="3" offset="0 .2 0">
        <replicate count="5" offset="0 0 .2">
          <body name="ball" pos="-.2 -.2 1.8">
            <freejoint/>
            <geom type="sphere" size=".1" mass=".03"/>
          </body>
        </replicate>
      </replicate>
    </replicate>
  </worldbody>
</mujoco>
)MJCF";

PhPhysicsSceneSnapshot makeBulletBasketSnapshot() {
  const std::string path = writeTempMjcf(kBulletBasketMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());
  return scene.buildPhysicsSnapshot();
}

PhVector3f deformableCenter(const PhPhysicsDeformableWriteBack &deformable) {
  PhVector3f center = PhVector3f::Zero();
  for (const auto &vertex : deformable.worldVertices)
    center += vertex;
  return center / static_cast<float>(deformable.worldVertices.size());
}

float pointTriangleDistance(const PhVector3f &point, const PhVector3f &a,
                            const PhVector3f &b, const PhVector3f &c) {
  const PhVector3f ab = b - a;
  const PhVector3f ac = c - a;
  const PhVector3f ap = point - a;
  const float d1 = ab.dot(ap);
  const float d2 = ac.dot(ap);
  if (d1 <= 0.0f && d2 <= 0.0f)
    return ap.norm();

  const PhVector3f bp = point - b;
  const float d3 = ab.dot(bp);
  const float d4 = ac.dot(bp);
  if (d3 >= 0.0f && d4 <= d3)
    return bp.norm();

  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
    return (point - (a + ab * (d1 / (d1 - d3)))).norm();

  const PhVector3f cp = point - c;
  const float d5 = ab.dot(cp);
  const float d6 = ac.dot(cp);
  if (d6 >= 0.0f && d5 <= d6)
    return cp.norm();

  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
    return (point - (a + ac * (d2 / (d2 - d6)))).norm();

  const float va = d3 * d6 - d5 * d4;
  if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
    const PhVector3f edge = c - b;
    const float weight = (d4 - d3) / ((d4 - d3) + (d5 - d6));
    return (point - (b + edge * weight)).norm();
  }

  const float denominator = 1.0f / (va + vb + vc);
  const PhVector3f closest =
      a + ab * (vb * denominator) + ac * (vc * denominator);
  return (point - closest).norm();
}
} // namespace

TEST(PhantomMujocoImportTest, BulletBasketFallsBallisticallyBeforeContact) {
  auto snapshot = makeBulletBasketSnapshot();
  ASSERT_EQ(snapshot.deformables.size(), 1u);
  snapshot.bodies.clear();
  snapshot.colliders.clear();
  snapshot.shapes.clear();
  snapshot.materials.clear();

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  PhPhysicsWriteBack initial;
  world->writeBack(initial);
  ASSERT_EQ(initial.deformables.size(), 1u);
  ASSERT_FALSE(initial.deformables[0].worldVertices.empty());
  const PhVector3f initialCenter = deformableCenter(initial.deformables[0]);

  constexpr int frameCount = 12;
  constexpr double frameTime = 1.0 / 60.0;
  for (int i = 0; i < frameCount; ++i)
    world->step(frameTime);

  PhPhysicsWriteBack moved;
  world->writeBack(moved);
  ASSERT_EQ(moved.deformables.size(), 1u);
  const PhVector3f movedCenter = deformableCenter(moved.deformables[0]);
  constexpr double elapsed = frameCount * frameTime;
  const float expectedY =
      initialCenter.y() +
      0.5f * snapshot.world.gravity.y() * static_cast<float>(elapsed * elapsed);
  EXPECT_NEAR(movedCenter.x(), initialCenter.x(), 1e-4f);
  EXPECT_NEAR(movedCenter.y(), expectedY, 0.01f);
  EXPECT_NEAR(movedCenter.z(), initialCenter.z(), 1e-4f);
}

TEST(PhantomMujocoImportTest,
     BulletKeepsReplicatedBallsInsideTheOriginalBasketMesh) {
  const auto snapshot = makeBulletBasketSnapshot();

  ASSERT_EQ(snapshot.deformables.size(), 1u);
  ASSERT_EQ(snapshot.bodies.size(), 46u);
  const size_t sourceVertexCount = snapshot.deformables[0].vertices.size();
  ASSERT_GT(sourceVertexCount, 0u);
  float ballRadius = 0.0f;
  for (const auto &shape : snapshot.shapes)
    if (shape.type == PhCollisionShapeType::Sphere)
      ballRadius = std::max(ballRadius, shape.radius);
  ASSERT_GT(ballRadius, 0.0f);
  std::set<std::string> dynamicBodyIds;
  for (const auto &body : snapshot.bodies)
    if (body.motion == PhPhysicsBodyMotion::Dynamic)
      dynamicBodyIds.insert(body.bodyId);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  float maximumHorizontalDistance = 0.0f;
  float maximumOutsideDistance = 0.0f;
  float maximumSurfacePenetration = 0.0f;
  std::set<std::string> escapedBodyIds;
  std::set<std::string> penetratedBodyIds;
  for (int i = 0; i < 180; ++i) {
    world->step(1.0 / 60.0);
    PhPhysicsWriteBack sample;
    world->writeBack(sample);
    ASSERT_EQ(sample.deformables.size(), 1u);
    ASSERT_FALSE(sample.deformables[0].worldVertices.empty());
    PhVector3f basketCenter = PhVector3f::Zero();
    float minimumX = sample.deformables[0].worldVertices[0].x();
    float maximumX = minimumX;
    float minimumZ = sample.deformables[0].worldVertices[0].z();
    float maximumZ = minimumZ;
    for (const auto &vertex : sample.deformables[0].worldVertices) {
      basketCenter += vertex;
      minimumX = std::min(minimumX, vertex.x());
      maximumX = std::max(maximumX, vertex.x());
      minimumZ = std::min(minimumZ, vertex.z());
      maximumZ = std::max(maximumZ, vertex.z());
    }
    basketCenter /= static_cast<float>(sourceVertexCount);
    for (const auto &body : sample.bodies) {
      if (!dynamicBodyIds.contains(body.bodyId))
        continue;
      const PhVector3f position = body.worldTransform.position();
      const PhVector3f offset = position - basketCenter;
      maximumHorizontalDistance = std::max(maximumHorizontalDistance,
                                           std::hypot(offset.x(), offset.z()));
      const float outsideDistance =
          std::max({minimumX - position.x(), position.x() - maximumX,
                    minimumZ - position.z(), position.z() - maximumZ, 0.0f});
      maximumOutsideDistance =
          std::max(maximumOutsideDistance, outsideDistance);
      if (outsideDistance > 0.02f)
        escapedBodyIds.insert(body.bodyId);
      float minimumSurfaceDistance = std::numeric_limits<float>::max();
      const auto &elements = snapshot.deformables[0].elements;
      for (size_t element = 0; element + 2 < elements.size(); element += 3) {
        minimumSurfaceDistance = std::min(
            minimumSurfaceDistance,
            pointTriangleDistance(
                position,
                sample.deformables[0].worldVertices[elements[element]],
                sample.deformables[0].worldVertices[elements[element + 1]],
                sample.deformables[0].worldVertices[elements[element + 2]]));
      }
      const float surfacePenetration = ballRadius - minimumSurfaceDistance;
      maximumSurfacePenetration =
          std::max(maximumSurfacePenetration, surfacePenetration);
      if (surfacePenetration > 0.01f)
        penetratedBodyIds.insert(body.bodyId);
    }
  }

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  ASSERT_EQ(writeBack.deformables.size(), 1u);
  ASSERT_EQ(writeBack.deformables[0].worldVertices.size(), sourceVertexCount)
      << "Bullet must use the imported MuJoCo collision mesh without "
         "subdivision";
  EXPECT_TRUE(escapedBodyIds.empty())
      << escapedBodyIds.size()
      << " balls crossed the basket's horizontal bounds";
  EXPECT_LT(maximumOutsideDistance, 0.02f);
  EXPECT_LT(maximumHorizontalDistance, 0.6f)
      << "a ball crossed the basket wall during the coupled impact";
  EXPECT_TRUE(penetratedBodyIds.empty())
      << penetratedBodyIds.size()
      << " balls were penetrated by the original deformable triangle surface";
  EXPECT_LT(maximumSurfacePenetration, 0.01f);
}
#endif

TEST(PhantomMujocoImportTest, KeepsVisualOnlyGeomsOutOfPhysics) {
  constexpr const char *kVisualOnlyMjcf = R"MJCF(
<mujoco model="visual_only">
  <worldbody>
    <body name="card"><freejoint/>
      <geom name="card_visual" type="box" size=".047 .032 .00035"
            contype="0" conaffinity="0"/>
      <geom name="card_collision" type="box" size=".047 .032 .00035"
            group="3" contype="2" conaffinity="4" friction=".1"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kVisualOnlyMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  auto *visual = findDescendant(scene.getRootNode(), "card_visual");
  ASSERT_NE(visual, nullptr);
  EXPECT_NE(visual->getComponent<PhMeshComponent3d>(), nullptr);
  EXPECT_EQ(visual->getComponent<PhColliderComponent3d>(), nullptr);

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.colliders.size(), 1u);
  EXPECT_EQ(snapshot.colliders[0].layer, 2u);
  EXPECT_EQ(snapshot.colliders[0].mask, 4u);
  ASSERT_EQ(snapshot.materials.size(), 1u);
  EXPECT_NEAR(snapshot.materials[0].friction, 0.1f, 1e-5f);
}

// A cable routed through a waypoint is one tendon with three attachments, not
// two separate cords. Truncating it to the endpoints would let the path cut
// the corner.
TEST(PhantomMujocoImportTest, ImportsMultiPointTendon) {
  constexpr const char *kRoutedMjcf = R"MJCF(
<mujoco model="routed">
  <worldbody>
    <body name="anchor" pos="0 0 1">
      <geom name="ga" type="box" size=".05 .05 .05"/>
      <site name="sa" pos="0 0 0" size="0.005"/></body>
    <body name="pulley" pos="0.5 0 1"><freejoint/>
      <geom name="gp" type="box" size=".05 .05 .05"/>
      <site name="sp" pos="0 0 0" size="0.005"/></body>
    <body name="load" pos="1 0 1"><freejoint/>
      <geom name="gl" type="box" size=".05 .05 .05"/>
      <site name="sl" pos="0 0 0" size="0.005"/></body>
  </worldbody>
  <tendon>
    <spatial range="0 1.5" limited="true">
      <site site="sa"/><site site="sp"/><site site="sl"/>
    </spatial>
  </tendon>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kRoutedMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.tendons.size(), 1u);
  EXPECT_EQ(snapshot.tendons[0].attachments.size(), 3u)
      << "the waypoint was dropped";

  // It still simulates: the load hangs from the routed cable rather than
  // falling freely.
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 240; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  EXPECT_FALSE(wb.bodies.empty());
}

// Contact softness is MuJoCo's own vocabulary, so it rides on the material as
// backend settings. A model that tuned it was previously reset to the stock
// values on the way through the engine.
TEST(PhantomMujocoImportTest, CarriesContactSolverSettings) {
  constexpr const char *kSoftMjcf = R"MJCF(
<mujoco model="soft">
  <worldbody>
    <body name="b" pos="0 0 1"><freejoint/>
      <geom name="g" type="sphere" size=".1"
            solref="0.05 0.7" solimp="0.8 0.99 0.002 0.4 3"/></body>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kSoftMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.materials.size(), 1u);
  const auto *contact = dynamic_cast<const PhMujocoContactSettingsResource *>(
      snapshot.materials[0].settings.get());
  ASSERT_NE(contact, nullptr) << "contact settings did not reach the snapshot";
  EXPECT_NEAR(contact->getTimeConstant(), 0.05f, 1e-5f);
  EXPECT_NEAR(contact->getDampingRatio(), 0.7f, 1e-5f);
  EXPECT_NEAR(contact->getMinImpedance(), 0.8f, 1e-5f);
  EXPECT_NEAR(contact->getMaxImpedance(), 0.99f, 1e-5f);
  EXPECT_NEAR(contact->getImpedancePower(), 3.0f, 1e-5f);

  // And the model still compiles and runs with them applied.
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  EXPECT_FALSE(wb.bodies.empty());
}

// Everything a robot MJCF states about its joints, mass distribution, contacts
// and starting pose has to survive the trip through the engine. Any of these
// silently reset changes how the model behaves.
TEST(PhantomMujocoImportTest, CarriesJointDynamicsInertiaAndHomePose) {
  constexpr const char *kArmMjcf = R"MJCF(
<mujoco model="arm">
  <worldbody>
    <body name="base" pos="0 0 1">
      <geom name="gb" type="box" size=".1 .1 .1"/>
      <body name="link" pos="0.2 0 0">
        <joint name="elbow" type="hinge" axis="0 1 0" range="-1.5 1.5"
               damping="0.7" stiffness="3" armature="0.02" frictionloss="0.1"/>
        <inertial pos="0.05 0 0" mass="2" diaginertia="0.01 0.02 0.03"/>
        <geom name="gl" type="capsule" size=".03" fromto="0 0 0 .2 0 0"
              condim="4" margin="0.002"/>
      </body>
    </body>
  </worldbody>
  <keyframe><key qpos="0.8"/></keyframe>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kArmMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.joints.size(), 1u);
  const auto &joint = snapshot.joints[0];
  EXPECT_NEAR(joint.damping, 0.7f, 1e-5f);
  EXPECT_NEAR(joint.stiffness, 3.0f, 1e-5f);
  EXPECT_NEAR(joint.armature, 0.02f, 1e-5f);
  EXPECT_NEAR(joint.frictionLoss, 0.1f, 1e-5f);
  // The keyframe is the model's home pose, not qpos zero.
  EXPECT_NEAR(joint.initialPosition, 0.8f, 1e-4f);
  EXPECT_NEAR(joint.axis.x(), 0.0f, 1e-5f);
  EXPECT_NEAR(joint.axis.y(), 0.0f, 1e-5f);
  EXPECT_NEAR(joint.axis.z(), -1.0f, 1e-5f);

  const PhPhysicsBodyDesc *link = nullptr;
  for (const auto &body : snapshot.bodies)
    if (body.inertiaDiagonal.x() > 0.0f && body.mass > 1.5f)
      link = &body;
  ASSERT_NE(link, nullptr) << "explicit inertia was dropped";
  EXPECT_NEAR(link->mass, 2.0f, 1e-4f);
  EXPECT_NEAR(link->centerOfMass.x(), 0.05f, 1e-4f);
  EXPECT_NEAR(link->inertiaDiagonal.x(), 0.01f, 1e-4f);
  EXPECT_NEAR(link->inertiaDiagonal.y(), 0.03f, 1e-4f);
  EXPECT_NEAR(link->inertiaDiagonal.z(), 0.02f, 1e-4f);

  const PhPhysicsColliderDesc *capsule = nullptr;
  for (const auto &collider : snapshot.colliders)
    if (collider.contactMargin > 0.0f)
      capsule = &collider;
  ASSERT_NE(capsule, nullptr) << "contact margin was dropped";
  EXPECT_NEAR(capsule->contactMargin, 0.002f, 1e-5f);

  bool sawCondim4 = false;
  for (const auto &material : snapshot.materials)
    if (const auto *cs = dynamic_cast<const PhMujocoContactSettingsResource *>(
            material.settings.get()))
      sawCondim4 = sawCondim4 || cs->getContactDimensions() == 4;
  EXPECT_TRUE(sawCondim4) << "condim was dropped";

  // And it all still compiles and runs.
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  EXPECT_FALSE(wb.bodies.empty());
}

// A cable-driven mechanism has one motor pulling a tendon, and a coupling
// between joints is a fixed tendon. Neither is a joint transmission, so an
// importer that only understands joints drops the actuation entirely.
TEST(PhantomMujocoImportTest, ImportsTendonActuationAndJointCoupling) {
  constexpr const char *kCableMjcf = R"MJCF(
<mujoco model="cable">
  <worldbody>
    <body name="base" pos="0 0 1">
      <geom name="gb" type="box" size=".1 .1 .1"/>
      <site name="s0" pos="0 0 0" size="0.005"/>
      <body name="link" pos="0.3 0 0">
        <joint name="j1" type="hinge" axis="0 1 0"/>
        <geom name="g1" type="box" size=".05 .05 .05"/>
        <site name="s1" pos="0 0 0" size="0.005"/>
        <body name="tip" pos="0.3 0 0">
          <joint name="j2" type="hinge" axis="0 1 0"/>
          <geom name="g2" type="box" size=".05 .05 .05"/>
        </body>
      </body>
    </body>
  </worldbody>
  <tendon>
    <spatial name="cord" range="0 1" limited="true">
      <site site="s0"/><site site="s1"/>
    </spatial>
    <fixed name="couple">
      <joint joint="j1" coef="1"/>
      <joint joint="j2" coef="-1"/>
    </fixed>
  </tendon>
  <actuator>
    <motor name="winch" tendon="cord" gear="5"/>
  </actuator>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kCableMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto snapshot = scene.buildPhysicsSnapshot();

  // The fixed tendon couples the two joints rather than routing a path.
  const PhPhysicsTendonDesc *coupling = nullptr;
  const PhPhysicsTendonDesc *cord = nullptr;
  for (const auto &tendon : snapshot.tendons) {
    if (!tendon.jointTerms.empty())
      coupling = &tendon;
    else
      cord = &tendon;
  }
  ASSERT_NE(coupling, nullptr) << "the fixed tendon was dropped";
  ASSERT_EQ(coupling->jointTerms.size(), 2u);
  EXPECT_NEAR(coupling->jointTerms[1].coefficient, -1.0f, 1e-5f);
  ASSERT_NE(cord, nullptr);

  // The motor drives the cord, not a joint.
  ASSERT_EQ(snapshot.actuators.size(), 1u);
  EXPECT_EQ(snapshot.actuators[0].target, PhPhysicsActuatorTarget::Tendon);
  EXPECT_EQ(snapshot.actuators[0].targetId, cord->tendonId);
  EXPECT_NEAR(snapshot.actuators[0].gear, 5.0f, 1e-5f);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  EXPECT_FALSE(wb.bodies.empty());
}

TEST(PhantomMujocoImportTest, ImportsArm26WrappedMusclesForEveryBackend) {
  const auto path =
      std::filesystem::path(__FILE__).parent_path() / "data" / "arm26.xml";
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path.string()));
  auto snapshot = scene.buildPhysicsSnapshot();

  ASSERT_EQ(snapshot.tendons.size(), 6u);
  ASSERT_EQ(snapshot.actuators.size(), 6u);
  const auto finiteVector = [](const PhVector3f &value) {
    return std::isfinite(value.x()) && std::isfinite(value.y()) &&
           std::isfinite(value.z());
  };
  size_t wrapCount = 0;
  for (const auto &tendon : snapshot.tendons) {
    ASSERT_GE(tendon.attachments.size(), 3u);
    for (const auto &attachment : tendon.attachments) {
      if (attachment.type != PhPhysicsTendonAttachmentType::GeometryWrap)
        continue;
      ++wrapCount;
      EXPECT_FALSE(attachment.colliderId.empty());
      EXPECT_TRUE(attachment.wrappingActive);
      EXPECT_TRUE(finiteVector(attachment.localAnchor));
      EXPECT_TRUE(finiteVector(attachment.localExitAnchor));
    }
  }
  EXPECT_EQ(wrapCount, 8u);
  for (const auto &actuator : snapshot.actuators) {
    EXPECT_EQ(actuator.target, PhPhysicsActuatorTarget::Tendon);
    EXPECT_EQ(actuator.type, PhPhysicsActuatorType::Muscle);
    EXPECT_NEAR(actuator.ctrlMin, 0.0f, 1e-6f);
    EXPECT_NEAR(actuator.ctrlMax, 1.0f, 1e-6f);
    EXPECT_GT(actuator.muscle.peakForce, 0.0f);
    EXPECT_GT(actuator.muscle.lengthRangeMax, actuator.muscle.lengthRangeMin);
  }

  PhScene3d reloaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      reloaded, PhScene3dArchive::saveScene(scene), nullptr, nullptr));
  snapshot = reloaded.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.tendons.size(), 6u);
  ASSERT_EQ(snapshot.actuators.size(), 6u);
  EXPECT_EQ(snapshot.tendons.front().attachments[1].type,
            PhPhysicsTendonAttachmentType::GeometryWrap);
  EXPECT_FALSE(snapshot.tendons.front().attachments[1].colliderId.empty());
  EXPECT_EQ(snapshot.actuators.front().type, PhPhysicsActuatorType::Muscle);
  EXPECT_GT(snapshot.actuators.front().muscle.peakForce, 0.0f);

  const auto run = [&](PhPhysicsProvider &provider, float control) {
    snapshot.actuators.front().control = control;
    auto world = provider.createWorld(snapshot.world);
    EXPECT_NE(world, nullptr);
    if (!world)
      return PhPhysicsWriteBack{};
    world->rebuild(snapshot);
    for (int i = 0; i < 400; ++i)
      world->step(0.005);
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    return writeBack;
  };
  const auto verify = [&](const PhPhysicsWriteBack &writeBack) {
    ASSERT_GE(writeBack.bodies.size(), 2u);
    for (const auto &body : writeBack.bodies) {
      EXPECT_TRUE(finiteVector(body.worldTransform.position()));
      const auto &rotation = body.worldTransform.rotation();
      EXPECT_TRUE(std::isfinite(rotation.w()));
      EXPECT_TRUE(std::isfinite(rotation.x()));
      EXPECT_TRUE(std::isfinite(rotation.y()));
      EXPECT_TRUE(std::isfinite(rotation.z()));
      EXPECT_LT(body.worldTransform.position().norm(), 10.0f);
      EXPECT_NEAR(body.worldTransform.rotation().norm(), 1.0f, 1e-3f);
    }
  };
  const auto verifyDriven = [&](PhPhysicsProvider &provider) {
    const auto passive = run(provider, 0.0f);
    const auto active = run(provider, 0.5f);
    verify(passive);
    verify(active);
    float maximumDifference = 0.0f;
    for (const auto &body : active.bodies) {
      const auto *baseline = findBody(passive, body.bodyId);
      if (!baseline)
        continue;
      maximumDifference =
          std::max(maximumDifference, (body.worldTransform.position() -
                                       baseline->worldTransform.position())
                                          .norm());
      const auto &a = body.worldTransform.rotation();
      const auto &b = baseline->worldTransform.rotation();
      const float dot = std::abs(a.w() * b.w() + a.x() * b.x() + a.y() * b.y() +
                                 a.z() * b.z());
      maximumDifference = std::max(
          maximumDifference, 2.0f * std::acos(std::clamp(dot, 0.0f, 1.0f)));
    }
    EXPECT_GT(maximumDifference, 0.01f)
        << "changing muscle activation did not change the arm pose";
  };

  PhMujocoProvider mujoco;
  verifyDriven(mujoco);
  char error[512] = {};
  mjModel *nativeModel =
      mj_loadXML(path.string().c_str(), nullptr, error, sizeof(error));
  ASSERT_NE(nativeModel, nullptr) << error;
  mjData *nativeData = mj_makeData(nativeModel);
  ASSERT_NE(nativeData, nullptr);
  nativeData->ctrl[0] = 0.5;
  for (int i = 0; i < 400; ++i)
    mj_step(nativeModel, nativeData);
  const int shoulderJoint = mj_name2id(nativeModel, mjOBJ_JOINT, "shoulder");
  ASSERT_GE(shoulderJoint, 0);
  const float referenceShoulder = static_cast<float>(
      nativeData->qpos[nativeModel->jnt_qposadr[shoulderJoint]]);
  mj_deleteData(nativeData);
  mj_deleteModel(nativeModel);

  auto *upperNode = findDescendant(reloaded.getRootNode(), "upper");
  ASSERT_NE(upperNode, nullptr);
  auto *upperBody = upperNode->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(upperBody, nullptr);
  const auto rebuiltActive = run(mujoco, 0.5f);
  const auto *rebuiltUpper = findBody(rebuiltActive, upperBody->getId());
  ASSERT_NE(rebuiltUpper, nullptr);
  const float rebuiltShoulder =
      2.0f *
      std::acos(std::clamp(
          std::abs(rebuiltUpper->worldTransform.rotation().w()), 0.0f, 1.0f));
  EXPECT_NEAR(rebuiltShoulder, std::abs(referenceShoulder), 0.03f)
      << "the common snapshot did not preserve MuJoCo's native wrap path";
#if defined(PH_TEST_JOLT)
  PhJoltProvider jolt;
  verifyDriven(jolt);
#endif
#if defined(PH_TEST_BULLET)
  PhBulletProvider bullet;
  verifyDriven(bullet);
#endif
}

TEST(PhantomMujocoImportTest,
     ImportsSliderCrankSitesTransmissionAndRoundTripsScene) {
  const auto path = std::filesystem::path(__FILE__).parent_path() / "data" /
                    "slider_crank.xml";
  PhScene3d scene;
  auto *importedRoot = importMujocoScene(path.string());
  ASSERT_NE(importedRoot, nullptr);
  scene.getRootNode()->addChild(importedRoot);

  for (const char *name : {"slidersite", "slidersite2", "slidersite3",
                           "cranksite", "cranksite2", "cranksite3"}) {
    auto *site = findDescendant(scene.getRootNode(), name);
    ASSERT_NE(site, nullptr) << name;
    EXPECT_NE(site->getComponent<PhMeshComponent3d>(), nullptr) << name;
  }

  auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.actuators.size(), 3u);
  const std::array<float, 3> crankLengths{0.08f, 0.06f, 0.05f};
  const std::array<float, 3> nativeLengths{0.067831583f, 0.045587843f,
                                           0.11766968f};
  const auto bodyFor = [&](const std::string &id) {
    return std::ranges::find_if(
        snapshot.bodies, [&](const auto &body) { return body.bodyId == id; });
  };
  for (size_t i = 0; i < snapshot.actuators.size(); ++i) {
    const auto &actuator = snapshot.actuators[i];
    ASSERT_EQ(actuator.target, PhPhysicsActuatorTarget::SliderCrank);
    EXPECT_EQ(actuator.type, PhPhysicsActuatorType::Position);
    EXPECT_NEAR(actuator.gain, 30.0f, 1e-5f);
    EXPECT_NEAR(actuator.ctrlMin, -0.1f, 1e-5f);
    EXPECT_NEAR(actuator.ctrlMax, 0.1f, 1e-5f);
    EXPECT_NEAR(actuator.sliderCrank.crankLength, crankLengths[i], 1e-6f);
    const auto crank = bodyFor(actuator.sliderCrank.crankBodyId);
    const auto slider = bodyFor(actuator.sliderCrank.sliderBodyId);
    ASSERT_NE(crank, snapshot.bodies.end());
    ASSERT_NE(slider, snapshot.bodies.end());
    const PhVector3f crankPoint = crank->worldTransform.position() +
                                  crank->worldTransform.rotation() *
                                      actuator.sliderCrank.crankLocalAnchor;
    const PhVector3f sliderPoint = slider->worldTransform.position() +
                                   slider->worldTransform.rotation() *
                                       actuator.sliderCrank.sliderLocalAnchor;
    const PhVector3f sliderAxis = slider->worldTransform.rotation() *
                                  actuator.sliderCrank.sliderLocalAxis;
    EXPECT_NEAR(phPhysicsSliderCrankState(crankPoint, sliderPoint, sliderAxis,
                                          actuator.sliderCrank.crankLength,
                                          actuator.gear)
                    .length,
                nativeLengths[i], 2e-5f);
  }

  PhScene3d reloaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      reloaded, PhScene3dArchive::saveScene(scene), nullptr, nullptr));
  snapshot = reloaded.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.actuators.size(), 3u);
  for (size_t i = 0; i < snapshot.actuators.size(); ++i) {
    EXPECT_EQ(snapshot.actuators[i].target,
              PhPhysicsActuatorTarget::SliderCrank);
    EXPECT_NEAR(snapshot.actuators[i].sliderCrank.crankLength, crankLengths[i],
                1e-6f);
  }

  char error[512] = {};
  mjModel *source =
      mj_loadXML(path.string().c_str(), nullptr, error, sizeof(error));
  ASSERT_NE(source, nullptr) << error;
  ASSERT_EQ(source->nu, 3);
  for (int actuator = 0; actuator < source->nu; ++actuator)
    EXPECT_EQ(source->actuator_trntype[actuator], mjTRN_SLIDERCRANK);
  mj_deleteModel(source);
}

TEST(PhantomMujocoImportTest, SliderCrankPositionServosDriveEveryBackend) {
  const auto path = std::filesystem::path(__FILE__).parent_path() / "data" /
                    "slider_crank.xml";
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path.string()));
  const auto sourceSnapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(sourceSnapshot.actuators.size(), 3u);

  const auto lengthFrom = [](const PhPhysicsSceneSnapshot &snapshot,
                             const PhPhysicsWriteBack &writeBack,
                             const PhPhysicsActuatorDesc &actuator) {
    const auto transformFor = [&](const std::string &bodyId) {
      if (const auto *body = findBody(writeBack, bodyId))
        return body->worldTransform;
      const auto body =
          std::ranges::find_if(snapshot.bodies, [&](const auto &value) {
            return value.bodyId == bodyId;
          });
      return body != snapshot.bodies.end() ? body->worldTransform
                                           : PhTransformf{};
    };
    const auto crank = transformFor(actuator.sliderCrank.crankBodyId);
    const auto slider = transformFor(actuator.sliderCrank.sliderBodyId);
    const PhVector3f crankPoint =
        crank.position() +
        crank.rotation() * actuator.sliderCrank.crankLocalAnchor;
    const PhVector3f sliderPoint =
        slider.position() +
        slider.rotation() * actuator.sliderCrank.sliderLocalAnchor;
    const PhVector3f sliderAxis =
        slider.rotation() * actuator.sliderCrank.sliderLocalAxis;
    return phPhysicsSliderCrankState(crankPoint, sliderPoint, sliderAxis,
                                     actuator.sliderCrank.crankLength,
                                     actuator.gear)
        .length;
  };
  const auto run = [&](PhPhysicsProvider &provider, float control) {
    auto snapshot = sourceSnapshot;
    for (auto &actuator : snapshot.actuators)
      actuator.control = control;
    auto world = provider.createWorld(snapshot.world);
    EXPECT_NE(world, nullptr);
    if (!world)
      return std::array<float, 3>{};
    world->rebuild(snapshot);
    for (int step = 0; step < 1000; ++step)
      world->step(0.002);
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    std::array<float, 3> lengths{};
    for (size_t i = 0; i < lengths.size(); ++i)
      lengths[i] = lengthFrom(snapshot, writeBack, snapshot.actuators[i]);
    return lengths;
  };
  const auto verify = [&](PhPhysicsProvider &provider) {
    SCOPED_TRACE(provider.name());
    const auto positive = run(provider, 0.08f);
    const auto negative = run(provider, -0.08f);
    for (size_t i = 0; i < positive.size(); ++i) {
      EXPECT_TRUE(std::isfinite(positive[i]));
      EXPECT_TRUE(std::isfinite(negative[i]));
      EXPECT_GT(positive[i] - negative[i], 0.03f)
          << "slider-crank actuator " << i << " ignored its control";
      EXPECT_LT(std::abs(positive[i] - 0.08f), 0.045f);
      if (i != 1)
        EXPECT_LT(std::abs(negative[i] + 0.08f), 0.045f);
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

TEST(PhantomMujocoImportTest, ImportsTexturedMugAsOneCompoundRigidBody) {
  const std::string path = officialMugModelPath();
  if (!std::filesystem::exists(path))
    GTEST_SKIP() << "MuJoCo mug sample is not available";

  PhScene3d scene;
  auto *importedRoot = importMujocoScene(path);
  ASSERT_NE(importedRoot, nullptr);
  scene.getRootNode()->addChild(importedRoot);

  size_t colliderCount = 0;
  size_t meshCount = 0;
  size_t lightCount = 0;
  bool texturedMesh = false;
  std::function<void(PhNode3d *)> inspect = [&](PhNode3d *node) {
    colliderCount += node->getComponents<PhColliderComponent3d>().size();
    meshCount += node->getComponents<PhMeshComponent3d>().size();
    lightCount += node->getComponents<PhLightComponent3d>().size();
    for (auto *renderer : node->getComponents<PhMeshRendererComponent3d>()) {
      for (const auto &base : renderer->getMaterials()) {
        auto *material = dynamic_cast<PhPbrMaterial3dResource *>(base.get());
        texturedMesh =
            texturedMesh || (material && material->getBaseColorMap().isValid());
      }
    }
    for (auto *child : node->getChildren())
      inspect(child);
  };
  inspect(importedRoot);
  EXPECT_EQ(colliderCount, 35u);
  EXPECT_EQ(meshCount, 2u);
  EXPECT_EQ(lightCount, 2u);
  EXPECT_TRUE(texturedMesh);

  auto *worldNode = findDescendant(importedRoot, "world");
  ASSERT_NE(worldNode, nullptr);
  auto *mugNode = findDescendant(worldNode, "mug");
  auto *handleNode = findDescendant(worldNode, "handle");
  ASSERT_NE(mugNode, nullptr);
  ASSERT_NE(handleNode, nullptr);
  EXPECT_NE(mugNode->getComponent<PhRigidBodyComponent3d>(), nullptr);
  EXPECT_EQ(handleNode->getComponent<PhRigidBodyComponent3d>(), nullptr)
      << "the welded handle must belong to the mug's compound body";

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.bodies.size(), 2u);
  ASSERT_EQ(snapshot.colliders.size(), 35u);
  const auto mug = std::ranges::find_if(snapshot.bodies, [](const auto &body) {
    return body.motion == PhPhysicsBodyMotion::Dynamic;
  });
  ASSERT_NE(mug, snapshot.bodies.end());
  EXPECT_NEAR(mug->mass, 0.7635208f, 1e-5f);
  EXPECT_TRUE(std::isfinite(mug->centerOfMass.x()));
  EXPECT_TRUE(std::isfinite(mug->centerOfMass.y()));
  EXPECT_TRUE(std::isfinite(mug->centerOfMass.z()));

  char error[512] = {};
  mjModel *source = mj_loadXML(path.c_str(), nullptr, error, sizeof(error));
  ASSERT_NE(source, nullptr) << error;
  EXPECT_EQ(source->nbody, 3);
  EXPECT_EQ(source->ngeom, 36);
  EXPECT_EQ(source->nmesh, 1);
  EXPECT_EQ(source->ntex, 1);
  mj_deleteModel(source);
}

TEST(PhantomMujocoImportTest, FolderImportKeepsMugSceneAsCanonicalAsset) {
  const std::filesystem::path source = officialMugModelPath();
  if (!std::filesystem::exists(source))
    GTEST_SKIP() << "MuJoCo mug sample is not available";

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
      assetServer.getByPath((importedDir / "mug.asset").string());
  ASSERT_NE(scene, nullptr);
  EXPECT_EQ(scene->typeName, "MujocoContainer3dResource");
  EXPECT_NE(scene->id, legacyTexture.id);
  EXPECT_EQ(std::filesystem::path(PhAssetServer::resolveSource(*scene)),
            importedDir / "mug.xml");

  const PhAsset *mesh =
      assetServer.getByPath((importedDir / "mug.obj.asset").string());
  const PhAsset *texture =
      assetServer.getByPath((importedDir / "mug.png.asset").string());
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
  EXPECT_EQ(assetServer.getByPath((importedDir / "mug.asset").string())->id,
            sceneId);
  EXPECT_EQ(assetServer.getByPath((importedDir / "mug.obj.asset").string())->id,
            meshId);
  EXPECT_EQ(assetServer.getByPath((importedDir / "mug.png.asset").string())->id,
            textureId);
}

TEST(PhantomMujocoImportTest, MugCompoundColliderSettlesOnEveryBackend) {
  const std::string path = officialMugModelPath();
  if (!std::filesystem::exists(path))
    GTEST_SKIP() << "MuJoCo mug sample is not available";

  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  auto snapshot = scene.buildPhysicsSnapshot();
  const auto mug = std::ranges::find_if(snapshot.bodies, [](const auto &body) {
    return body.motion == PhPhysicsBodyMotion::Dynamic;
  });
  ASSERT_NE(mug, snapshot.bodies.end());
  const std::string mugBodyId = mug->bodyId;
  mug->worldTransform.translate({0.0f, 0.2f, 0.0f});
  mug->sleepEnabled = false;

  const auto verify = [&](PhPhysicsProvider &provider) {
    SCOPED_TRACE(provider.name());
    auto world = provider.createWorld(snapshot.world);
    ASSERT_NE(world, nullptr);
    world->rebuild(snapshot);
    for (int step = 0; step < 360; ++step)
      world->step(1.0 / 120.0);
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    const auto *result = findBody(writeBack, mugBodyId);
    ASSERT_NE(result, nullptr);
    const PhVector3f position = result->worldTransform.position();
    EXPECT_TRUE(std::isfinite(position.x()));
    EXPECT_TRUE(std::isfinite(position.y()));
    EXPECT_TRUE(std::isfinite(position.z()));
    EXPECT_GT(position.y(), -0.03f);
    EXPECT_LT(position.y(), 0.08f);
    EXPECT_LT(std::hypot(position.x(), position.z()), 0.15f);
    EXPECT_NEAR(result->worldTransform.rotation().norm(), 1.0f, 1e-3f);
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

TEST(PhantomMujocoImportTest, ImportsCarouselSurfaceVelocityAndPhysicalLights) {
  const auto path =
      std::filesystem::path(__FILE__).parent_path() / "data" / "carousel.xml";
  PhScene3d scene;
  auto *importedRoot = importMujocoScene(path.string());
  ASSERT_NE(importedRoot, nullptr);
  scene.getRootNode()->addChild(importedRoot);

  std::vector<float> lightIntensities;
  std::function<void(PhNode3d *)> collectLights = [&](PhNode3d *node) {
    for (auto *light : node->getComponents<PhLightComponent3d>())
      if (light)
        lightIntensities.push_back(light->getIntensity());
    for (auto *child : node->getChildren())
      collectLights(child);
  };
  collectLights(scene.getRootNode());
  ASSERT_EQ(lightIntensities.size(), 6u);
  EXPECT_NEAR(
      *std::min_element(lightIntensities.begin(), lightIntensities.end()), 6.0f,
      1e-4f);
  EXPECT_NEAR(
      *std::max_element(lightIntensities.begin(), lightIntensities.end()),
      40.0f, 1e-4f);

  auto snapshot = scene.buildPhysicsSnapshot();
  const auto movingCount =
      std::ranges::count_if(snapshot.colliders, [](const auto &collider) {
        return collider.surfaceLinearVelocity.squaredNorm() > 0.0f ||
               collider.surfaceAngularVelocity.squaredNorm() > 0.0f;
      });
  EXPECT_EQ(movingCount, 10);
  auto *carouselNode = findDescendant(scene.getRootNode(), "carousel");
  ASSERT_NE(carouselNode, nullptr);
  auto *carousel = findCollider(carouselNode);
  ASSERT_NE(carousel, nullptr);
  EXPECT_TRUE(carousel->getSurfaceLinearVelocity().isZero(1e-6f));
  const auto carouselDesc =
      std::ranges::find_if(snapshot.colliders, [&](const auto &colliderDesc) {
        return colliderDesc.colliderId == carousel->getId();
      });
  ASSERT_NE(carouselDesc, snapshot.colliders.end());
  EXPECT_TRUE((carouselDesc->localTransform.rotation() *
               carouselDesc->surfaceAngularVelocity)
                  .isApprox(PhVector3f(0.0f, 0.4f, 0.0f), 1e-6f));

  PhScene3d reloaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      reloaded, PhScene3dArchive::saveScene(scene), nullptr, nullptr));
  snapshot = reloaded.buildPhysicsSnapshot();
  EXPECT_EQ(std::ranges::count_if(
                snapshot.colliders,
                [](const auto &collider) {
                  return collider.surfaceLinearVelocity.squaredNorm() > 0.0f ||
                         collider.surfaceAngularVelocity.squaredNorm() > 0.0f;
                }),
            10);

  char error[512] = {};
  mjModel *source =
      mj_loadXML(path.string().c_str(), nullptr, error, sizeof(error));
  ASSERT_NE(source, nullptr) << error;
  int nativeMovingCount = 0;
  for (int geom = 0; geom < source->ngeom; ++geom) {
    const mjtNum *velocity = source->geom_surfacevel + 6 * geom;
    if (mju_norm(velocity, 3) > 0.0 || mju_norm(velocity + 3, 3) > 0.0)
      ++nativeMovingCount;
  }
  EXPECT_EQ(nativeMovingCount, 10);
  mj_deleteModel(source);
}

TEST(PhantomMujocoImportTest, CarouselConveysBagsAcrossBackends) {
  const auto path =
      std::filesystem::path(__FILE__).parent_path() / "data" / "carousel.xml";
  PhScene3d scene;
  auto *importedRoot = importMujocoScene(path.string());
  ASSERT_NE(importedRoot, nullptr);
  scene.getRootNode()->addChild(importedRoot);
  const auto movingSnapshot = scene.buildPhysicsSnapshot();
  auto stationarySnapshot = movingSnapshot;
  for (auto &collider : stationarySnapshot.colliders) {
    collider.surfaceLinearVelocity.setZero();
    collider.surfaceAngularVelocity.setZero();
  }

  const auto run = [](PhPhysicsProvider &provider,
                      const PhPhysicsSceneSnapshot &snapshot) {
    auto world = provider.createWorld(snapshot.world);
    EXPECT_NE(world, nullptr);
    if (!world)
      return PhPhysicsWriteBack{};
    world->rebuild(snapshot);
    for (int step = 0; step < 240; ++step)
      world->step(1.0 / 120.0);
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    return writeBack;
  };
  const auto verify = [&](PhPhysicsProvider &provider) {
    SCOPED_TRACE(provider.name());
    const auto stationary = run(provider, stationarySnapshot);
    const auto moving = run(provider, movingSnapshot);
    float maximumDifference = 0.0f;
    size_t dynamicBodies = 0;
    for (const auto &body : movingSnapshot.bodies) {
      if (body.motion != PhPhysicsBodyMotion::Dynamic)
        continue;
      ++dynamicBodies;
      const auto *stationaryBody = findBody(stationary, body.bodyId);
      const auto *movingBody = findBody(moving, body.bodyId);
      ASSERT_NE(stationaryBody, nullptr);
      ASSERT_NE(movingBody, nullptr);
      EXPECT_TRUE(std::isfinite(movingBody->worldTransform.position().x()));
      EXPECT_TRUE(std::isfinite(movingBody->worldTransform.position().y()));
      EXPECT_TRUE(std::isfinite(movingBody->worldTransform.position().z()));
      maximumDifference = std::max(maximumDifference,
                                   (movingBody->worldTransform.position() -
                                    stationaryBody->worldTransform.position())
                                       .norm());
    }
    EXPECT_EQ(dynamicBodies, 6u);
    EXPECT_GT(maximumDifference, 0.02f)
        << "the imported carousel surface did not affect any bag";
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

TEST(PhantomMujocoImportTest,
     ImportsTreadmillSurfaceVelocityAttachedHumanoidAndPhysicalLights) {
  const auto path = std::filesystem::path(__FILE__).parent_path() / "data" /
                    "surfacevel" / "treadmill.xml";
  PhScene3d scene;
  auto *importedRoot = importMujocoScene(path.string());
  ASSERT_NE(importedRoot, nullptr);
  scene.getRootNode()->addChild(importedRoot);

  std::vector<float> lightIntensities;
  std::function<void(PhNode3d *)> collectLights = [&](PhNode3d *node) {
    for (auto *light : node->getComponents<PhLightComponent3d>())
      if (light)
        lightIntensities.push_back(light->getIntensity());
    for (auto *child : node->getChildren())
      collectLights(child);
  };
  collectLights(scene.getRootNode());
  ASSERT_EQ(lightIntensities.size(), 3u);
  EXPECT_NEAR(
      *std::min_element(lightIntensities.begin(), lightIntensities.end()), 3.0f,
      1e-4f);
  EXPECT_NEAR(
      *std::max_element(lightIntensities.begin(), lightIntensities.end()),
      10.0f, 1e-4f);

  auto snapshot = scene.buildPhysicsSnapshot();
  const auto movingCount = [](const auto &physicsSnapshot) {
    return std::ranges::count_if(
        physicsSnapshot.colliders, [](const auto &collider) {
          return collider.surfaceLinearVelocity.squaredNorm() > 0.0f ||
                 collider.surfaceAngularVelocity.squaredNorm() > 0.0f;
        });
  };
  EXPECT_EQ(movingCount(snapshot), 3);

  auto *deckNode = findDescendant(scene.getRootNode(), "deck");
  ASSERT_NE(deckNode, nullptr);
  auto *deck = findCollider(deckNode);
  ASSERT_NE(deck, nullptr);
  EXPECT_TRUE(deck->getSurfaceLinearVelocity().isApprox(
      PhVector3f(1.4f, 0.0f, 0.0f), 1e-6f));
  EXPECT_TRUE(deck->getSurfaceAngularVelocity().isZero(1e-6f));

  for (const char *name : {"roller_front", "roller_rear"}) {
    auto *rollerNode = findDescendant(scene.getRootNode(), name);
    ASSERT_NE(rollerNode, nullptr);
    auto *roller = findCollider(rollerNode);
    ASSERT_NE(roller, nullptr);
    EXPECT_TRUE(roller->getSurfaceLinearVelocity().isZero(1e-6f));
    EXPECT_TRUE(roller->getSurfaceAngularVelocity().isApprox(
        PhVector3f(0.0f, -28.0f, 0.0f), 1e-6f));
  }

  auto *rider = findDescendant(scene.getRootNode(), "rider_torso");
  ASSERT_NE(rider, nullptr);
  EXPECT_NE(rider->getComponent<PhRigidBodyComponent3d>(), nullptr);

  PhScene3d reloaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      reloaded, PhScene3dArchive::saveScene(scene), nullptr, nullptr));
  EXPECT_EQ(movingCount(reloaded.buildPhysicsSnapshot()), 3);

  char error[512] = {};
  mjModel *source =
      mj_loadXML(path.string().c_str(), nullptr, error, sizeof(error));
  ASSERT_NE(source, nullptr) << error;
  EXPECT_EQ(source->nlight, 3);
  int nativeMovingCount = 0;
  for (int geom = 0; geom < source->ngeom; ++geom) {
    const mjtNum *velocity = source->geom_surfacevel + 6 * geom;
    if (mju_norm(velocity, 3) > 0.0 || mju_norm(velocity + 3, 3) > 0.0)
      ++nativeMovingCount;
  }
  EXPECT_EQ(nativeMovingCount, 3);
  mj_deleteModel(source);
}

TEST(PhantomMujocoImportTest, TreadmillSweepsRiderAcrossBackends) {
  const auto path = std::filesystem::path(__FILE__).parent_path() / "data" /
                    "surfacevel" / "treadmill.xml";
  PhScene3d scene;
  auto *importedRoot = importMujocoScene(path.string());
  ASSERT_NE(importedRoot, nullptr);
  scene.getRootNode()->addChild(importedRoot);
  auto *riderNode = findDescendant(scene.getRootNode(), "rider_torso");
  ASSERT_NE(riderNode, nullptr);
  auto *rider = riderNode->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(rider, nullptr);
  const std::string riderBodyId = rider->getId();

  const auto movingSnapshot = scene.buildPhysicsSnapshot();
  auto stationarySnapshot = movingSnapshot;
  for (auto &collider : stationarySnapshot.colliders) {
    collider.surfaceLinearVelocity.setZero();
    collider.surfaceAngularVelocity.setZero();
  }

  const auto run = [](PhPhysicsProvider &provider,
                      const PhPhysicsSceneSnapshot &snapshot) {
    auto world = provider.createWorld(snapshot.world);
    EXPECT_NE(world, nullptr);
    if (!world)
      return PhPhysicsWriteBack{};
    world->rebuild(snapshot);
    for (int step = 0; step < 300; ++step)
      world->step(1.0 / 120.0);
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    return writeBack;
  };
  const auto verify = [&](PhPhysicsProvider &provider) {
    SCOPED_TRACE(provider.name());
    const auto stationary = run(provider, stationarySnapshot);
    const auto moving = run(provider, movingSnapshot);
    const auto *stationaryRider = findBody(stationary, riderBodyId);
    const auto *movingRider = findBody(moving, riderBodyId);
    ASSERT_NE(stationaryRider, nullptr);
    ASSERT_NE(movingRider, nullptr);
    EXPECT_TRUE(std::isfinite(movingRider->worldTransform.position().x()));
    EXPECT_TRUE(std::isfinite(movingRider->worldTransform.position().y()));
    EXPECT_TRUE(std::isfinite(movingRider->worldTransform.position().z()));
    EXPECT_GT((movingRider->worldTransform.position() -
               stationaryRider->worldTransform.position())
                  .norm(),
              0.02f)
        << "the imported treadmill did not affect the rider torso";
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

TEST(PhantomMujocoImportTest, ImportsTactileMeshSensorsForEveryBackend) {
  const auto path =
      std::filesystem::path(__FILE__).parent_path() / "data" / "tactile.xml";
  PhScene3d scene;
  auto *importedRoot = importMujocoScene(path.string());
  ASSERT_NE(importedRoot, nullptr);
  scene.getRootNode()->addChild(importedRoot);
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

  auto *gear = findDescendant(scene.getRootNode(), "gear");
  ASSERT_NE(gear, nullptr);
  auto *gearCollider = findCollider(gear);
  ASSERT_NE(gearCollider, nullptr);
  ASSERT_NE(gearCollider->getShape().get(), nullptr);
  EXPECT_EQ(gearCollider->getShape()->getShapeType(),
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
          << sensorId << " did not observe its floor contact";

    reloaded.applyPhysicsWriteBack(latest);
    for (const auto &sensor : snapshot.tactileSensors) {
      auto *component = dynamic_cast<PhTactileSensorComponent3d *>(
          reloaded.findObjectById(sensor.sensorId));
      ASSERT_NE(component, nullptr);
      EXPECT_EQ(component->getValues().size(), 3u * sensor.positions.size());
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

// The basis change belongs on each object, not on a rotated root: with it at
// the root every node's own transform stays in MuJoCo's frame, so a body's
// position reads Z for what the viewport shows as Y and anything working in
// world space (a gizmo, another backend) is sent off along the wrong axis.
TEST(PhantomMujocoImportTest, ImportsIntoPhantomsFrameWithoutARotatedRoot) {
  constexpr const char *kPoseMjcf = R"MJCF(
<mujoco model="pose">
  <worldbody>
    <geom name="ground" type="plane" size="5 5 .05"/>
    <body name="high" pos="0.3 0 0.2">
      <freejoint/>
      <geom name="g" type="box" size=".1 .2 .3"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kPoseMjcf);
  PhScene3d scene;
  std::unique_ptr<PhNode3d> root(importMujocoScene(path));
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  // Nothing to compensate for at the root.
  const PhQuaternionf rootRotation = root->transform().rotation();
  EXPECT_NEAR(rootRotation.w(), 1.0f, 1e-5f);
  EXPECT_NEAR(rootRotation.x(), 0.0f, 1e-5f);

  // MuJoCo's z=0.2 is up, so it reads as Y here -- what the viewport shows.
  auto *body = findDescendant(root.get(), "high");
  ASSERT_NE(body, nullptr);
  const PhVector3f position = body->transform().position();
  EXPECT_NEAR(position.x(), 0.3f, 1e-5f);
  EXPECT_NEAR(position.y(), 0.2f, 1e-5f);
  EXPECT_NEAR(position.z(), 0.0f, 1e-5f);

  // Box extents follow the frame: MuJoCo's (.1 .2 .3) about x/y/z becomes
  // (.1 .3 .2) about Phantom's.
  auto *collider = findCollider(body);
  ASSERT_NE(collider, nullptr);
  ASSERT_NE(collider->getShape().get(), nullptr);
  const PhVector3f extents = collider->getShape()->getHalfExtents();
  EXPECT_NEAR(extents.x(), 0.1f, 1e-5f);
  EXPECT_NEAR(extents.y(), 0.3f, 1e-5f);
  EXPECT_NEAR(extents.z(), 0.2f, 1e-5f);

  // The MuJoCo backend consumes the common snapshot in Phantom coordinates.
  // It must not swap the already-converted Y/Z extents a second time.
  scene.getRootNode()->addChild(root.release());
  const auto snapshot = scene.buildPhysicsSnapshot();
  PhMujocoProvider provider;
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);

  PhPhysicsRaycastQuery query;
  query.origin = {0.3f, 2.0f, 0.0f};
  query.direction = {0.0f, -1.0f, 0.0f};
  query.distance = 5.0f;
  const auto result = physics->raycast(query);
  ASSERT_TRUE(result.hit);
  EXPECT_EQ(result.closest.nodeId, body->getId());
  EXPECT_NEAR(result.closest.distance, 1.5f, 1e-3f);
}

namespace {
// Count components of type T anywhere in the subtree.
template <typename T> int countComponents(PhNode3d *node) {
  if (!node)
    return 0;
  int n = static_cast<int>(node->getComponents<T>().size());
  for (auto *child : node->getChildren())
    n += countComponents<T>(child);
  return n;
}

// Adhesion actuators on a body: an actuator wired to a target body.
int countAdhesionActuators(PhNode3d *node) {
  if (!node)
    return 0;
  int n = 0;
  for (auto *a : node->getComponents<PhActuatorComponent3d>())
    if (a->getTargetBody().get())
      ++n;
  for (auto *child : node->getChildren())
    n += countAdhesionActuators(child);
  return n;
}

// True if any spatial tendon in the subtree carries a pulley branch.
bool hasPulleyTendon(PhNode3d *node) {
  if (!node)
    return false;
  for (auto *t : node->getComponents<PhTendonComponent3d>())
    for (const auto &att : t->getAttachments())
      if (att.pulleyDivisor > 0.0f)
        return true;
  for (auto *child : node->getChildren())
    if (hasPulleyTendon(child))
      return true;
  return false;
}

float bodyAngle(const PhPhysicsWriteBack &wb, const std::string &nodeId) {
  for (const auto &b : wb.bodies)
    if (b.nodeId == nodeId) {
      const float w = std::abs(b.worldTransform.rotation().w());
      return 2.0f * std::acos(std::min(w, 1.0f));
    }
  return -1.0f;
}
} // namespace

// An adhesion actuator drives a whole body (mjTRN_BODY), not a coordinate, so
// an importer that only maps joint/tendon transmissions drops it entirely --
// and with it the very mechanism an "active adhesion" model is about.
TEST(PhantomMujocoImportTest, ImportsAdhesionActuatorAsBodyTarget) {
  constexpr const char *kAdhesionMjcf = R"MJCF(
<mujoco model="adhesion">
  <worldbody>
    <geom name="floor" type="plane" size="2 2 .1"/>
    <body name="gripper" pos="0 0 0.2">
      <freejoint/>
      <geom name="pad" type="box" size=".05 .05 .01" gap=".02"/>
    </body>
  </worldbody>
  <actuator>
    <adhesion name="stick" body="gripper" ctrlrange="0 1" gain="5"/>
  </actuator>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kAdhesionMjcf);
  std::unique_ptr<PhNode3d> root(importMujocoScene(path));
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  auto *gripper = findDescendant(root.get(), "gripper");
  ASSERT_NE(gripper, nullptr);
  auto *actuator = gripper->getComponent<PhActuatorComponent3d>();
  ASSERT_NE(actuator, nullptr) << "adhesion actuator was dropped";
  ASSERT_NE(actuator->getTargetBody().get(), nullptr);
  EXPECT_EQ(actuator->getTargetBody().get()->getId(),
            gripper->getComponent<PhRigidBodyComponent3d>()->getId());
  EXPECT_NEAR(actuator->getGain(), 5.0f, 1e-4f);

  // It reaches the backend as a Body-target actuator carrying the gain.
  PhScene3d scene;
  scene.getRootNode()->addChild(root.release());
  const auto snapshot = scene.buildPhysicsSnapshot();
  const PhPhysicsActuatorDesc *adhesion = nullptr;
  for (const auto &a : snapshot.actuators)
    if (a.target == PhPhysicsActuatorTarget::Body)
      adhesion = &a;
  ASSERT_NE(adhesion, nullptr);
  EXPECT_NEAR(adhesion->gain, 5.0f, 1e-4f);

  // And the MuJoCo backend rebuilds and simulates it without failing to
  // compile.
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 30; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  ASSERT_FALSE(wb.bodies.empty());
  EXPECT_FALSE(std::isnan(wb.bodies[0].worldTransform.position().y()));
}

// A joint equality couples two coordinates (a parallel linkage). It is not a
// spatial joint, so it becomes a PhJointCouplingComponent3d, and driving the
// independent joint moves the dependent one by the polynomial ratio.
TEST(PhantomMujocoImportTest, ImportsJointCouplingEqualityAndCouplesMotion) {
  // Damping keeps the driven joint at a bounded, small angle so the quaternion
  // angle read back stays faithful (it folds past pi).
  constexpr const char *kCoupleMjcf = R"MJCF(
<mujoco model="couple">
  <option gravity="0 0 0"/>
  <worldbody>
    <body name="a" pos="0 0 1">
      <joint name="ja" type="hinge" axis="0 1 0" damping="1"/>
      <geom name="ga" type="capsule" fromto="0 0 0 0.4 0 0" size=".03"/>
    </body>
    <body name="b" pos="0 0.5 1">
      <joint name="jb" type="hinge" axis="0 1 0" damping="1"/>
      <geom name="gb" type="capsule" fromto="0 0 0 0.4 0 0" size=".03"/>
    </body>
  </worldbody>
  <equality>
    <joint joint1="jb" joint2="ja" polycoef="0 0.5 0 0 0"/>
  </equality>
  <actuator>
    <motor name="m" joint="ja" gear="1"/>
  </actuator>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kCoupleMjcf);
  PhNode3d *root = importMujocoScene(path);
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  // The equality became a coupling component on the model root (jb = 0.5 * ja).
  auto *coupling = root->getComponent<PhJointCouplingComponent3d>();
  ASSERT_NE(coupling, nullptr) << "joint equality was dropped";
  ASSERT_NE(coupling->getJointA().get(), nullptr);
  ASSERT_NE(coupling->getJointB().get(), nullptr);
  EXPECT_NEAR(coupling->getPolycoef()[1], 0.5f, 1e-5f);

  PhScene3d scene;
  scene.getRootNode()->addChild(root);
  const std::string aId = findDescendant(scene.getRootNode(), "a")->getId();
  const std::string bId = findDescendant(scene.getRootNode(), "b")->getId();

  // Command the independent joint (ja); the coupling must drag jb along.
  if (auto *node = findDescendant(scene.getRootNode(), "a"))
    if (auto *act = node->getComponent<PhActuatorComponent3d>())
      act->setControl(0.2f);

  auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.jointCouplings.size(), 1u);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 200; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const float angleA = bodyAngle(wb, aId);
  const float angleB = bodyAngle(wb, bId);
  ASSERT_GT(angleA, 0.05f) << "the driven joint did not move";
  ASSERT_LT(angleA, 1.5f) << "rotation too large to measure faithfully";
  // b tracks half of a (the polynomial ratio), well away from zero.
  EXPECT_NEAR(angleB, 0.5f * angleA, 0.2f * angleA + 0.02f);
}

// A spatial tendon routed through pulleys was rejected wholesale by the
// sites-only check. It must import, carrying the branch divisors, and simulate.
TEST(PhantomMujocoImportTest, ImportsPulleyTendon) {
  constexpr const char *kPulleyMjcf = R"MJCF(
<mujoco model="pulley">
  <worldbody>
    <site name="top" pos="0 0 1"/>
    <site name="mid" pos="0 0 0.6"/>
    <body name="w" pos="0.1 0 0.2">
      <freejoint/>
      <geom name="g" type="box" size=".05 .05 .05"/>
      <site name="hook" pos="0 0 0.05"/>
    </body>
  </worldbody>
  <tendon>
    <spatial range="0 0.6" limited="true">
      <site site="top"/>
      <site site="mid"/>
      <pulley divisor="2"/>
      <site site="mid"/>
      <site site="hook"/>
    </spatial>
  </tendon>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kPulleyMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  EXPECT_TRUE(hasPulleyTendon(scene.getRootNode()))
      << "pulley tendon was dropped or lost its branch divisor";

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.tendons.size(), 1u);
  bool sawDivisor = false;
  for (const auto &att : snapshot.tendons[0].attachments)
    if (att.pulleyDivisor > 0.0f)
      sawDivisor = true;
  EXPECT_TRUE(sawDivisor);

  // The MuJoCo backend re-emits the pulley and simulates without diverging.
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 120.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  ASSERT_FALSE(wb.bodies.empty());
  for (const auto &b : wb.bodies)
    EXPECT_LT(std::abs(b.worldTransform.position().norm()), 100.0f);
}

namespace {
// The real MuJoCo sample: two adhesion actuators, two joint-coupling
// equalities, and one pulley tendon, plus <replicate> and <size>.
constexpr const char *kActiveAdhesionMjcf = R"MJCF(
<mujoco model="Active adhesion example">
  <option viscosity="1"/>
  <size memory="10M"/>
  <default>
    <joint damping=".3" axis="0 1 0"/>
    <geom type="box" friction=".5"/>
    <default class="active_adhesion">
      <geom rgba=".8 .5 .5 1" gap=".01"/>
    </default>
    <default class="object">
      <geom rgba=".5 .8 .5 1" density="100"/>
    </default>
  </default>
  <worldbody>
    <body name="two crates">
      <joint name="conveyor" type="slide" damping="100" axis="1 0 0"/>
      <geom size=".2 .1 .01" pos="0 0 -.01"/>
    </body>
    <body name="arm1" pos="-.1 0 .3">
      <joint name="arm1"/>
      <geom type="cylinder" size=".015 .01" zaxis="0 1 0"/>
      <geom type="capsule" size=".01" fromto="0 0 0 -.12 0 -.07"/>
      <body name="arm2" pos="-.12 0 -.07">
        <joint name="arm2"/>
        <geom type="cylinder" size=".015 .01" zaxis="0 1 0"/>
        <geom type="capsule" size=".01" fromto="0 0 0 .12 0 -.07"/>
        <body name="4boxes" pos=".12 0 -.08" childclass="active_adhesion">
          <joint name="arm3" damping=".01" pos="0 -.03 0"/>
          <geom size=".015 .015 .01" pos="0.015 0.015 0"/>
        </body>
      </body>
    </body>
    <body name="winch" pos="-.01 0 .35">
      <joint name="winch" damping="1"/>
      <geom type="cylinder" size=".015 .01" zaxis="0 1 0"/>
      <geom type="capsule" size=".01" fromto="0 0 0 .1 0 .05"/>
      <site name="anchor" pos=".1 0 .04"/>
    </body>
    <site name="pulley" pos=".1 0 .32"/>
    <site name="hook_left" pos=".08 0 .3"/>
    <site name="hook_right" pos=".12 0 .3"/>
    <body name="sphere" pos=".1 0 .2" childclass="active_adhesion">
      <freejoint/>
      <geom type="sphere" size=".03" priority="2" gap=".03"/>
      <site name="pin_left" pos="-.025 0 .025"/>
      <site name="pin_right" pos=".025 0 .025"/>
    </body>
    <replicate count="2" offset=".025 0 0">
      <body pos=".06 -.04 .05">
        <joint type="slide" axis="1 0 0"/>
        <geom type="sphere" size=".012" rgba=".5 .8 .5 1" condim="1"/>
      </body>
    </replicate>
  </worldbody>
  <equality>
    <joint joint1="arm1" joint2="arm2" polycoef="0 -.5 0 0 0"/>
    <joint joint1="arm3" joint2="arm1"/>
  </equality>
  <tendon>
    <spatial range="0 .19" limited="true" solreflimit=".01 2">
      <site site="anchor"/>
      <site site="pulley"/>
      <pulley divisor="3"/>
      <site site="pulley"/>
      <site site="hook_left"/>
      <site site="pin_left"/>
      <pulley divisor="3"/>
      <site site="pulley"/>
      <site site="hook_right"/>
      <site site="pin_right"/>
    </spatial>
  </tendon>
  <actuator>
    <position name="conveyor" joint="conveyor" ctrlrange="-.2 .2" ctrllimited="true" kp="400"/>
    <position name="arm" joint="arm2" ctrlrange="-.8 1" ctrllimited="true" kp="10"/>
    <adhesion name="adhere_arm" body="4boxes" ctrlrange="0 1" gain="5"/>
    <position name="winch" joint="winch" ctrlrange="-.7 .5" ctrllimited="true" kp="10"/>
    <adhesion name="adhere_winch" body="sphere" ctrlrange="0 1" gain="5"/>
  </actuator>
</mujoco>
)MJCF";
} // namespace

// End to end: the model that motivated this work must import its two adhesion
// actuators, two joint couplings and pulley tendon, and simulate on the MuJoCo
// backend without diverging.
TEST(PhantomMujocoImportTest, LoadsActiveAdhesionModel) {
  const std::string path = writeTempMjcf(kActiveAdhesionMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  PhNode3d *root = scene.getRootNode();
  EXPECT_EQ(countAdhesionActuators(root), 2);
  EXPECT_EQ(countComponents<PhJointCouplingComponent3d>(root), 2);
  EXPECT_TRUE(hasPulleyTendon(root));

  const auto snapshot = scene.buildPhysicsSnapshot();
  EXPECT_EQ(snapshot.jointCouplings.size(), 2u);
  int adhesion = 0, pulleyTendons = 0;
  for (const auto &a : snapshot.actuators)
    if (a.target == PhPhysicsActuatorTarget::Body)
      ++adhesion;
  for (const auto &t : snapshot.tendons)
    for (const auto &att : t.attachments)
      if (att.pulleyDivisor > 0.0f) {
        ++pulleyTendons;
        break;
      }
  EXPECT_EQ(adhesion, 2);
  EXPECT_EQ(pulleyTendons, 1);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 100; ++i)
    world->step(1.0 / 120.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  ASSERT_FALSE(wb.bodies.empty());
  for (const auto &b : wb.bodies) {
    EXPECT_FALSE(std::isnan(b.worldTransform.position().x()));
    EXPECT_LT(std::abs(b.worldTransform.position().norm()), 100.0f);
  }
}

// Loads the real MuJoCo sample file straight from disk when it is present,
// confirming the full model (replicate-expanded 64 spheres, adhesion, joint
// couplings, pulley tendon) imports and simulates end to end.
TEST(PhantomMujocoImportTest, LoadsActiveAdhesionFileFromDisk) {
  const char *candidates[] = {
      "/home/buresu/新しいフォルダ/mujoco-3.10.0/model/adhesion/"
      "active_adhesion.xml",
  };
  std::string path;
  for (const char *c : candidates)
    if (std::filesystem::exists(c)) {
      path = c;
      break;
    }
  if (path.empty())
    GTEST_SKIP() << "active_adhesion.xml not present on this machine";

  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  PhNode3d *root = scene.getRootNode();
  EXPECT_EQ(countAdhesionActuators(root), 2);
  EXPECT_EQ(countComponents<PhJointCouplingComponent3d>(root), 2);
  EXPECT_TRUE(hasPulleyTendon(root));

  const auto snapshot = scene.buildPhysicsSnapshot();
  EXPECT_GT(snapshot.bodies.size(), 60u); // replicate-expanded spheres

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 120.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  ASSERT_FALSE(wb.bodies.empty());
  for (const auto &b : wb.bodies)
    EXPECT_FALSE(std::isnan(b.worldTransform.position().x()));
}

// Regression: a joint coupling (and every intra-scene PhRef, e.g. a joint's
// connectedBody) must survive the save/reopen the editor performs. The refs
// serialize by object id and resolve back to the reloaded scene's objects.
TEST(PhantomMujocoImportTest, CouplingJointRefsSurviveReload) {
  constexpr const char *kMjcf = R"MJCF(
<mujoco model="couple">
  <worldbody>
    <body name="a" pos="0 0 1"><joint name="ja" type="hinge" axis="0 1 0"/>
      <geom name="ga" type="capsule" fromto="0 0 0 0.4 0 0" size=".03"/>
      <body name="b" pos="0.4 0 0"><joint name="jb" type="hinge" axis="0 1 0"/>
        <geom name="gb" type="capsule" fromto="0 0 0 0.4 0 0" size=".03"/>
      </body>
    </body>
  </worldbody>
  <equality><joint joint1="jb" joint2="ja" polycoef="0 0.5 0 0 0"/></equality>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kMjcf);

  // Save the imported scene to an archive, then let the original scene (and its
  // registered objects) be destroyed before loading -- a true save/reopen, so
  // the reloaded references must resolve to the reloaded scene's own joints.
  PhArchive archive;
  {
    PhScene3d scene;
    scene.getRootNode()->addChild(importMujocoScene(path));
    std::remove(path.c_str());
    PhJointCouplingComponent3d *c = nullptr;
    std::function<void(PhNode3d *)> walk = [&](PhNode3d *n) {
      if (auto *comp = n->getComponent<PhJointCouplingComponent3d>())
        c = comp;
      for (auto *ch : n->getChildren())
        walk(ch);
    };
    walk(scene.getRootNode());
    ASSERT_NE(c, nullptr);
    EXPECT_NE(c->getJointA().get(), nullptr) << "ref lost at import";
    EXPECT_NE(c->getJointB().get(), nullptr) << "ref lost at import";
    archive = PhScene3dArchive::saveScene(scene);
  }

  PhScene3d loaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(loaded, archive, nullptr, nullptr));
  PhJointCouplingComponent3d *c2 = nullptr;
  std::function<void(PhNode3d *)> walk2 = [&](PhNode3d *n) {
    if (auto *comp = n->getComponent<PhJointCouplingComponent3d>())
      c2 = comp;
    for (auto *ch : n->getChildren())
      walk2(ch);
  };
  walk2(loaded.getRootNode());
  ASSERT_NE(c2, nullptr);

  // The reloaded coupling's joints resolve, and they are the reloaded scene's
  // own joint components (found within its tree), not stragglers.
  auto *ja = c2->getJointA().get();
  auto *jb = c2->getJointB().get();
  ASSERT_NE(ja, nullptr) << "coupling jointA lost on reload";
  ASSERT_NE(jb, nullptr) << "coupling jointB lost on reload";
  auto inLoadedTree = [&](PhJointComponent3d *j) {
    bool found = false;
    std::function<void(PhNode3d *)> w = [&](PhNode3d *n) {
      for (auto *comp : n->getComponents<PhJointComponent3d>())
        if (comp == j)
          found = true;
      for (auto *ch : n->getChildren())
        w(ch);
    };
    w(loaded.getRootNode());
    return found;
  };
  EXPECT_TRUE(inLoadedTree(ja));
  EXPECT_TRUE(inLoadedTree(jb));

  // The joint's own connectedBody PhRef (the same reference mechanism) also
  // survives the round trip.
  auto *bNode = findDescendant(loaded.getRootNode(), "b");
  ASSERT_NE(bNode, nullptr);
  auto *jc = bNode->getComponent<PhJointComponent3d>();
  ASSERT_NE(jc, nullptr);
  EXPECT_NE(jc->getConnectedBody().get(), nullptr)
      << "joint connectedBody lost on reload";
}

// A geom whose rgba alpha is below one (MJCF's translucent walls) imports as a
// transparent material so it renders blended, and the flag survives a reload.
TEST(PhantomMujocoImportTest, TranslucentGeomImportsAsTransparentMaterial) {
  constexpr const char *kMjcf = R"MJCF(
<mujoco model="glass">
  <worldbody>
    <geom name="wall" type="box" size=".1 .1 .1" rgba=".5 .5 .5 .4"/>
    <geom name="solid" type="box" size=".1 .1 .1" pos="1 0 0" rgba=".5 .5 .5 1"/>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kMjcf);
  auto container = std::make_shared<PhMujocoContainer3dResource>();
  ASSERT_TRUE(container->loadSource(path));
  std::remove(path.c_str());

  bool wallTransparent = false, solidOpaque = true, sawWall = false,
       sawSolid = false;
  for (const auto &m : container->getMaterials()) {
    auto *pbr = dynamic_cast<PhPbrMaterial3dResource *>(m.material.get());
    if (!pbr)
      continue;
    if (m.name == "wall") {
      sawWall = true;
      wallTransparent = pbr->getTransparent();
    } else if (m.name == "solid") {
      sawSolid = true;
      solidOpaque = !pbr->getTransparent();
    }
  }
  EXPECT_TRUE(sawWall);
  EXPECT_TRUE(sawSolid);
  EXPECT_TRUE(wallTransparent) << "alpha<1 geom should be transparent";
  EXPECT_TRUE(solidOpaque) << "alpha==1 geom should stay opaque";
}

// A MuJoCo <position> is a fixed-gain servo: it must import as a Position
// actuator carrying its feedback gain (kp), not a plain motor. A motor applies
// zero force at control 0, so a servo-held joint (an arm, a winch) would sag or
// swing free under gravity instead of holding its target.
TEST(PhantomMujocoImportTest, ImportsPositionServoWithGain) {
  constexpr const char *kMjcf = R"MJCF(
<mujoco model="servo">
  <worldbody>
    <body name="arm" pos="0 0 1">
      <joint name="j" type="hinge" axis="0 1 0"/>
      <geom type="capsule" fromto="0 0 0 0.5 0 0" size=".03"/>
    </body>
  </worldbody>
  <actuator>
    <position name="p" joint="j" kp="10" ctrlrange="-1 1" ctrllimited="true"/>
    <motor name="m" joint="j" gear="2"/>
  </actuator>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kMjcf);
  std::unique_ptr<PhNode3d> root(importMujocoScene(path));
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  auto *arm = findDescendant(root.get(), "arm");
  ASSERT_NE(arm, nullptr);
  const auto actuators = arm->getComponents<PhActuatorComponent3d>();
  const PhActuatorComponent3d *servo = nullptr, *motor = nullptr;
  for (auto *a : actuators) {
    if (a->getActuatorType() == PhPhysicsActuatorType::Position)
      servo = a;
    else if (a->getActuatorType() == PhPhysicsActuatorType::Motor)
      motor = a;
  }
  ASSERT_NE(servo, nullptr) << "position actuator imported as a motor";
  EXPECT_NEAR(servo->getGain(), 10.0f, 1e-4f) << "servo lost its kp";
  ASSERT_NE(motor, nullptr);
  EXPECT_NEAR(motor->getGear(), 2.0f, 1e-4f);
}

// End to end: a mechanism held by servos and a tendon (the winch that suspends
// the adhesion sphere) must hold its pose. With the servos imported as motors
// the winch swings free, its tendon anchor moves, and the hanging sphere both
// drops too far and creeps sideways. Reproducing the servos makes the Phantom
// pipeline match the original model loaded straight into MuJoCo.
TEST(PhantomMujocoImportTest, ServoHeldSphereMatchesReference) {
  const char *path = "/home/buresu/新しいフォルダ/mujoco-3.10.0/model/adhesion/"
                     "active_adhesion.xml";
  if (!std::filesystem::exists(path))
    GTEST_SKIP() << "active_adhesion.xml not present";

  // Reference: original file straight into MuJoCo (Z-up; model X == Phantom X,
  // model Z == Phantom Y).
  double refX = 0.0, refZ = 0.0;
  {
    char err[512] = {};
    mjModel *m = mj_loadXML(path, nullptr, err, sizeof(err));
    ASSERT_NE(m, nullptr) << err;
    mjData *d = mj_makeData(m);
    const int sphere = mj_name2id(m, mjOBJ_BODY, "sphere");
    ASSERT_GE(sphere, 0);
    for (int i = 0; i < 1000; ++i)
      mj_step(m, d);
    refX = d->xpos[3 * sphere + 0];
    refZ = d->xpos[3 * sphere + 2];
    mj_deleteData(d);
    mj_deleteModel(m);
  }

  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  auto *sphereNode = findDescendant(scene.getRootNode(), "sphere");
  ASSERT_NE(sphereNode, nullptr);
  const std::string sphereId = sphereNode->getId();
  const float startX =
      PhTransformf(sphereNode->getWorldMatrix()).position().x();

  auto snapshot = scene.buildPhysicsSnapshot();
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 1000; ++i)
    world->step(1.0 / 500.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *b = nullptr;
  for (const auto &body : wb.bodies)
    if (body.nodeId == sphereId)
      b = &body;
  ASSERT_NE(b, nullptr);

  // No sideways creep, and the sphere hangs at the reference height (Phantom Y
  // == model Z), rather than dropping through as it did when the winch swung.
  EXPECT_LT(std::abs(b->worldTransform.position().x() - startX), 0.02f)
      << "sphere drifted in X (servo-held winch swung free?)";
  EXPECT_NEAR(b->worldTransform.position().x(), refX, 0.02f);
  EXPECT_NEAR(b->worldTransform.position().y(), refZ, 0.03f);
}

// The imported world pins the MuJoCo backend; that choice must survive the
// editor's save/reload, or the scene falls back to another backend.
TEST(PhantomMujocoImportTest, ImportedWorldProviderSurvivesReload) {
  const std::string path = writeTempMjcf(kActiveAdhesionMjcf);
  PhArchive archive;
  {
    PhScene3d scene;
    scene.getRootNode()->addChild(importMujocoScene(path));
    std::remove(path.c_str());
    auto worlds = scene.getPhysicsWorlds();
    ASSERT_EQ(worlds.size(), 1u);
    EXPECT_EQ(worlds[0]->getProviderName(), "mujoco");
    archive = PhScene3dArchive::saveScene(scene);
  }
  PhScene3d loaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(loaded, archive, nullptr, nullptr));
  auto worlds = loaded.getPhysicsWorlds();
  ASSERT_EQ(worlds.size(), 1u);
  EXPECT_EQ(worlds[0]->getProviderName(), "mujoco")
      << "provider pin lost on reload -> falls back to another backend";
}

// A collider's frame in the physics snapshot must not depend on its body's
// world pose: the editor re-snapshots every render-interpolated frame, and any
// jitter here flips the MuJoCo backend's topology fingerprint and recompiles
// the model (resetting the sim), which threw the tendon-held sphere around.
TEST(PhantomMujocoImportTest, ColliderFrameIsPoseIndependent) {
  const std::string path = writeTempMjcf(kActiveAdhesionMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto a = scene.buildPhysicsSnapshot();

  // Nudge every dynamic body's world pose, as render interpolation would.
  std::function<void(PhNode3d *)> nudge = [&](PhNode3d *n) {
    if (n->getComponent<PhRigidBodyComponent3d>()) {
      auto p = n->transform().position();
      n->transform().setPosition({p.x() + 0.1234f, p.y() - 0.0567f, p.z()});
    }
    for (auto *c : n->getChildren())
      nudge(c);
  };
  nudge(scene.getRootNode());

  const auto b = scene.buildPhysicsSnapshot();

  ASSERT_EQ(a.colliders.size(), b.colliders.size());
  for (size_t i = 0; i < a.colliders.size(); ++i) {
    const auto &pa = a.colliders[i].localTransform;
    const auto &pb = b.colliders[i].localTransform;
    // Identical to the bit, not merely close: the fingerprint compares text.
    EXPECT_EQ(pa.position().x(), pb.position().x());
    EXPECT_EQ(pa.position().y(), pb.position().y());
    EXPECT_EQ(pa.position().z(), pb.position().z());
    EXPECT_EQ(pa.rotation().w(), pb.rotation().w());
    EXPECT_EQ(pa.rotation().x(), pb.rotation().x());
    EXPECT_EQ(pa.rotation().y(), pb.rotation().y());
    EXPECT_EQ(pa.rotation().z(), pb.rotation().z());
  }
}

namespace {
// A body with more than one joint (three stacked slide joints, as MuJoCo's
// <replicate> generates for a translation-only particle) is the shape that
// exposed the bug below: nothing else in this file has a multi-joint body.
constexpr const char *kMultiJointBodyMjcf = R"MJCF(
<mujoco model="multijoint">
  <worldbody>
    <geom name="floor" type="plane" size="1 1 0.1"/>
    <body name="particle" pos="0 0 0.5">
      <joint type="slide" axis="1 0 0"/>
      <joint type="slide" axis="0 1 0"/>
      <joint type="slide" axis="0 0 1"/>
      <geom name="ball" type="sphere" size=".05" condim="1"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
} // namespace

// Regression: the MuJoCo backend regenerates MJCF from the snapshot by walking
// childrenByParent, built by pushing a joint's body onto its parent's child
// list once per *joint*. A body driven by several joints (three stacked slides,
// not a single free/hinge/slide) was pushed several times, so the backend
// re-emitted the body once per joint -- several exactly-coincident, fully
// independent duplicates of the same body, all with hard, frictionless
// contact. They started overlapping and exploded apart on the first contact
// solve, which is what threw the model's replicate-generated ball pile
// sideways instead of letting it settle.
TEST(PhantomMujocoImportTest, MultiJointBodyIsNotDuplicated) {
  const std::string path = writeTempMjcf(kMultiJointBodyMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  auto *particle = findDescendant(scene.getRootNode(), "particle");
  ASSERT_NE(particle, nullptr);
  ASSERT_EQ(particle->getComponents<PhJointComponent3d>().size(), 3u);
  const std::string id = particle->getId();
  const float startX = PhTransformf(particle->getWorldMatrix()).position().x();
  const float startZ = PhTransformf(particle->getWorldMatrix()).position().z();

  const auto snapshot = scene.buildPhysicsSnapshot();
  // Exactly one body descriptor for the particle, however many joints drive it.
  int count = 0;
  for (const auto &b : snapshot.bodies)
    if (b.nodeId == id)
      ++count;
  ASSERT_EQ(count, 1) << "the multi-joint body appears more than once in the "
                         "snapshot -- it will be duplicated on rebuild";

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *body = nullptr;
  for (const auto &b : wb.bodies)
    if (b.nodeId == id)
      body = &b;
  ASSERT_NE(body, nullptr);
  // A single, cleanly-seated particle falls straight down and rests on the
  // floor -- it does not get kicked sideways by a coincident duplicate.
  EXPECT_NEAR(body->worldTransform.position().x(), startX, 0.01f);
  EXPECT_NEAR(body->worldTransform.position().z(), startZ, 0.01f);
  EXPECT_GT(body->worldTransform.position().y(), 0.0f);
  EXPECT_LT(body->worldTransform.position().y(), 0.5f);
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
  const char *path = "/home/buresu/新しいフォルダ/mujoco-3.10.0/model/adhesion/"
                     "active_adhesion.xml";
  if (!std::filesystem::exists(path))
    GTEST_SKIP() << "active_adhesion.xml not present";

  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhPhysicsServer>()) {
    auto ps = std::make_unique<PhPhysicsServer>();
    ps->initialize();
    engine.registerSubsystem<PhPhysicsServer>(std::move(ps));
  }
  auto *physicsServer = engine.getSubsystem<PhPhysicsServer>();
  const bool registeredHere = physicsServer->getProvider("mujoco") == nullptr;
  if (registeredHere)
    physicsServer->registerProvider(std::make_shared<PhMujocoProvider>());

  auto scene = std::make_shared<PhScene3d>();
  scene->getRootNode()->addChild(importMujocoScene(path));

  // The first ball's node id and its import-time (pre-play) local position,
  // captured before any Start -- this is what a correct restore must return
  // to after Stop.
  std::vector<PhNode3d *> balls;
  std::function<void(PhNode3d *)> collect = [&](PhNode3d *n) {
    if (n->getComponents<PhJointComponent3d>().size() == 3)
      balls.push_back(n);
    for (auto *c : n->getChildren())
      collect(c);
  };
  collect(scene->getRootNode());
  ASSERT_FALSE(balls.empty()) << "no replicate balls found in the model";
  const std::string firstBallId = balls[0]->getId();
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
    auto material = collider->getMaterial();
    ASSERT_NE(material.get(), nullptr) << label;
    EXPECT_NE(material->getSettings().get(), nullptr)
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
            firstBallBody->getLinearVelocity().x(),
            firstBallBody->getLinearVelocity().y(),
            firstBallBody->getLinearVelocity().z(), trace.back().x(),
            trace.back().y(), trace.back().z());
    return trace;
  };

  assertSettingsSurvive("before any play");

  // Session 1: run long enough for the balls to fall and settle.
  runtime.start();
  EXPECT_NEAR(firstBallBody->getLinearVelocity().norm(), 0.0f, 1e-5f)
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
  EXPECT_NEAR(firstBallBody->getLinearVelocity().norm(), 0.0f, 1e-5f)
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

  if (registeredHere)
    physicsServer->unregisterProvider("mujoco");
  PhEngine::getInstance().finalize();
}

// MuJoCo 3.12 lays interpolated flex nodes out as a grid of cells, and a
// negative flex_interp is a shell whose interior nodes belong to no body. The
// importer read them as one cell: a shell divided by zero (crashing the editor
// on the asset's thumbnail) and its interior nodes looked pinned to the world.
TEST(PhantomMujocoImportTest, ImportsMultiCellAndShellFlexesWithoutInventingPins) {
  for (const char *relative :
       {"flex/bunny_shell.xml", "flex/bunny_multicell.xml"}) {
    std::vector<std::filesystem::path> paths;
    if (const char *configured = std::getenv("MUJOCO_MODEL_DIR"))
      paths.emplace_back(std::filesystem::path(configured) / relative);
    paths.emplace_back(
        std::filesystem::path("/home/buresu/Desktop/mujoco-3.12.0/model") /
        relative);
    const auto path = std::ranges::find_if(
        paths, [](const auto &p) { return std::filesystem::exists(p); });
    if (path == paths.end())
      GTEST_SKIP() << relative << " (MuJoCo 3.12 sample) not present";

    SCOPED_TRACE(relative);
    PhScene3d scene;
    auto *imported = importMujocoScene(path->string());
    ASSERT_NE(imported, nullptr);
    scene.getRootNode()->addChild(imported);

    std::vector<PhDeformableComponent3d *> deformables;
    const auto collect = [&](auto &self, PhNode3d *node) -> void {
      for (auto *deformable : node->getComponents<PhDeformableComponent3d>())
        deformables.push_back(deformable);
      for (auto *child : node->getChildren())
        self(self, child);
    };
    collect(collect, scene.getRootNode());
    ASSERT_EQ(deformables.size(), 1u);
    EXPECT_TRUE(deformables[0]->getPins().empty());
    EXPECT_TRUE(deformables[0]->getFixedVertices().empty());
  }
}
