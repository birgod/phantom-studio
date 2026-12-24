#include <codec/3d/Ph3dCodec.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/texture/PhTextureResource.hpp>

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
