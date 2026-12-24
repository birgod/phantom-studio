#include <codec/3d/Ph3dCodec.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/3d/PhSkin3dResource.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>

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
  bool decode(const std::string & /*filepath*/, Ph3dDecodeResult &out,
              const Ph3dDecodeParams & /*params*/) const override {
    out = file;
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
  file.lights.resize(1);
  file.lights[0].kind = Ph3dDecodeLight::Kind::Spot;
  file.lights[0].color = PhColor(1.0f, 0.5f, 0.0f, 1.0f);
  file.lights[0].intensity = 7.0f;
  file.lights[0].range = 12.0f;
  file.lights[0].spotAngle = 20.0f;
  file.lights[0].innerSpotAngle = 10.0f;
  file.lights[0].castShadows = true;
  file.nodes.resize(4);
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
  EXPECT_FLOAT_EQ(lamp->range(), 12.0f);
  EXPECT_FLOAT_EQ(lamp->spotAngle(), 20.0f);
  EXPECT_FLOAT_EQ(lamp->innerSpotAngle(), 10.0f);
  EXPECT_TRUE(lamp->castShadows());
  EXPECT_EQ(root->findByPath("None")->getComponent<PhLightComponent3d>(),
            nullptr);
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
