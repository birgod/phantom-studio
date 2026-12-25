// A model as an exported project has it: every part of it comes back, and the
// scene container takes it in place of the file it is named after.

#include <codec/3d/PhCookedModel.hpp>
#include <core/PhImage.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "../PhTestDirectories.hpp"
#include <gtest/gtest.h>

namespace {

Ph3dDecodeTexture texture(int side, int channels, uint8_t value) {
  Ph3dDecodeTexture made;
  made.width = made.height = side;
  made.channels = channels;
  made.data.resize(static_cast<size_t>(side) * side * channels);
  made.data.fill(value);
  return made;
}

// Something in every list.
Ph3dDecodeResult model() {
  Ph3dDecodeResult made;
  made.textures = {texture(8, 3, 200), texture(8, 4, 128), texture(8, 3, 90)};
  made.textures[0].name = "Wood";
  made.textures[0].key = "wood.png";
  made.textures[0].wrapU = PhTextureWrap::ClampToEdge;
  made.textures[0].source = 4;
  made.textures[2].magFilter = PhTextureFilter::Nearest;
  made.materials.resize(2);
  made.materials[0].name = "Table";
  made.materials[0].baseColor = PhColor(0.1f, 0.2f, 0.3f, 0.4f);
  made.materials[0].baseColorMap = 0;
  made.materials[0].normalMap = 1;
  made.materials[0].alphaCutoff = 0.5f;
  made.materials[1].doubleSided = true;
  made.materials[1].specularRoughnessAnisotropy = 0.7f;
  made.materials[1].geometryTangentRotation = 30.0f;
  made.materials[1].fuzzWeight = 0.6f;
  made.materials[1].fuzzColor = PhColor(0.9f, 0.8f, 0.7f, 1.0f);
  made.materials[1].fuzzRoughness = 0.2f;
  made.materials[1].key = "Second";
  Ph3dDecodePrimitive primitive;
  primitive.material = 0;
  primitive.key = "Top";
  primitive.mesh.name = "Top";
  primitive.mesh.vertices.resize(3);
  primitive.mesh.vertices[1].position = PhVector3f(1.0f, 2.0f, 3.0f);
  primitive.mesh.vertices[2].texCoord = PhVector2f(0.5f, 0.25f);
  primitive.mesh.indices = {0, 1, 2};
  primitive.mesh.joints = {{1, 0, 0, 0}, {2, 0, 0, 0}, {3, 0, 0, 0}};
  primitive.mesh.weights.assign(3, PhVector4f(1.0f, 0.0f, 0.0f, 0.0f));
  primitive.mesh.morphTargets.push_back(
      {"Smile",
       std::vector<PhVector3f>(3, PhVector3f(0.0f, 1.0f, 0.0f)),
       {},
       0.25f});
  made.primitives = {primitive};
  made.nodes.resize(2);
  made.nodes[1].name = "Child";
  made.nodes[1].parent = 0;
  made.nodes[1].primitives = {0};
  made.nodes[1].rotation = PhQuaternionf(0.5f, 0.5f, 0.5f, 0.5f);
  made.skins.resize(1);
  made.skins[0].joints = {0, 1};
  made.skins[0].inverseBindMatrices.assign(2, PhMatrix4f());
  made.animations.resize(1);
  made.animations[0].name = "Turn";
  made.animations[0].channels.resize(1);
  made.animations[0].channels[0].node = 1;
  made.animations[0].channels[0].times = {0.0f, 1.0f};
  made.animations[0].channels[0].values = {0, 0, 0, 1, 1, 1};
  made.cameras.resize(1);
  made.cameras[0].lensShift = PhVector2f(0.25f, -0.5f);
  made.lights.resize(1);
  made.lights[0].kind = Ph3dDecodeLight::Kind::Disk;
  made.lights[0].castShadows = true;
  made.copies.resize(1);
  made.copies[0].positions.assign(2, PhVector3f(1.0f, 0.0f, 0.0f));
  return made;
}

} // namespace

TEST(PhCookedModel, ComesBackWhole) {
  const Ph3dDecodeResult was = model();
  const auto bytes = phWriteCookedModel(was);
  ASSERT_TRUE(phIsCookedModel(bytes.data(), bytes.size()));
  Ph3dDecodeResult is;
  ASSERT_TRUE(phReadCookedModel(bytes.data(), bytes.size(), is));
  ASSERT_EQ(is.textures.size(), 3u);
  EXPECT_EQ(is.textures[0].name, "Wood");
  EXPECT_EQ(is.textures[0].key, "wood.png");
  EXPECT_EQ(is.textures[0].wrapU, PhTextureWrap::ClampToEdge);
  EXPECT_EQ(is.textures[0].source, 4);
  ASSERT_EQ(is.textures[1].data.size(), 8u * 8 * 4);
  EXPECT_EQ(is.textures[1].data[7], 128);
  ASSERT_EQ(is.materials.size(), 2u);
  EXPECT_FLOAT_EQ(is.materials[0].baseColor.b, 0.3f);
  EXPECT_EQ(is.materials[0].normalMap, 1);
  EXPECT_FLOAT_EQ(is.materials[0].alphaCutoff, 0.5f);
  EXPECT_TRUE(is.materials[1].doubleSided);
  EXPECT_FLOAT_EQ(is.materials[1].specularRoughnessAnisotropy, 0.7f);
  EXPECT_FLOAT_EQ(is.materials[1].geometryTangentRotation, 30.0f);
  EXPECT_FLOAT_EQ(is.materials[1].fuzzWeight, 0.6f);
  EXPECT_FLOAT_EQ(is.materials[1].fuzzColor.g, 0.8f);
  EXPECT_FLOAT_EQ(is.materials[1].fuzzRoughness, 0.2f);
  ASSERT_EQ(is.primitives.size(), 1u);
  const Ph3dDecodeMesh &mesh = is.primitives[0].mesh;
  EXPECT_EQ(mesh.indices, (std::vector<uint32_t>{0, 1, 2}));
  EXPECT_FLOAT_EQ(mesh.vertices[1].position.z(), 3.0f);
  EXPECT_FLOAT_EQ(mesh.vertices[2].texCoord.y(), 0.25f);
  EXPECT_EQ(mesh.joints[2][0], 3);
  ASSERT_EQ(mesh.morphTargets.size(), 1u);
  EXPECT_EQ(mesh.morphTargets[0].name, "Smile");
  EXPECT_FLOAT_EQ(mesh.morphTargets[0].weight, 0.25f);
  ASSERT_EQ(is.nodes.size(), 2u);
  EXPECT_EQ(is.nodes[1].parent, 0);
  EXPECT_FLOAT_EQ(is.nodes[1].rotation.z(), 0.5f);
  EXPECT_EQ(is.skins.at(0).joints, (std::vector<int>{0, 1}));
  EXPECT_EQ(is.animations.at(0).channels.at(0).values.size(), 6u);
  EXPECT_FLOAT_EQ(is.cameras.at(0).lensShift.y(), -0.5f);
  EXPECT_EQ(is.lights.at(0).kind, Ph3dDecodeLight::Kind::Disk);
  EXPECT_EQ(is.copies.at(0).positions.size(), 2u);
  // Nothing is missing that is not looked at here.
  EXPECT_EQ(phWriteCookedModel(is), bytes);

  // Cut short anywhere it is none.
  for (size_t size = 0; size < bytes.size(); size += 7)
    EXPECT_FALSE(phReadCookedModel(bytes.data(), size, is)) << size;
}

TEST(PhCookedModel, HasItsPicturesAsItsMaterialsTakeThem) {
  Ph3dDecodeResult made = model();
  const auto uses = phModelPictureUses(made);
  ASSERT_EQ(uses.size(), 3u);
  EXPECT_EQ(uses[0], PhPictureUse::Color);
  EXPECT_EQ(uses[1], PhPictureUse::Normal);
  EXPECT_FALSE(uses[2].has_value());
  EXPECT_EQ(phCompressModelPictures(made, uses), 2u);
  const auto bytes = phWriteCookedModel(made);
  Ph3dDecodeResult is;
  ASSERT_TRUE(phReadCookedModel(bytes.data(), bytes.size(), is));
  ASSERT_NE(is.textures[0].picture, nullptr);
  EXPECT_EQ(is.textures[0].picture->format(), PhPixelFormat::BC7_RGBA);
  EXPECT_EQ(is.textures[0].picture->mipmaps().size(), 3u);
  EXPECT_TRUE(is.textures[0].data.empty());
  ASSERT_NE(is.textures[1].picture, nullptr);
  EXPECT_EQ(is.textures[1].picture->format(), PhPixelFormat::BC5_RG);
  EXPECT_EQ(is.textures[2].picture, nullptr);
  EXPECT_EQ(is.textures[2].data.size(), 8u * 8 * 3);
}

TEST(PhCookedModel, IsLoadedUnderTheNameOfItsFile) {
  Ph3dDecodeResult made = model();
  phCompressModelPictures(made, phModelPictureUses(made));
  const auto bytes = phWriteCookedModel(made);
  // Not one codec reads this, which none has to.
  const std::filesystem::path file = phTestFile("Table.nobodyreadsthis");
  std::ofstream(file, std::ios::binary)
      .write(reinterpret_cast<const char *>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));
  PhSceneContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(file.string()));
  const auto mesh = container.findMesh("meshes/Top");
  ASSERT_NE(mesh, nullptr);
  const auto material = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
      container.findMaterial("materials/0"));
  ASSERT_NE(material, nullptr);
  const auto wood = std::dynamic_pointer_cast<PhImageTextureResource>(
      container.findTexture("textures/wood.png"));
  ASSERT_NE(wood, nullptr);
  EXPECT_EQ(material->baseColorMap().get(), wood.get());
  ASSERT_NE(wood->image(), nullptr);
  EXPECT_EQ(wood->image()->format(), PhPixelFormat::BC7_RGBA);
  // Let go and read back, as when nothing draws it for a while.
  wood->load();
  wood->unload();
  ASSERT_TRUE(wood->needsOwnerContent());
  container.refillContent();
  ASSERT_NE(wood->image(), nullptr);
  EXPECT_EQ(wood->image()->mipmaps().size(), 3u);
}
