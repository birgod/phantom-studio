#include <codec/3d/Ph3dCodec.hpp>
#include <codec/3d/PhModelBounds.hpp>
#include <core/PhImage.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhCopyPlaces3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhPhysicsMaterialResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/3d/PhSkin3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/physics/PhActuatorComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhJointComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>

#include <cmath>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What a model calls the parts it publishes: what a user changes on one, and
// what refers to it, is kept under that name.

namespace {

// Hands out whatever it is told the file holds now.
class PartsCodec : public Ph3dCodecInterface {
public:
  Ph3dDecodeResult file;

  const char *name() const override { return "parts"; }
  const std::vector<std::string> &extensions() const override {
    static const std::vector<std::string> none;
    return none;
  }
  bool readable = true;
  // What it holds with "red" taken of its one set, where it has another.
  Ph3dDecodeResult red;

  bool decode(const std::string & /*filepath*/, Ph3dDecodeResult &out,
              const Ph3dDecodeParams &params) const override {
    if (!readable)
      return false;
    out = file;
    if (const auto it = params.find("variants"); it != params.end())
      if (const auto picks =
              it->second.getAs<std::map<std::string, PhVariant>>();
          picks && picks->contains("Car{look}"))
        out = red;
    return true;
  }
};

class PartsModel : public PhSceneContainer3dResource {
public:
  mutable PartsCodec codec;

protected:
  Ph3dCodecInterface *codecFor(const std::string & /*path*/) const override {
    return &codec;
  }
};

// One triangle, told apart by how far along X it is.
Ph3dDecodePrimitive triangle(std::string key, float x) {
  Ph3dDecodePrimitive primitive;
  primitive.key = std::move(key);
  primitive.mesh.vertices.resize(3);
  primitive.mesh.vertices[0].position = PhVector3f(x, 0.0f, 0.0f);
  return primitive;
}

Ph3dDecodeTexture pixel(std::string key, uint8_t value) {
  Ph3dDecodeTexture texture;
  texture.key = std::move(key);
  texture.data = PhByteArray(&value, 1);
  texture.width = texture.height = texture.channels = 1;
  return texture;
}

float xOf(const PhSceneContainer3dResource &model, const std::string &id) {
  const auto mesh = model.findMesh(id);
  if (!mesh || !mesh->mesh() || mesh->mesh()->vertices().empty())
    return -1.0f;
  return mesh->mesh()->vertices()[0].position.x();
}

} // namespace

PH_REGISTRATION {
  PhType<PartsModel>("PartsTestModel")
      .module("Test")
      .base<PhSceneContainer3dResource>();
}

TEST(PhModelParts, AreCalledByTheirPlaceWithoutAKey) {
  PartsModel model;
  model.codec.file.primitives = {triangle("", 1.0f), triangle("", 2.0f)};
  model.codec.file.materials.resize(1);
  model.codec.file.primitives[1].material = 0;
  ASSERT_TRUE(model.loadSource("a.parts"));
  EXPECT_FLOAT_EQ(xOf(model, "meshes/0"), 1.0f);
  EXPECT_FLOAT_EQ(xOf(model, "meshes/1"), 2.0f);
  EXPECT_NE(model.findMaterial("materials/0"), nullptr);
  EXPECT_NE(model.findMaterial("materials/default/0"), nullptr);
  ASSERT_NE(model.findPrimitive("primitives/1"), nullptr);
  EXPECT_EQ(model.findPrimitive("primitives/1")->materialId, "materials/0");
}

TEST(PhModelParts, AreCalledByTheirKeyWithOne) {
  PartsModel model;
  auto &file = model.codec.file;
  file.textures = {pixel("wood.png", 1)};
  file.materials.resize(1);
  file.materials[0].key = "Looks/Wood";
  file.materials[0].baseColorMap = 0;
  // The second claims what is another's already.
  file.primitives = {triangle("Table/Top", 1.0f), triangle("Table/Top", 2.0f)};
  file.primitives[0].material = 0;
  file.nodes.resize(1);
  file.nodes[0].name = "Table";
  file.nodes[0].primitives = {0, 1};
  ASSERT_TRUE(model.loadSource("a.parts"));
  EXPECT_NE(model.findTexture("textures/wood.png"), nullptr);
  EXPECT_NE(model.findResource("mat:materials/Looks/Wood"), nullptr);
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Table/Top"), 1.0f);
  EXPECT_FLOAT_EQ(xOf(model, "meshes/1"), 2.0f);
  ASSERT_NE(model.findNode("nodes/0"), nullptr);
  EXPECT_EQ(model.findNode("nodes/0")->primitiveIds,
            (std::vector<std::string>{"primitives/Table/Top", "primitives/1"}));
  EXPECT_NE(model.findPrimitive("primitives/Table/Top"), nullptr);
}

// The file gained a part before the ones that are read back.
TEST(PhModelParts, ComeBackAsThemselvesFromAFileThatChanged) {
  PartsModel model;
  auto &file = model.codec.file;
  file.primitives = {triangle("Top", 1.0f), triangle("Leg", 2.0f)};
  ASSERT_TRUE(model.loadSource("a.parts"));
  for (const char *id : {"meshes/Top", "meshes/Leg"}) {
    model.findMesh(id)->load();
    model.findMesh(id)->unload();
  }
  ASSERT_TRUE(model.findMesh("meshes/Leg")->needsOwnerContent());

  file.primitives = {triangle("Drawer", 3.0f), triangle("Top", 1.0f),
                     triangle("Leg", 2.0f)};
  model.refillContent();
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Top"), 1.0f);
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Leg"), 2.0f);
}

// An exporter writes each tree of a wood as a mesh of its own. Each stays a
// part under its own name, and what is the same is held once.
TEST(PhModelParts, HoldWhatIsTheSameOnce) {
  PartsModel model;
  auto &file = model.codec.file;
  file.primitives = {triangle("Oak", 1.0f), triangle("Birch", 1.0f),
                     triangle("Rock", 2.0f), triangle("Unwrapped", 1.0f)};
  file.primitives[3].mesh.secondTexCoords.resize(3);
  ASSERT_TRUE(model.loadSource("a.parts"));
  const auto oak = model.findMesh("meshes/Oak");
  const auto birch = model.findMesh("meshes/Birch");
  const auto rock = model.findMesh("meshes/Rock");
  const auto unwrapped = model.findMesh("meshes/Unwrapped");
  EXPECT_NE(oak, birch);
  EXPECT_EQ(oak->view().shape(), birch->view().shape());
  EXPECT_NE(oak->view().shape(), rock->view().shape());
  EXPECT_NE(oak->view().shape(), unwrapped->view().shape());
  EXPECT_EQ(oak->contentBytes() * 2, rock->contentBytes());

  // Let go and read back, too.
  for (const auto &mesh : {oak, birch}) {
    mesh->load();
    mesh->unload();
  }
  EXPECT_EQ(oak->mesh()->vertexCount(), 0u);
  model.refillContent();
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Birch"), 1.0f);
  EXPECT_EQ(oak->view().shape(), birch->view().shape());

  // What is done to one is not done to the other.
  oak->setMesh(std::make_shared<PhMesh3d>(*rock->mesh()));
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Oak"), 2.0f);
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Birch"), 1.0f);
}

// A picture on a model is seen small as often as near: it has smaller copies of
// itself for that, unless its texels are to be seen one by one.
TEST(PhModelParts, PicturesHaveMipmaps) {
  PartsModel model;
  auto &file = model.codec.file;
  file.textures = {pixel("wood.png", 1), pixel("blocks.png", 2)};
  file.textures[1].minFilter = PhTextureFilter::Nearest;
  ASSERT_TRUE(model.loadSource("a.parts"));
  const auto hasMipmaps = [&](const char *id) {
    return std::dynamic_pointer_cast<PhImageTextureResource>(
               model.findTexture(id))
        ->mipmaps();
  };
  EXPECT_TRUE(hasMipmaps("textures/wood.png"));
  EXPECT_FALSE(hasMipmaps("textures/blocks.png"));
}

// A camera and a light are on the nodes that name them, one each.
TEST(PhModelParts, StandWhereTheirNodesDo) {
  PartsModel model;
  Ph3dDecodeResult &file = model.codec.file;
  file.cameras.resize(1);
  file.cameras[0].key = "Shot";
  file.cameras[0].fieldOfView = 40.0f;
  file.cameras[0].aspectRatio = 1.5f;
  file.cameras[0].nearPlane = 0.2f;
  file.cameras[0].farPlane = 90.0f;
  file.cameras[0].lensShift = PhVector2f(0.25f, -0.5f);
  file.lights.resize(2);
  file.lights[1].kind = Ph3dDecodeLight::Kind::Disk;
  file.lights[1].size = PhVector2f(3.0f, 0.5f);
  file.lights[0].kind = Ph3dDecodeLight::Kind::Spot;
  file.lights[0].color = PhColor(1.0f, 0.5f, 0.0f, 1.0f);
  file.lights[0].intensity = 7.0f;
  file.lights[0].isInUnits = true;
  file.lights[0].range = 12.0f;
  file.lights[0].spotAngle = 20.0f;
  file.lights[0].innerSpotAngle = 10.0f;
  file.lights[0].castShadows = true;
  file.nodes.resize(5);
  file.nodes[4].name = "Dish";
  file.nodes[4].light = 1;
  file.nodes[0].name = "Eye";
  file.nodes[0].camera = 0;
  file.nodes[1].name = "Lamp";
  file.nodes[1].light = 0;
  file.nodes[2].name = "Other";
  file.nodes[2].light = 0;
  file.nodes[3].name = "None";
  file.nodes[3].light = 5;
  ASSERT_TRUE(model.loadSource("a.parts"));
  ASSERT_NE(model.findCamera("cameras/Shot"), nullptr);
  EXPECT_NE(model.findLight("lights/0"), nullptr);

  const auto root = PhScene3dArchive::instantiateContainer(model);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(root->findByPath("Eye"), nullptr);
  auto *camera = root->findByPath("Eye")->getComponent<PhCameraComponent3d>();
  ASSERT_NE(camera, nullptr);
  EXPECT_FLOAT_EQ(camera->fieldOfView(), 40.0f);
  EXPECT_FLOAT_EQ(camera->aspectRatio(), 1.5f);
  EXPECT_FLOAT_EQ(camera->nearPlane(), 0.2f);
  EXPECT_FLOAT_EQ(camera->farPlane(), 90.0f);
  EXPECT_FLOAT_EQ(camera->lensShift().x(), 0.25f);
  EXPECT_FLOAT_EQ(camera->lensShift().y(), -0.5f);

  auto *lamp = root->findByPath("Lamp")->getComponent<PhLightComponent3d>();
  auto *other = root->findByPath("Other")->getComponent<PhLightComponent3d>();
  ASSERT_NE(lamp, nullptr);
  ASSERT_NE(other, nullptr);
  EXPECT_NE(lamp, other);
  EXPECT_EQ(lamp->lightType(), PhLightComponent3d::LightType::Spot);
  EXPECT_FLOAT_EQ(lamp->color().g, 0.5f);
  EXPECT_FLOAT_EQ(lamp->intensity(), 7.0f);
  EXPECT_EQ(lamp->unit(), PhLightComponent3d::LightUnit::Candela);
  EXPECT_FLOAT_EQ(lamp->range(), 12.0f);
  EXPECT_FLOAT_EQ(lamp->spotAngle(), 20.0f);
  EXPECT_FLOAT_EQ(lamp->innerSpotAngle(), 10.0f);
  EXPECT_TRUE(lamp->castShadows());
  auto *dish = root->findByPath("Dish")->getComponent<PhLightComponent3d>();
  ASSERT_NE(dish, nullptr);
  EXPECT_EQ(dish->lightType(), PhLightComponent3d::LightType::Disk);
  EXPECT_EQ(dish->unit(), PhLightComponent3d::LightUnit::Relative);
  EXPECT_FLOAT_EQ(dish->areaWidth(), 3.0f);
  EXPECT_FLOAT_EQ(dish->areaHeight(), 0.5f);
  EXPECT_EQ(root->findByPath("None")->getComponent<PhLightComponent3d>(),
            nullptr);
}

// It is the model that is scaled, wherever its nodes are; its meshes are the
// file's.
TEST(PhModelParts, StandAsLargeAsTheModelIsSaidToBe) {
  PartsModel model;
  Ph3dDecodeResult &file = model.codec.file;
  file.primitives = {triangle("Top", 100.0f)};
  file.nodes.resize(2);
  file.nodes[0].name = "Table";
  file.nodes[0].primitives = {0};
  file.nodes[0].position = PhVector3f(300.0f, 0.0f, 0.0f);
  file.nodes[0].scale = PhVector3f(2.0f, 2.0f, 2.0f);
  file.nodes[1].name = "Top";
  file.nodes[1].parent = 0;
  file.nodes[1].position = PhVector3f(0.0f, 50.0f, 0.0f);
  ASSERT_TRUE(model.loadSource("a.parts"));
  for (const float wrong : {0.0f, -1.0f, std::nanf("")})
    model.setScale(wrong);
  EXPECT_FLOAT_EQ(model.scale(), 1.0f);
  const auto topOf = [&model] {
    const auto root = PhScene3dArchive::instantiateContainer(model);
    PhNode3d *top = root->findByPath("Top");
    if (!top)
      top = root->findByPath("Table/Top");
    return (top->worldMatrix().toEigen() * Eigen::Vector4f(1, 0, 0, 1))
        .head<3>()
        .eval();
  };
  const Eigen::Vector3f before = topOf();
  EXPECT_FLOAT_EQ(before.x(), 302.0f);
  EXPECT_FLOAT_EQ(before.y(), 100.0f);
  model.setScale(0.01f);
  EXPECT_TRUE(topOf().isApprox(before * 0.01f, 1e-5f)) << topOf();
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Top"), 100.0f);
}

namespace {

// The paths of all that is under the node, and of what is drawn where.
void addPaths(const PhNode3d &node, const std::string &path,
              std::map<std::string, Eigen::Vector3f> &found) {
  for (const auto *child : node.children()) {
    const std::string at =
        path.empty() ? child->name() : path + "/" + child->name();
    found[at] = (child->worldMatrix().toEigen() * Eigen::Vector4f(1, 2, 3, 1))
                    .head<3>();
    addPaths(*child, at, found);
  }
}

std::map<std::string, Eigen::Vector3f>
placesOf(const PhSceneContainer3dResource &model) {
  std::map<std::string, Eigen::Vector3f> found;
  if (const auto root = PhScene3dArchive::instantiateContainer(model))
    addPaths(*root, {}, found);
  return found;
}

std::vector<std::string>
pathsOf(const std::map<std::string, Eigen::Vector3f> &places) {
  std::vector<std::string> paths;
  for (const auto &[path, place] : places)
    paths.push_back(path);
  return paths;
}

Ph3dDecodeNode nodeOf(std::string name, int parent,
                      std::vector<int> primitives = {}) {
  Ph3dDecodeNode node;
  node.name = std::move(name);
  node.parent = parent;
  node.primitives = std::move(primitives);
  return node;
}

const PhQuaternionf kQuarter(0.70710678f, 0.70710678f, 0.0f, 0.0f);

} // namespace

// As a site writes a model: turned, turned again by what it came from, and each
// thing a node around its mesh.
TEST(PhModelNodes, WhatOnlyWrapsAnotherIsLeftOut) {
  PartsModel model;
  Ph3dDecodeResult &file = model.codec.file;
  file.primitives = {triangle("Dress", 1.0f), triangle("Hat", 2.0f)};
  file.nodes = {nodeOf("Sketchfab_model", -1),  nodeOf("a.fbx", 0),
                nodeOf("RootNode", 1),          nodeOf("Dress", 2),
                nodeOf("Dress_Blue_0", 3, {0}), nodeOf("Hat", 2),
                nodeOf("Object_9", 5, {1})};
  file.nodes[0].rotation = kQuarter;
  file.nodes[1].scale = PhVector3f(0.5f, 0.5f, 0.5f);
  file.nodes[1].position = PhVector3f(0.0f, 1.0f, 2.0f);
  file.nodes[2].position = PhVector3f(4.0f, 0.0f, 0.0f);
  file.nodes[3].position = PhVector3f(0.0f, 5.0f, 0.0f);
  file.nodes[3].scale = PhVector3f(1.0f, 2.0f, 3.0f);
  file.nodes[5].position = PhVector3f(0.0f, 6.0f, 0.0f);
  file.nodes[6].rotation = kQuarter;
  ASSERT_TRUE(model.loadSource("a.parts"));

  EXPECT_FALSE(model.foldEmptyNodes());
  const auto before = placesOf(model);
  EXPECT_EQ(before.size(), 7u);
  model.setFoldEmptyNodes(true);
  const auto after = placesOf(model);
  EXPECT_EQ(pathsOf(after), (std::vector<std::string>{
                                "RootNode", "RootNode/Dress", "RootNode/Hat"}));
  const std::string wrapped = "Sketchfab_model/a.fbx/RootNode";
  EXPECT_TRUE(after.at("RootNode").isApprox(before.at(wrapped), 1e-5f));
  EXPECT_TRUE(after.at("RootNode/Dress")
                  .isApprox(before.at(wrapped + "/Dress/Dress_Blue_0"), 1e-5f));
  EXPECT_TRUE(after.at("RootNode/Hat")
                  .isApprox(before.at(wrapped + "/Hat/Object_9"), 1e-5f));
  // The file's own are as they were.
  EXPECT_EQ(model.nodeCount(), 8u);
}

// The two turns undo each other, so nothing is between the things and the root.
TEST(PhModelNodes, TheRootTakesWhatStandsWhereItDoes) {
  PartsModel model;
  Ph3dDecodeResult &file = model.codec.file;
  file.primitives = {triangle("A", 1.0f), triangle("B", 2.0f)};
  file.nodes = {nodeOf("Sketchfab_model", -1), nodeOf("a.fbx", 0),
                nodeOf("A", 1, {0}), nodeOf("B", 1, {1})};
  file.nodes[0].rotation = kQuarter;
  file.nodes[1].rotation = kQuarter.inverse();
  ASSERT_TRUE(model.loadSource("a.parts"));
  model.setFoldEmptyNodes(true);
  EXPECT_EQ(pathsOf(placesOf(model)), (std::vector<std::string>{"A", "B"}));

  // Of one thing it is the thing.
  file.nodes = {nodeOf("Apple", -1, {0})};
  ASSERT_TRUE(model.loadSource("a.parts"));
  const auto apple = PhScene3dArchive::instantiateContainer(model);
  EXPECT_EQ(apple->childCount(), 0u);
  EXPECT_NE(apple->getComponent<PhMeshComponent3d>(), nullptr);
}

TEST(PhModelNodes, APivotAndAShearStay) {
  PartsModel model;
  Ph3dDecodeResult &file = model.codec.file;
  file.primitives = {triangle("A", 1.0f)};
  // A wheel turns about its own place, which is not its mesh's.
  file.nodes = {nodeOf("Car", -1), nodeOf("Wheel", 0), nodeOf("Tyre", 1, {0}),
                nodeOf("Body", 0), nodeOf("Paint", 3, {0})};
  file.nodes[1].position = PhVector3f(1.0f, 0.0f, 0.0f);
  file.nodes[2].position = PhVector3f(0.0f, 1.0f, 0.0f);
  // Drawn out along what the one in it is turned from.
  file.nodes[3].scale = PhVector3f(1.0f, 3.0f, 1.0f);
  file.nodes[4].rotation = PhQuaternionf(0.9238795f, 0.3826834f, 0.0f, 0.0f);
  ASSERT_TRUE(model.loadSource("a.parts"));
  model.setFoldEmptyNodes(true);
  EXPECT_EQ(
      pathsOf(placesOf(model)),
      (std::vector<std::string>{"Body", "Body/Paint", "Wheel", "Wheel/Tyre"}));
}

// A skin and a clip find their nodes by path, and a clip may be another file's.
TEST(PhModelNodes, WhatSkinsAndClipsNameStays) {
  PartsModel model;
  Ph3dDecodeResult &file = model.codec.file;
  file.primitives = {triangle("A", 1.0f)};
  file.nodes = {nodeOf("Top", -1),       nodeOf("Armature", 0),
                nodeOf("Hips", 1),       nodeOf("Door", 0),
                nodeOf("Hinge", 3),      nodeOf("Lamp", 0),
                nodeOf("Lamp_0", 5, {0})};
  file.skins.resize(1);
  file.skins[0].joints = {2};
  file.animations.resize(1);
  file.animations[0].channels.resize(1);
  Ph3dDecodeChannel &channel = file.animations[0].channels[0];
  channel.node = 4;
  channel.times = {0.0f};
  channel.values = {0.0f, 0.0f, 0.0f};
  ASSERT_TRUE(model.loadSource("a.parts"));
  model.setFoldEmptyNodes(true);
  EXPECT_EQ(
      pathsOf(placesOf(model)),
      (std::vector<std::string>{"Top", "Top/Armature", "Top/Armature/Hips",
                                "Top/Door", "Top/Door/Hinge", "Top/Lamp"}));
}

TEST(PhModelBounds, HoldEverythingThatIsDrawn) {
  Ph3dDecodeResult file;
  EXPECT_FALSE(ph3dBounds(file).isValid());
  file.primitives = {triangle("", 2.0f)};
  EXPECT_FLOAT_EQ(ph3dBounds(file).max.x(), 2.0f);

  // Where a node and the one above it put it; what no node draws is not there.
  file.primitives.push_back(triangle("", 1000.0f));
  file.nodes.resize(2);
  file.nodes[0].scale = PhVector3f(0.5f, 0.5f, 0.5f);
  file.nodes[1].parent = 0;
  file.nodes[1].position = PhVector3f(4.0f, 6.0f, 0.0f);
  file.nodes[1].primitives = {0};
  PhAABB bounds = ph3dBounds(file);
  EXPECT_FLOAT_EQ(bounds.min.x(), 2.0f);
  EXPECT_FLOAT_EQ(bounds.max.x(), 3.0f);
  EXPECT_FLOAT_EQ(bounds.max.y(), 3.0f);

  // Many times over.
  file.copies.resize(1);
  file.copies[0].positions = {PhVector3f(0.0f, 0.0f, 0.0f),
                              PhVector3f(0.0f, 0.0f, 20.0f)};
  file.nodes[1].copies = 0;
  bounds = ph3dBounds(file);
  EXPECT_FLOAT_EQ(bounds.min.z(), 0.0f);
  EXPECT_FLOAT_EQ(bounds.max.z(), 10.0f);
  file.nodes[1].copies = -1;

  // A skinned one is where its joints are, not the node that draws it.
  file.skins.resize(1);
  file.skins[0].joints = {0};
  file.nodes[1].skin = 0;
  file.primitives[0].mesh.joints.resize(3);
  file.primitives[0].mesh.weights.resize(3, PhVector4f(1.0f, 0, 0, 0));
  bounds = ph3dBounds(file);
  EXPECT_FLOAT_EQ(bounds.min.x(), 0.0f);
  EXPECT_FLOAT_EQ(bounds.max.x(), 1.0f);
}

// What refers to a skin finds it again by what the file calls it.
TEST(PhModelParts, SkinsAreCalledByTheirKeys) {
  PartsModel model;
  Ph3dDecodeResult &file = model.codec.file;
  file.nodes.resize(1);
  file.skins.resize(2);
  file.skins[0].key = "Body";
  file.skins[1].key = "Hat";
  ASSERT_TRUE(model.loadSource("a.parts"));
  EXPECT_NE(model.findSkin("skins/Body"), nullptr);
  EXPECT_NE(model.findSkin("skins/Hat"), nullptr);
}

// Another variant is the same model: what a scene shows of it is still there,
// as it is now.
TEST(PhModelParts, StayThemselvesInAnotherVariant) {
  PartsModel model;
  auto &codec = model.codec;
  codec.file.primitives = {triangle("Body", 1.0f), triangle("Roof", 2.0f)};
  codec.file.materials.resize(1);
  codec.file.materials[0].key = "Paint";
  codec.file.primitives[0].material = 0;
  codec.file.variantSets = {
      {"Car{look}", "look", "Car", {"blue", "red"}, "blue", "blue"}};
  codec.red = codec.file;
  codec.red.primitives = {triangle("Rack", 5.0f), triangle("Body", 3.0f)};
  codec.red.primitives[1].material = 0;
  codec.red.materials[0].baseColor = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  codec.red.variantSets[0].selected = "red";
  ASSERT_TRUE(model.loadSource("a.parts"));
  ASSERT_EQ(model.variantSets().size(), 1u);

  const auto body = model.findMesh("meshes/Body");
  const auto roof = model.findMesh("meshes/Roof");
  const auto paint = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      model.findMaterial("materials/Paint"));
  ASSERT_NE(paint, nullptr);
  model.setVariants({{"Car{look}", PhVariant(std::string("red"))}});
  EXPECT_EQ(model.findMesh("meshes/Body"), body);
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Body"), 3.0f);
  EXPECT_EQ(model.findMaterial("materials/Paint"), paint);
  EXPECT_FLOAT_EQ(paint->baseColor().g, 0.0f);
  EXPECT_EQ(model.findMesh("meshes/Roof"), nullptr);
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Rack"), 5.0f);
  EXPECT_EQ(model.variantSets()[0].selected, "red");

  // One let go comes back as it is taken, not as the file says.
  body->load();
  body->unload();
  ASSERT_TRUE(body->needsOwnerContent());
  model.refillContent();
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Body"), 3.0f);

  model.setVariants({});
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Body"), 1.0f);
  EXPECT_EQ(model.findMesh("meshes/Roof"), roof);
  EXPECT_FLOAT_EQ(paint->baseColor().g, 1.0f);
}

// The file was written anew by what made it: what shows the model shows that,
// without being told of other parts.
TEST(PhModelParts, StayThemselvesWhenTheirFileIsReadAgain) {
  PartsModel model;
  auto &codec = model.codec;
  codec.file.primitives = {triangle("Body", 1.0f), triangle("Roof", 2.0f)};
  codec.file.materials.resize(1);
  codec.file.materials[0].key = "Paint";
  codec.file.primitives[0].material = 0;
  ASSERT_TRUE(model.loadSource("a.parts"));
  model.load();
  const auto body = model.findMesh("meshes/Body");
  const auto paint = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      model.findMaterial("materials/Paint"));
  ASSERT_NE(paint, nullptr);
  model.setScale(0.5f);

  codec.file.primitives = {triangle("Rack", 5.0f), triangle("Body", 3.0f)};
  codec.file.primitives[1].material = 0;
  codec.file.materials[0].baseColor = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  model.reload();
  EXPECT_EQ(model.findMesh("meshes/Body"), body);
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Body"), 3.0f);
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Rack"), 5.0f);
  EXPECT_EQ(model.findMesh("meshes/Roof"), nullptr);
  EXPECT_EQ(model.findMaterial("materials/Paint"), paint);
  EXPECT_FLOAT_EQ(paint->baseColor().g, 0.0f);
  EXPECT_FLOAT_EQ(model.scale(), 0.5f);

  // Half written, or gone: the model stays what it was, and is read where the
  // file went to.
  codec.readable = false;
  model.reload();
  EXPECT_FLOAT_EQ(xOf(model, "meshes/Body"), 3.0f);
  model.sourceMoved("b.parts");
  EXPECT_EQ(model.sourcePath(), "b.parts");

  // One that could not be read at first is there once it can.
  PartsModel late;
  late.codec.readable = false;
  EXPECT_FALSE(late.loadSource("a.parts"));
  late.load();
  late.codec.readable = true;
  late.codec.file = codec.file;
  late.reload();
  EXPECT_FLOAT_EQ(xOf(late, "meshes/Body"), 3.0f);
}

// A format that makes its parts anew: they are found by their names, and what
// shows one from before still has it whole.
TEST(PhModelParts, ANewOneTakesThePlaceOfTheOneBefore) {
  PhResourceServer server;
  ASSERT_TRUE(server.initialize());
  PartsModel model;
  model.setId("car");
  const auto before = std::make_shared<PhImageTextureResource>();
  before->setImage(PhImage::createSolid(2, 2, PhColor(1.0f, 0.0f, 0.0f, 1.0f)));
  model.addTexture("skin", "Skin", before);
  model.publishInto(server);
  model.publishInto(server);
  EXPECT_EQ(server.findById("car#tex:skin"), before);

  const auto after = std::make_shared<PhImageTextureResource>();
  model.addTexture("skin", "Skin", after);
  model.publishInto(server);
  EXPECT_EQ(server.findById("car#tex:skin"), after);
  EXPECT_NE(before->image(), nullptr);
  server.finalize();
}

TEST(PhModelParts, OfferTheirVariantsToChooseFrom) {
  PartsModel model;
  model.codec.file.primitives = {triangle("Body", 1.0f)};
  model.codec.file.variantSets = {
      {"A{look}", "look", "A", {"blue", "red"}, "blue", "blue"},
      {"B{look}", "look", "B", {"on"}, "", ""}};
  ASSERT_TRUE(model.loadSource("a.parts"));
  using Members = std::map<std::string, PhVariant>;
  const auto listed =
      model.getProperty("variantSets").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(listed);
  ASSERT_EQ(listed->size(), 2u);
  const auto first = (*listed)[0].getAs<Members>();
  ASSERT_TRUE(first);
  EXPECT_EQ(first->at("name").toString(), "A{look}");
  EXPECT_EQ(first->at("label").toString(), "look (A)");
  EXPECT_EQ(first->at("options").toString(),
            "\tAs in the file (blue)\nblue\nred");
}

// What a file scatters is one node with a copy at each place, in the engine's
// frame.
TEST(PhModelParts, StandWhereTheFileScattersThem) {
  PartsModel model;
  Ph3dDecodeResult &file = model.codec.file;
  file.primitives = {triangle("Leaf", 1.0f)};
  file.copies.resize(1);
  file.copies[0].key = "Tree/Leaf";
  file.copies[0].positions = {PhVector3f(1.0f, 2.0f, 3.0f),
                              PhVector3f(4.0f, 5.0f, 6.0f)};
  file.copies[0].rotations = {PhQuaternionf::Identity(),
                              PhQuaternionf(0.0f, 1.0f, 0.0f, 0.0f)};
  file.copies[0].scales = {PhVector3f::Ones(), PhVector3f(2.0f, 2.0f, 2.0f)};
  file.nodes.resize(1);
  file.nodes[0].name = "Leaf";
  file.nodes[0].primitives = {0};
  file.nodes[0].copies = 0;
  ph3dMirrorDepth(file);

  Ph3dDecodeResult flat = file;
  ph3dFlatten(flat);
  ASSERT_EQ(flat.primitives.size(), 2u);
  const PhVector3f second = flat.primitives[1].mesh.vertices[0].position;
  EXPECT_FLOAT_EQ(second.x(), 6.0f);
  EXPECT_FLOAT_EQ(second.y(), 5.0f);
  EXPECT_FLOAT_EQ(second.z(), -6.0f);

  ASSERT_TRUE(model.loadSource("a.parts"));
  const auto places = model.findPlaces("places/Tree/Leaf");
  ASSERT_NE(places, nullptr);
  EXPECT_EQ(places->count(), 2);
  const auto root = PhScene3dArchive::instantiateContainer(model);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(root->findByPath("Leaf"), nullptr);
  auto *copies =
      root->findByPath("Leaf")->getComponent<PhMeshCopiesComponent3d>();
  ASSERT_NE(copies, nullptr);
  EXPECT_EQ(copies->placement().shared(), places);
  EXPECT_EQ(copies->mesh().shared(), model.findMesh("meshes/Leaf"));
  EXPECT_EQ(copies->materials().size(), 1u);
  const auto &placed = copies->places();
  ASSERT_TRUE(placed.areKnown);
  ASSERT_EQ(placed.copies.size(), 2u);
  EXPECT_FLOAT_EQ(placed.copies[1].rows[3], 4.0f);
  EXPECT_FLOAT_EQ(placed.copies[1].rows[11], -6.0f);
  EXPECT_FLOAT_EQ(placed.copies[1].rows[0], 2.0f);

  // What a graph says goes before it, and it is back when that ends.
  auto data = std::make_shared<PhMeshCopyData>();
  data->positions = {PhVector3f::Zero()};
  copies->setData(data);
  EXPECT_EQ(copies->places().copies.size(), 1u);
  copies->setData(nullptr);
  EXPECT_EQ(copies->places().copies.size(), 2u);
}

namespace {

// A door on its frame, in right-handed axes.
Ph3dDecodeResult door() {
  Ph3dDecodeResult file;
  file.primitives = {triangle("Panel", 1.0f)};
  file.nodes.resize(3);
  file.nodes[0].name = "House";
  file.nodes[1].parent = 0;
  file.nodes[2].parent = 0;
  file.nodes[1].name = "Frame";
  file.nodes[2].name = "Door";
  file.nodes[2].primitives = {0};

  Ph3dDecodePhysics &physics = file.physics;
  physics.gravity = PhVector3f(0.0f, -5.0f, 1.0f);
  physics.bodies.resize(2);
  physics.bodies[0].node = 1;
  physics.bodies[0].motion = PhPhysicsBodyMotion::Static;
  physics.bodies[1].node = 2;
  physics.bodies[1].mass = 12.0f;
  physics.bodies[1].centerOfMass = PhVector3f(0.1f, 0.2f, 0.3f);
  physics.bodies[1].linearVelocity = PhVector3f(1.0f, 2.0f, 3.0f);
  physics.bodies[1].angularVelocity = PhVector3f(1.0f, 2.0f, 3.0f);
  physics.bodies[1].passes = {0};
  physics.shapes.resize(1);
  physics.shapes[0].name = "Panel";
  physics.shapes[0].key = "Door/Panel";
  physics.shapes[0].type = PhCollisionShapeType::ConvexHull;
  physics.shapes[0].primitive = 0;
  physics.surfaces.resize(1);
  physics.surfaces[0].key = "Looks/Wood";
  physics.surfaces[0].friction = 0.3f;
  physics.colliders.resize(1);
  physics.colliders[0].node = 2;
  physics.colliders[0].shape = 0;
  physics.colliders[0].surface = 0;
  physics.colliders[0].position = PhVector3f(0.0f, 1.0f, 2.0f);
  physics.colliders[0].layer = 2;
  physics.joints.resize(1);
  physics.joints[0].name = "Hinge";
  physics.joints[0].body = 1;
  physics.joints[0].to = 0;
  physics.joints[0].type = PhPhysicsJointType::Hinge;
  physics.joints[0].anchor = PhVector3f(1.0f, 2.0f, 3.0f);
  physics.joints[0].axis = PhVector3f(0.0f, 1.0f, 0.0f);
  physics.joints[0].lowerLimit = -0.5f;
  physics.joints[0].upperLimit = 1.5f;
  physics.joints[0].drive = Ph3dDecodePhysics::Drive{0.7f, 20.0f, 3.0f, 9.0f};
  return file;
}

void expectSame(const PhVector3f &a, const PhVector3f &b) {
  EXPECT_FLOAT_EQ(a.x(), b.x());
  EXPECT_FLOAT_EQ(a.y(), b.y());
  EXPECT_FLOAT_EQ(a.z(), b.z());
}

} // namespace

TEST(PhModelParts, MoveAndMeetAsTheFileSays) {
  PartsModel model;
  model.codec.file = door();
  ph3dMirrorDepth(model.codec.file);
  ASSERT_TRUE(model.loadSource("a.parts"));
  const auto root = PhScene3dArchive::instantiateContainer(model);
  ASSERT_NE(root, nullptr);

  const auto *world = root->getComponent<PhPhysicsWorldComponent3d>();
  ASSERT_NE(world, nullptr);
  expectSame(world->gravity(), {0.0f, -5.0f, -1.0f});

  auto *frame = root->findByPath("House/Frame");
  auto *panel = root->findByPath("House/Door");
  ASSERT_TRUE(frame && panel);
  auto *still = frame->getComponent<PhRigidBodyComponent3d>();
  auto *body = panel->getComponent<PhRigidBodyComponent3d>();
  ASSERT_TRUE(still && body);
  EXPECT_EQ(still->motionType(), PhPhysicsBodyMotion::Static);
  EXPECT_EQ(body->motionType(), PhPhysicsBodyMotion::Dynamic);
  EXPECT_FLOAT_EQ(body->mass(), 12.0f);
  // A place is mirrored in depth, a turn the other way about.
  expectSame(body->centerOfMass(), {0.1f, 0.2f, -0.3f});
  expectSame(body->linearVelocity(), {1.0f, 2.0f, -3.0f});
  expectSame(body->angularVelocity(), {-1.0f, -2.0f, 3.0f});
  EXPECT_EQ(body->collisionExclusions(),
            (std::vector<std::string>{still->id()}));

  const auto *collider = panel->getComponent<PhColliderComponent3d>();
  ASSERT_NE(collider, nullptr);
  EXPECT_EQ(collider->shape().shared(),
            model.findResource("shape:shapes/Door/Panel"));
  ASSERT_NE(collider->shape().get(), nullptr);
  EXPECT_EQ(collider->shape()->mesh().shared(), model.findMesh("meshes/Panel"));
  EXPECT_EQ(collider->material().shared(),
            model.findResource("surface:surfaces/Looks/Wood"));
  expectSame(collider->localTransform().position(), {0.0f, 1.0f, -2.0f});
  EXPECT_EQ(collider->layer(), 2u);

  auto *joint = panel->getComponent<PhJointComponent3d>();
  ASSERT_NE(joint, nullptr);
  EXPECT_EQ(joint->name(), "Hinge");
  EXPECT_EQ(joint->connectedBody().get(), still);
  expectSame(joint->anchor(), {1.0f, 2.0f, -3.0f});
  expectSame(joint->axis(), {0.0f, -1.0f, 0.0f});
  EXPECT_FLOAT_EQ(joint->lowerLimit(), -0.5f);
  EXPECT_FLOAT_EQ(joint->upperLimit(), 1.5f);

  const auto *drive = panel->getComponent<PhActuatorComponent3d>();
  ASSERT_NE(drive, nullptr);
  EXPECT_EQ(drive->targetJoint().get(), joint);
  EXPECT_EQ(drive->actuatorType(), PhPhysicsActuatorType::Position);
  EXPECT_FLOAT_EQ(drive->control(), 0.7f);
  EXPECT_FLOAT_EQ(drive->gain(), 20.0f);
  EXPECT_FLOAT_EQ(drive->damping(), 3.0f);
  EXPECT_FLOAT_EQ(drive->forceMax(), 9.0f);
}

// Another variant is the same model: what is placed has the shapes as they are
// now.
TEST(PhModelParts, KeepTheirShapesInAnotherVariant) {
  PartsModel model;
  auto &codec = model.codec;
  codec.file = door();
  codec.file.variantSets = {
      {"Car{look}", "look", "Car", {"blue", "red"}, "blue", "blue"}};
  codec.red = codec.file;
  codec.red.variantSets[0].selected = "red";
  auto &physics = codec.red.physics;
  physics.shapes.insert(physics.shapes.begin(), Ph3dDecodePhysics::Shape{});
  physics.surfaces[0].friction = 0.8f;
  ASSERT_TRUE(model.loadSource("a.parts"));
  const auto shape = model.collisionShape(0);
  const auto surface = model.collisionSurface(0);
  ASSERT_TRUE(shape && surface);

  model.setVariants({{"Car{look}", PhVariant(std::string("red"))}});
  EXPECT_EQ(model.collisionShape(1), shape);
  EXPECT_EQ(model.collisionSurface(0), surface);
  EXPECT_FLOAT_EQ(surface->friction(), 0.8f);

  // A file without any has none left over.
  codec.file.physics = {};
  ASSERT_TRUE(model.loadSource("a.parts"));
  model.setVariants({});
  EXPECT_TRUE(model.physics().empty());
  EXPECT_EQ(model.collisionShape(0), nullptr);
}

// A file that says what cannot be is placed without that.
TEST(PhModelParts, WhatPointsNowhereIsLeftOut) {
  PartsModel model;
  model.codec.file = door();
  auto &physics = model.codec.file.physics;
  physics.bodies[1].passes = {7, -1};
  physics.bodies.push_back({.node = 9});
  physics.shapes.push_back(
      {.type = PhCollisionShapeType::TriangleMesh, .primitive = 5});
  physics.colliders.push_back({.node = 2, .shape = 8});
  physics.colliders.push_back({.node = -1, .shape = 0});
  physics.colliders[0].surface = 4;
  physics.joints.push_back({.name = "Loose", .body = 1, .to = 2});
  physics.joints.push_back({.name = "Lost", .body = 6, .to = 0});
  ASSERT_TRUE(model.loadSource("a.parts"));
  const auto root = PhScene3dArchive::instantiateContainer(model);
  ASSERT_NE(root, nullptr);
  auto *panel = root->findByPath("House/Door");
  ASSERT_NE(panel, nullptr);
  EXPECT_EQ(panel->getComponents<PhColliderComponent3d>().size(), 1u);
  EXPECT_EQ(panel->getComponents<PhJointComponent3d>().size(), 1u);
  EXPECT_TRUE(panel->getComponent<PhRigidBodyComponent3d>()
                  ->collisionExclusions()
                  .empty());
}
