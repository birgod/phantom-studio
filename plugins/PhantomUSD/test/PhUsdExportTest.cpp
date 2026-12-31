#include <codec/3d/Ph3dCodec.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhString.hpp>
#include <core/PhUvPlacement.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhCopyPlaces3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/physics/PhActuatorComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhJointComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include "PhUsdTestFiles.hpp"
#include <PhUsdReader.hpp>
#include <PhUsdSceneExporter.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>

#include <gtest/gtest.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/material.h>

namespace {

// What is written is read back as it was: the reader's own tests are against
// what a stage says.
class PhUsdExport : public ::testing::Test {
protected:
  PhNode3d _root{"Scene"};
  PhUsdTestFiles _files;

  std::string write(const std::string &name) {
    const std::string path = (_files.root() / name).generic_string();
    _result = PhUsdSceneExporter().write(_root, path);
    EXPECT_TRUE(_result.done) << _result.error;
    return path;
  }
  static Ph3dDecodeResult read(const std::string &path) {
    Ph3dDecodeResult result;
    EXPECT_TRUE(phUsdRead(path, {}, result));
    return result;
  }
  static const Ph3dDecodeNode *nodeOf(const Ph3dDecodeResult &result,
                                      const std::string &name) {
    for (const Ph3dDecodeNode &node : result.nodes)
      if (node.name == name)
        return &node;
    return nullptr;
  }
  static const Ph3dDecodePhysics::Body *bodyOf(const Ph3dDecodeResult &result,
                                               const std::string &name) {
    for (const auto &body : result.physics.bodies)
      if (result.nodes[body.node].name == name)
        return &body;
    return nullptr;
  }

  // A tetrahedron with a different length along each axis, facing out.
  static std::shared_ptr<PhMesh3dResource> mesh(bool twoParts = false) {
    const PhVector3f at[] = {{0, 0, 0}, {1, 0, 0}, {0, 2, 0}, {0, 0, 3}};
    std::vector<PhMesh3d::Vertex> vertices;
    for (const PhVector3f &p : at)
      vertices.push_back(
          {p, {0, 1, 0}, PhColor(1.0f, 1.0f, 1.0f, 1.0f), {p.x(), 0.25f}});
    const std::array<uint32_t, 12> indices{0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3};
    auto data = std::make_shared<PhMesh3d>();
    const auto bytes = [](const auto &all) {
      return PhByteArray(reinterpret_cast<const uint8_t *>(all.data()),
                         all.size() * sizeof(all[0]));
    };
    data->setVertexData(bytes(vertices),
                        static_cast<uint32_t>(vertices.size()));
    data->setIndexData(bytes(indices), static_cast<uint32_t>(indices.size()));
    if (twoParts) {
      data->addSubMesh({0, 3, 0, 0});
      data->addSubMesh({3, 9, 0, 1});
    }
    auto resource = std::make_shared<PhMesh3dResource>();
    resource->setMesh(std::move(data));
    return resource;
  }

  static PhNode3d *
  draws(PhNode3d &parent, const std::string &name,
        const std::shared_ptr<PhMesh3dResource> &mesh,
        std::vector<std::shared_ptr<PhMaterial3dResource>> materials) {
    PhNode3d *node = parent.createChild(name);
    auto component = std::make_shared<PhMeshComponent3d>();
    component->setMesh(PhRef<PhMesh3dResource>(mesh));
    node->addComponent(std::move(component));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials(std::move(materials));
    node->addComponent(std::move(renderer));
    return node;
  }

  static void expectNear(const PhVector3f &a, const PhVector3f &b,
                         float within = 1e-5f) {
    EXPECT_NEAR(a.x(), b.x(), within);
    EXPECT_NEAR(a.y(), b.y(), within);
    EXPECT_NEAR(a.z(), b.z(), within);
  }

  PhSceneExport3d _result;
};

} // namespace

TEST_F(PhUsdExport, AMeshIsAsItWas) {
  const auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setName("Brass");
  material->setBaseColor({0.8f, 0.5f, 0.1f, 1.0f});
  material->setBaseMetalness(0.9f);
  material->setSpecularRoughness(0.3f);
  material->setDoubleSided(true);
  const auto source = mesh();
  PhNode3d *group = _root.createChild("My Group");
  group->transform().setPosition({1, 2, 3});
  PhNode3d *node = draws(*group, "Wedge", source, {material});
  node->transform().setRotation(PhQuaternionf(
      Eigen::Quaternionf(Eigen::AngleAxisf(0.5f, Eigen::Vector3f::UnitY()))));
  node->transform().setScale({1, 2, 3});

  const Ph3dDecodeResult result = read(write("a.usda"));
  EXPECT_TRUE(_result.leftOut.empty());
  const Ph3dDecodeNode *holder = nodeOf(result, "My_Group");
  ASSERT_NE(holder, nullptr);
  expectNear(holder->position, {1, 2, 3});
  const Ph3dDecodeNode *drawn = nodeOf(result, "Wedge");
  ASSERT_NE(drawn, nullptr);
  expectNear(drawn->scale, {1, 2, 3});
  EXPECT_NEAR(std::abs(drawn->rotation.toEigen().dot(
                  node->transform().rotation().toEigen())),
              1.0f, 1e-5f);
  ASSERT_EQ(drawn->primitives.size(), 1u);
  const Ph3dDecodePrimitive &primitive =
      result.primitives[drawn->primitives[0]];

  // Each triangle, its corners in the same order round.
  const auto was = source->mesh();
  std::array<uint32_t, 12> indices{};
  std::memcpy(indices.data(), was->indexData().data(), sizeof(indices));
  const auto cornerOf = [&](size_t i) -> const Ph3dDecodeVertex & {
    return primitive.mesh
        .vertices[primitive.mesh.indices.empty() ? i
                                                 : primitive.mesh.indices[i]];
  };
  for (size_t face = 0; face < 4; ++face) {
    std::array<PhVector3f, 3> now;
    int first = -1;
    for (int c = 0; c < 3; ++c) {
      now[c] = cornerOf(face * 3 + c).position;
      if ((now[c].toEigen() -
           was->vertices()[indices[face * 3]].position.toEigen())
              .norm() < 1e-5f)
        first = c;
    }
    ASSERT_GE(first, 0);
    for (int c = 0; c < 3; ++c)
      expectNear(now[(first + c) % 3],
                 was->vertices()[indices[face * 3 + c]].position);
  }
  const Ph3dDecodeVertex &corner = cornerOf(0);
  expectNear(corner.normal, {0, 1, 0});

  const Ph3dDecodeMaterial &look = result.materials[primitive.material];
  EXPECT_EQ(look.name, "Brass");
  EXPECT_NEAR(look.baseColor.r, 0.8f, 1e-5f);
  EXPECT_NEAR(look.baseColor.b, 0.1f, 1e-5f);
  EXPECT_FLOAT_EQ(look.baseMetalness, 0.9f);
  EXPECT_FLOAT_EQ(look.specularRoughness, 0.3f);
  EXPECT_TRUE(look.doubleSided);
}

// Several that draw one mesh have it once in the file, each with its own
// materials.
TEST_F(PhUsdExport, AMeshOfSeveralIsWrittenOnce) {
  const auto shared = mesh(true);
  std::vector<std::shared_ptr<PhMaterial3dResource>> materials;
  for (int i = 0; i < 4; ++i) {
    auto made = std::make_shared<PhPbrMaterial3dResource>();
    made->setName("M" + std::to_string(i));
    made->setBaseColor({i / 4.0f, 0, 0, 1});
    materials.push_back(std::move(made));
  }
  draws(_root, "One", shared, {materials[0], materials[1]});
  draws(_root, "Two", shared, {materials[2], materials[3]});
  const std::string path = write("a.usda");

  const auto stage = pxr::UsdStage::Open(path);
  ASSERT_TRUE(stage);
  int written = 0;
  for (const auto &prim : pxr::UsdPrimRange::AllPrims(stage->GetPseudoRoot()))
    written += stage->GetRootLayer()->GetAttributeAtPath(
                   prim.GetPath().AppendProperty(pxr::TfToken("points")))
                   ? 1
                   : 0;
  EXPECT_EQ(written, 1);

  const Ph3dDecodeResult result = read(path);
  const auto looksOf = [&](const std::string &name) {
    std::vector<std::string> names;
    if (const Ph3dDecodeNode *node = nodeOf(result, name))
      for (const int primitive : node->primitives)
        names.push_back(
            result.materials[result.primitives[primitive].material].name);
    return names;
  };
  EXPECT_EQ(looksOf("One"), (std::vector<std::string>{"M0", "M1"}));
  EXPECT_EQ(looksOf("Two"), (std::vector<std::string>{"M2", "M3"}));
}

// A package has its pictures in it, and a stage has them beside it.
TEST_F(PhUsdExport, PicturesGoWithIt) {
  const auto texture = std::make_shared<PhImageTextureResource>();
  texture->setName("Paint");
  const uint8_t pixel[] = {200, 100, 50, 255};
  texture->setImage(std::make_shared<PhImage>(PhByteArray(pixel, sizeof(pixel)),
                                              1, 1, PhPixelFormat::RGBA8));
  const auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColorMap(PhRef<PhTextureResource>(texture));
  draws(_root, "Wedge", mesh(), {material});

  for (const std::string name : {"a.usdc", "b.usdz"}) {
    const Ph3dDecodeResult result = read(write(name));
    ASSERT_EQ(result.textures.size(), 1u) << name;
    ASSERT_EQ(result.materials.size(), 1u) << name;
    EXPECT_EQ(result.materials[0].baseColorMap, 0) << name;
    ASSERT_EQ(result.primitives.size(), 1u) << name;
    for (const Ph3dDecodeVertex &corner : result.primitives[0].mesh.vertices) {
      EXPECT_NEAR(corner.texCoord.x(), corner.position.x(), 1e-6f) << name;
      EXPECT_NEAR(corner.texCoord.y(), 0.25f, 1e-6f) << name;
    }
  }
  EXPECT_TRUE(std::filesystem::exists(_files.root() / "a_textures/Paint.png"));
  EXPECT_FALSE(std::filesystem::exists(_files.root() / "b_textures"));
}

// Read back, the coordinates of the corners are where the picture lay.
TEST_F(PhUsdExport, PicturesLieAsTheyDid) {
  const auto texture = std::make_shared<PhImageTextureResource>();
  texture->setName("Paint");
  const uint8_t pixel[] = {200, 100, 50, 255};
  texture->setImage(std::make_shared<PhImage>(PhByteArray(pixel, sizeof(pixel)),
                                              1, 1, PhPixelFormat::RGBA8));
  const auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColorMap(PhRef<PhTextureResource>(texture));
  material->setUvScale({2.0f, 3.0f});
  material->setUvOffset({0.3f, 0.6f});
  material->setUvRotation(30.0f);
  draws(_root, "Wedge", mesh(), {material});
  const PhUvPlacement lies = material->placementOf(PhPbrMap::BaseColor);
  const auto check = [&](const std::string &path) {
    const Ph3dDecodeResult result = read(path);
    ASSERT_EQ(result.primitives.size(), 1u);
    for (const Ph3dDecodeVertex &corner : result.primitives[0].mesh.vertices) {
      const PhVector2f at = lies.at({corner.position.x(), 0.25f});
      EXPECT_NEAR(corner.texCoord.x(), at.x(), 1e-5f);
      EXPECT_NEAR(corner.texCoord.y(), at.y(), 1e-5f);
    }
  };
  check(write("a.usda"));

  // One that lies another way has a step of its own.
  material->setNormalMap(PhRef<PhTextureResource>(texture));
  material->setGeometryOcclusionMap(PhRef<PhTextureResource>(texture));
  material->setMapPlacements({{PhPbrMap::Normal, {{5.0f, 5.0f}}}});
  const std::string path = write("b.usda");
  check(path);
  std::ifstream file(path);
  const std::string text((std::istreambuf_iterator<char>(file)), {});
  size_t steps = 0;
  for (size_t at = text.find("UsdTransform2d"); at != std::string::npos;
       at = text.find("UsdTransform2d", at + 1))
    ++steps;
  EXPECT_EQ(steps, 2u);
}

// How much of a coat there is, how rough it is and how uneven.
TEST_F(PhUsdExport, ACoatHasItsPictures) {
  const auto texture = [](const std::string &name, std::array<uint8_t, 4> at) {
    const auto made = std::make_shared<PhImageTextureResource>();
    made->setName(name);
    made->setImage(std::make_shared<PhImage>(PhByteArray(at.data(), at.size()),
                                             1, 1, PhPixelFormat::RGBA8));
    return PhRef<PhTextureResource>(made);
  };
  const auto coat = texture("Coat", {200, 100, 50, 255});
  const auto bumps = texture("Bumps", {128, 128, 255, 255});
  const auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setCoatWeight(0.5f);
  material->setCoatRoughness(1.0f);
  material->setCoatWeightMap(coat);
  material->setCoatRoughnessMap(coat);
  material->setNormalMap(bumps);
  material->setCoatNormalMap(bumps);
  PhUvPlacement second;
  second.uvSet = 1;
  material->setMapPlacements({{PhPbrMap::CoatRoughness, second}});
  const auto shape = mesh();
  shape->mesh()->setSecondTexCoords(
      {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {0.5f, 0.25f}});
  draws(_root, "Wedge", shape, {material});

  const Ph3dDecodeResult result = read(write("a.usda"));
  EXPECT_TRUE(_result.leftOut.empty());
  const Ph3dDecodeMaterial &back = result.materials.at(0);
  const auto pixel = [&](int map, int channel) {
    return static_cast<int>(result.textures.at(map).data.data()[channel]);
  };
  EXPECT_FLOAT_EQ(back.coatWeight, 1.0f);
  ASSERT_GE(back.coatWeightMap, 0);
  EXPECT_EQ(pixel(back.coatWeightMap, 0), 100) << "half of it";
  EXPECT_FLOAT_EQ(back.coatRoughness, 1.0f);
  ASSERT_GE(back.coatRoughnessMap, 0);
  EXPECT_EQ(pixel(back.coatRoughnessMap, 1), 100);
  ASSERT_GE(back.normalMap, 0);
  EXPECT_EQ(back.coatNormalMap, back.normalMap);
  // By which set each lies, whichever of them came to be the first.
  const auto setOf = [&](PhPbrMap map) {
    for (const PhMapPlacement &own : back.mapPlacements)
      if (own.map == map)
        return own.placement.uvSet;
    return 0;
  };
  EXPECT_EQ(setOf(PhPbrMap::CoatWeight), setOf(PhPbrMap::Normal));
  EXPECT_NE(setOf(PhPbrMap::CoatWeight), setOf(PhPbrMap::CoatRoughness));
  size_t files = 0;
  for (const auto &file :
       std::filesystem::directory_iterator(_files.root() / "a_textures"))
    files += file.is_regular_file();
  EXPECT_EQ(files, 2u) << "each once";

  // A coat that is smooth over it, which takes more than a preview surface.
  material->setCoatNormalMap({});
  const Ph3dDecodeResult smooth = read(write("b.usda"));
  EXPECT_TRUE(_result.leftOut.empty());
  EXPECT_GE(smooth.materials.at(0).normalMap, 0);
  EXPECT_EQ(smooth.materials.at(0).coatNormalMap, -1);
  EXPECT_EQ(pixel(back.coatWeightMap, 0), 100);
  // Without a coat nothing is lost, and its pictures are nobody's.
  material->setCoatWeight(0.0f);
  const Ph3dDecodeResult bare = read(write("c.usda"));
  EXPECT_TRUE(_result.leftOut.empty());
  EXPECT_EQ(bare.materials.at(0).coatWeightMap, -1);
  EXPECT_FALSE(std::filesystem::exists(_files.root() / "c_textures/Coat.png"));
}

// What a UsdPreviewSurface has no place for is said with MaterialX beside it.
TEST_F(PhUsdExport, AMaterialIsAllThatItWas) {
  using namespace pxr;
  const auto texture = [](const std::string &name, std::array<uint8_t, 4> at) {
    const auto made = std::make_shared<PhImageTextureResource>();
    made->setName(name);
    made->setImage(std::make_shared<PhImage>(PhByteArray(at.data(), at.size()),
                                             1, 1, PhPixelFormat::RGBA8));
    return PhRef<PhTextureResource>(made);
  };
  const auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setName("Rich");
  material->setBaseColor({0.5f, 0.25f, 1.0f, 1.0f});
  material->setBaseColorMap(texture("Color", {200, 100, 50, 150}));
  material->setAlphaCutoff(0.4f);
  material->setBaseDiffuseRoughness(0.7f);
  material->setMetalnessRoughnessMap(texture("Surface", {0, 90, 180, 255}));
  material->setBaseMetalness(1.0f);
  material->setSpecularRoughness(1.0f);
  material->setSpecularWeight(0.6f);
  material->setSpecularColor({1.0f, 0.5f, 0.25f, 1.0f});
  material->setSpecularIor(1.4f);
  material->setNormalMap(texture("Bumps", {120, 130, 250, 255}));
  material->setSpecularRoughnessAnisotropy(0.75f);
  material->setGeometryTangentRotation(30.0f);
  material->setSpecularRoughnessAnisotropyMap(
      texture("Brushed", {220, 60, 140, 255}));
  material->setCoatWeight(1.0f);
  material->setCoatRoughness(0.2f);
  material->setCoatIor(1.7f);
  material->setCoatDarkening(0.25f);
  material->setCoatColor({0.9f, 0.3f, 0.2f, 1.0f});
  material->setCoatRoughnessAnisotropy(0.6f);
  material->setGeometryCoatTangentRotation(50.0f);
  material->setThinFilmWeight(0.65f);
  material->setThinFilmThickness(0.35f);
  material->setThinFilmIor(1.8f);
  material->setCoatNormalMap(texture("Orange", {140, 110, 240, 255}));
  material->setGeometryThinWalled(true);
  material->setTransmissionWeight(0.35f);
  material->setTransmissionColor({0.9f, 0.8f, 0.7f, 1.0f});
  material->setTransmissionDepth(0.2f);
  material->setTransmissionDispersionScale(0.6f);
  material->setTransmissionDispersionAbbeNumber(30.0f);
  material->setSubsurfaceWeight(0.45f);
  material->setSubsurfaceColor({0.3f, 0.6f, 0.1f, 1.0f});
  material->setSubsurfaceRadius(0.03f);
  material->setSubsurfaceRadiusScale({0.9f, 0.4f, 0.2f, 1.0f});
  material->setSubsurfaceScatterAnisotropy(-0.5f);
  material->setFuzzWeight(0.8f);
  material->setFuzzColor({1.0f, 0.5f, 0.75f, 1.0f});
  material->setFuzzRoughness(1.0f);
  const auto cloth = texture("Cloth", {10, 60, 30, 77});
  material->setFuzzColorMap(cloth);
  material->setFuzzRoughnessMap(cloth);
  material->setGeometryOcclusionMap(texture("Shade", {99, 99, 99, 255}));
  material->setEmissionColor({1.0f, 0.5f, 0.0f, 1.0f});
  material->setEmissionLuminance(3.0f);
  PhUvPlacement turned;
  turned.scale = {2.0f, 3.0f};
  turned.offset = {0.1f, 0.2f};
  turned.rotation = 40.0f;
  material->setMapPlacements({{PhPbrMap::FuzzColor, turned}});
  PhNode3d *node = draws(_root, "Wedge", mesh(), {material});

  const std::string path = write("a.usda");
  const Ph3dDecodeResult result = read(path);
  EXPECT_TRUE(_result.leftOut.empty());
  const Ph3dDecodeMaterial &back = result.materials.at(0);
  // Each picture as it was: none made of others.
  const auto keyOf = [&](int map) {
    return map < 0 ? std::string() : result.textures.at(map).key;
  };
  EXPECT_EQ(back.name, "Rich");
  EXPECT_FLOAT_EQ(back.baseColor.g, 0.25f);
  EXPECT_EQ(keyOf(back.baseColorMap), "Color.png");
  EXPECT_FLOAT_EQ(back.alphaCutoff, 0.4f);
  EXPECT_FALSE(back.transparent);
  EXPECT_FLOAT_EQ(back.baseDiffuseRoughness, 0.7f);
  EXPECT_EQ(keyOf(back.metalnessRoughnessMap), "Surface.png");
  EXPECT_FLOAT_EQ(back.baseMetalness, 1.0f);
  EXPECT_FLOAT_EQ(back.specularRoughness, 1.0f);
  EXPECT_FLOAT_EQ(back.specularWeight, 0.6f);
  EXPECT_FLOAT_EQ(back.specularColor.g, 0.5f);
  EXPECT_FLOAT_EQ(back.specularIor, 1.4f);
  EXPECT_EQ(keyOf(back.normalMap), "Bumps.png");
  EXPECT_FLOAT_EQ(back.specularRoughnessAnisotropy, 0.75f);
  EXPECT_FLOAT_EQ(back.geometryTangentRotation, 30.0f);
  EXPECT_EQ(keyOf(back.specularRoughnessAnisotropyMap), "Brushed.png");
  EXPECT_FLOAT_EQ(back.coatWeight, 1.0f);
  EXPECT_FLOAT_EQ(back.coatRoughness, 0.2f);
  EXPECT_FLOAT_EQ(back.coatIor, 1.7f);
  EXPECT_FLOAT_EQ(back.coatDarkening, 0.25f);
  EXPECT_FLOAT_EQ(back.coatColor.g, 0.3f);
  EXPECT_FLOAT_EQ(back.coatRoughnessAnisotropy, 0.6f);
  EXPECT_FLOAT_EQ(back.geometryCoatTangentRotation, 50.0f);
  EXPECT_FLOAT_EQ(back.thinFilmWeight, 0.65f);
  EXPECT_FLOAT_EQ(back.thinFilmThickness, 0.35f);
  EXPECT_FLOAT_EQ(back.thinFilmIor, 1.8f);
  EXPECT_EQ(keyOf(back.coatNormalMap), "Orange.png");
  EXPECT_TRUE(back.geometryThinWalled);
  EXPECT_FLOAT_EQ(back.transmissionWeight, 0.35f);
  EXPECT_FLOAT_EQ(back.transmissionColor.g, 0.8f);
  EXPECT_FLOAT_EQ(back.transmissionDepth, 0.2f);
  EXPECT_FLOAT_EQ(back.transmissionDispersionScale, 0.6f);
  EXPECT_FLOAT_EQ(back.transmissionDispersionAbbeNumber, 30.0f);
  EXPECT_FLOAT_EQ(back.subsurfaceWeight, 0.45f);
  EXPECT_FLOAT_EQ(back.subsurfaceColor.g, 0.6f);
  EXPECT_FLOAT_EQ(back.subsurfaceRadius, 0.03f);
  EXPECT_FLOAT_EQ(back.subsurfaceRadiusScale.g, 0.4f);
  EXPECT_FLOAT_EQ(back.subsurfaceScatterAnisotropy, -0.5f);
  EXPECT_FLOAT_EQ(back.fuzzWeight, 0.8f);
  EXPECT_FLOAT_EQ(back.fuzzColor.b, 0.75f);
  EXPECT_FLOAT_EQ(back.fuzzRoughness, 1.0f);
  EXPECT_EQ(keyOf(back.fuzzColorMap), "Cloth.png");
  EXPECT_EQ(keyOf(back.fuzzRoughnessMap), "Cloth.png");
  EXPECT_EQ(keyOf(back.geometryOcclusionMap), "Shade.png");
  EXPECT_FLOAT_EQ(back.emissionColor.g, 0.5f);
  EXPECT_FLOAT_EQ(back.emissionLuminance, 3.0f);

  // Laid as it was, which the coordinates have in them here: the engine's from
  // the top, by the picture's placement.
  ASSERT_EQ(back.mapPlacements.size(), 1u);
  EXPECT_EQ(back.mapPlacements[0].map, PhPbrMap::FuzzColor);
  const Ph3dDecodeMesh &shape = result.primitives.at(0).mesh;
  ASSERT_EQ(shape.secondTexCoords.size(), shape.vertices.size());
  for (size_t i = 0; i < shape.vertices.size(); ++i) {
    const PhVector2f there = turned.at(shape.vertices[i].texCoord);
    EXPECT_NEAR(shape.secondTexCoords[i].x(), there.x(), 1e-4f);
    EXPECT_NEAR(shape.secondTexCoords[i].y(), there.y(), 1e-4f);
  }

  // As in a package.
  const Ph3dDecodeResult packed = read(write("a.usdz"));
  const int fibres = packed.materials.at(0).fuzzColorMap;
  ASSERT_GE(fibres, 0);
  EXPECT_EQ(packed.textures.at(fibres).data.data()[1], 60);
  EXPECT_GE(packed.materials.at(0).coatNormalMap, 0);

  // Without the pictures, the numbers are the same.
  material->setSpecularRoughnessAnisotropyMap({});
  material->setFuzzColorMap({});
  material->setAlphaCutoff(0.0f);
  material->setTransparent(true);
  material->setBaseColorMap({});
  material->setBaseColor({0.5f, 0.25f, 1.0f, 0.3f});
  const Ph3dDecodeMaterial plain = read(write("b.usda")).materials.at(0);
  EXPECT_EQ(plain.specularRoughnessAnisotropyMap, -1);
  EXPECT_FLOAT_EQ(plain.specularRoughnessAnisotropy, 0.75f);
  EXPECT_FLOAT_EQ(plain.geometryTangentRotation, 30.0f);
  EXPECT_FLOAT_EQ(plain.fuzzWeight, 0.8f);
  EXPECT_FLOAT_EQ(plain.fuzzColor.g, 0.5f);
  EXPECT_TRUE(plain.transparent);
  EXPECT_FLOAT_EQ(plain.baseColor.a, 0.3f);

  // Both are there, for each program to take the one it knows, and a material
  // that is no more than a preview surface has that alone.
  const auto hasMaterialX = [&](const std::string &file) {
    const auto stage = UsdStage::Open(file);
    bool has = false;
    for (const UsdPrim &prim : stage->Traverse())
      if (prim.IsA<UsdShadeMaterial>()) {
        const UsdShadeMaterial made(prim);
        EXPECT_TRUE(made.ComputeSurfaceSource());
        has |= bool(made.GetSurfaceOutput(TfToken("mtlx")));
      }
    return has;
  };
  EXPECT_TRUE(hasMaterialX(path));
  node->getComponent<PhMeshRendererComponent3d>()->setMaterials(
      {std::make_shared<PhPbrMaterial3dResource>()});
  EXPECT_FALSE(hasMaterialX(write("c.usda")));
}

TEST_F(PhUsdExport, SecondTextureCoordinatesAreAsTheyWere) {
  using namespace pxr;
  const auto texture = std::make_shared<PhImageTextureResource>();
  texture->setName("Paint");
  const uint8_t pixel[] = {200, 100, 50, 255};
  texture->setImage(std::make_shared<PhImage>(PhByteArray(pixel, sizeof(pixel)),
                                              1, 1, PhPixelFormat::RGBA8));
  const auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColorMap(PhRef<PhTextureResource>(texture));
  material->setGeometryOcclusionMap(PhRef<PhTextureResource>(texture));
  PhUvPlacement second;
  second.uvSet = 1;
  material->setMapPlacements({{PhPbrMap::GeometryOcclusion, second}});
  const auto shape = mesh();
  shape->mesh()->setSecondTexCoords(
      {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {0.5f, 0.25f}});
  draws(_root, "Wedge", shape, {material});

  const UsdStageRefPtr stage = UsdStage::Open(write("a.usda"));
  ASSERT_TRUE(stage);
  std::set<std::string> sets;
  size_t meshes = 0;
  for (const UsdPrim &prim : stage->Traverse()) {
    TfToken shader;
    if (UsdAttribute id = prim.GetAttribute(TfToken("info:id"));
        id && id.Get(&shader) && shader == TfToken("UsdPrimvarReader_float2")) {
      std::string name;
      ASSERT_TRUE(prim.GetAttribute(TfToken("inputs:varname")).Get(&name));
      sets.insert(name);
    }
    if (UsdAttribute at = prim.GetAttribute(TfToken("primvars:st1"))) {
      VtVec2fArray corners;
      ASSERT_TRUE(at.Get(&corners));
      // Up is up there.
      EXPECT_EQ(corners,
                (VtVec2fArray{
                    {0.0f, 1.0f}, {1.0f, 1.0f}, {0.0f, 0.0f}, {0.5f, 0.75f}}));
      ++meshes;
    }
  }
  EXPECT_EQ(meshes, 1u);
  EXPECT_EQ(sets, (std::set<std::string>{"st", "st1"}));

  const Ph3dDecodeResult back = read((_files.root() / "a.usda").string());
  ASSERT_EQ(back.primitives.size(), 1u);
  const Ph3dDecodeMesh &made = back.primitives[0].mesh;
  ASSERT_EQ(made.secondTexCoords.size(), made.vertices.size());
  for (size_t i = 0; i < made.vertices.size(); ++i) {
    // Which corner it is, its place says.
    const PhVector3f &at = made.vertices[i].position;
    const PhVector2f &was =
        shape->mesh()->secondTexCoords()[at.x() != 0.0f   ? 1
                                         : at.y() != 0.0f ? 2
                                         : at.z() != 0.0f ? 3
                                                          : 0];
    EXPECT_NEAR(made.secondTexCoords[i].x(), was.x(), 1e-5f);
    EXPECT_NEAR(made.secondTexCoords[i].y(), was.y(), 1e-5f);
  }
  EXPECT_EQ(
      back.materials.at(0).mapPlacements,
      (std::vector<PhMapPlacement>{{PhPbrMap::GeometryOcclusion, second}}));
}

TEST_F(PhUsdExport, PicturesOfOneNameAreFilesOfTheirOwn) {
  for (const std::string name : {"Paint", "paint", "Paint"}) {
    const auto texture = std::make_shared<PhImageTextureResource>();
    texture->setName(name);
    const uint8_t pixel[] = {200, 100, 50, 255};
    texture->setImage(std::make_shared<PhImage>(
        PhByteArray(pixel, sizeof(pixel)), 1, 1, PhPixelFormat::RGBA8));
    const auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColorMap(PhRef<PhTextureResource>(texture));
    draws(_root, "Wedge", mesh(), {material});
  }
  EXPECT_EQ(read(write("a.usda")).textures.size(), 3u);
  // Also where capitals are not told apart.
  std::set<std::string> names;
  for (const auto &file :
       std::filesystem::directory_iterator(_files.root() / "a_textures"))
    names.insert(PhString::toLower(file.path().filename().string()));
  EXPECT_EQ(names.size(), 3u);
}

TEST_F(PhUsdExport, CamerasLightsAndCopiesAreAsTheyWere) {
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setPerspective(35.0f, 0.2f, 500.0f);
  camera->setResolution({1920, 1080});
  camera->setLensShift({0.1f, -0.2f});
  _root.createChild("Eye")->addComponent(std::move(camera));

  auto light = std::make_shared<PhLightComponent3d>();
  light->setLightType(PhLightComponent3d::LightType::Spot);
  light->setColor({1.0f, 0.5f, 0.25f, 1.0f});
  light->setIntensity(12.0f);
  light->setSpotAngle(40.0f);
  light->setInnerSpotAngle(30.0f);
  _root.createChild("Lamp")->addComponent(std::move(light));
  auto sun = std::make_shared<PhLightComponent3d>();
  sun->setLightType(PhLightComponent3d::LightType::Directional);
  sun->setIntensity(3.0f);
  _root.createChild("Sun")->addComponent(std::move(sun));

  const auto places = std::make_shared<PhCopyPlaces3dResource>();
  places->setData({{{1, 2, 3}, {4, 5, 6}},
                   {PhQuaternionf::Identity(), PhQuaternionf::Identity()},
                   {{1, 1, 1}, {2, 2, 2}},
                   {},
                   {}});
  auto copies = std::make_shared<PhMeshCopiesComponent3d>();
  copies->change(&PhMeshCopySettings::layout, PhMeshCopyLayout::Given,
                 "layout");
  copies->setPlacement(PhRef<PhCopyPlaces3dResource>(places));
  copies->setMesh(PhRef<PhMesh3dResource>(mesh()));
  _root.createChild("Field")->addComponent(std::move(copies));

  const Ph3dDecodeResult result = read(write("a.usdc"));
  const Ph3dDecodeNode *eye = nodeOf(result, "Eye");
  ASSERT_NE(eye, nullptr);
  ASSERT_GE(eye->camera, 0);
  const Ph3dDecodeCamera &seen = result.cameras[eye->camera];
  EXPECT_NEAR(seen.fieldOfView, 35.0f, 1e-3f);
  EXPECT_NEAR(seen.aspectRatio, 16.0f / 9.0f, 1e-4f);
  EXPECT_NEAR(seen.nearPlane, 0.2f, 1e-5f);
  EXPECT_NEAR(seen.farPlane, 500.0f, 1e-2f);
  EXPECT_NEAR(seen.lensShift.x(), 0.1f, 1e-5f);
  EXPECT_NEAR(seen.lensShift.y(), -0.2f, 1e-5f);

  const Ph3dDecodeNode *lamp = nodeOf(result, "Lamp");
  ASSERT_NE(lamp, nullptr);
  ASSERT_GE(lamp->light, 0);
  const Ph3dDecodeLight &shines = result.lights[lamp->light];
  EXPECT_EQ(shines.kind, Ph3dDecodeLight::Kind::Spot);
  EXPECT_NEAR(shines.intensity, 12.0f, 1e-3f);
  EXPECT_NEAR(shines.color.g, 0.5f, 1e-5f);
  EXPECT_NEAR(shines.spotAngle, 40.0f, 1e-3f);
  EXPECT_NEAR(shines.innerSpotAngle, 30.0f, 1e-3f);
  const Ph3dDecodeNode *day = nodeOf(result, "Sun");
  ASSERT_NE(day, nullptr);
  ASSERT_GE(day->light, 0);
  EXPECT_NEAR(result.lights[day->light].intensity, 3.0f, 1e-3f);

  ASSERT_EQ(result.copies.size(), 1u);
  ASSERT_EQ(result.copies[0].positions.size(), 2u);
  expectNear(result.copies[0].positions[1], {4, 5, 6});
  expectNear(result.copies[0].scales[1], {2, 2, 2});
}

// An unlit material's colour and those of its vertices are as they are seen,
// where a stage's are light.
TEST_F(PhUsdExport, AnUnlitColourIsLightThere) {
  const auto light = [](float seen) { return std::pow(seen, 2.2f); };
  const auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor({0.5f, 0.25f, 1.0f, 1.0f});
  PhNode3d *node = draws(_root, "Wedge", mesh(), {material});
  const Ph3dDecodeMaterial plain = read(write("a.usda")).materials.at(0);
  const auto shone = [](const Ph3dDecodeMaterial &of, float value) {
    return value * of.emissionLuminance;
  };
  EXPECT_NEAR(shone(plain, plain.emissionColor.r), light(0.5f), 1e-4f);
  EXPECT_NEAR(shone(plain, plain.emissionColor.g), light(0.25f), 1e-4f);
  EXPECT_NEAR(shone(plain, plain.emissionColor.b), 1.0f, 1e-4f);

  const auto painted = mesh();
  std::vector<PhMesh3d::Vertex> vertices(painted->mesh()->vertices().begin(),
                                         painted->mesh()->vertices().end());
  for (PhMesh3d::Vertex &vertex : vertices)
    vertex.color = PhColor(0.8f, 0.5f, 0.3f, 1.0f);
  painted->mesh()->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(vertices[0])),
      static_cast<uint32_t>(vertices.size()));
  node->getComponent<PhMeshComponent3d>()->setMesh(
      PhRef<PhMesh3dResource>(painted));
  const auto colorIn = [](const std::string &path) {
    pxr::VtArray<pxr::GfVec3f> colors;
    const auto stage = pxr::UsdStage::Open(path);
    for (const pxr::UsdPrim &prim : stage->Traverse())
      if (const auto attribute =
              prim.GetAttribute(pxr::TfToken("primvars:displayColor")))
        attribute.Get(&colors);
    return colors.empty() ? pxr::GfVec3f(-1.0f) : colors[0];
  };
  const pxr::GfVec3f seen = colorIn(write("b.usda"));
  EXPECT_NEAR(seen[0], light(0.8f * 0.5f), 1e-4f);
  EXPECT_NEAR(seen[1], light(0.5f * 0.25f), 1e-4f);
  EXPECT_NEAR(seen[2], light(0.3f), 1e-4f);

  // Those of one that is lit are light already.
  const auto lit = std::make_shared<PhPbrMaterial3dResource>();
  lit->setBaseColor({0.5f, 0.25f, 1.0f, 1.0f});
  node->getComponent<PhMeshRendererComponent3d>()->setMaterials({lit});
  const pxr::GfVec3f own = colorIn(write("c.usda"));
  EXPECT_NEAR(own[0], 0.4f, 1e-4f);
  EXPECT_NEAR(own[2], 0.3f, 1e-4f);
}

TEST_F(PhUsdExport, CopiesKeepTheirColours) {
  const auto places = std::make_shared<PhCopyPlaces3dResource>();
  places->setData({{{1, 2, 3}, {4, 5, 6}},
                   {},
                   {},
                   {{1.0f, 0.5f, 0.0f, 1.0f}, {0.0f, 1.0f, 1.0f, 1.0f}},
                   {}});
  const auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor({0.5f, 1.0f, 0.25f, 1.0f});
  auto copies = std::make_shared<PhMeshCopiesComponent3d>();
  copies->change(&PhMeshCopySettings::layout, PhMeshCopyLayout::Given,
                 "layout");
  copies->setPlacement(PhRef<PhCopyPlaces3dResource>(places));
  copies->setMesh(PhRef<PhMesh3dResource>(mesh()));
  copies->setMaterials({material});
  _root.createChild("Field")->addComponent(std::move(copies));

  const Ph3dDecodeResult result = read(write("a.usda"));
  ASSERT_EQ(result.copies.size(), 1u);
  ASSERT_EQ(result.copies[0].colors.size(), 2u);
  ASSERT_EQ(result.materials.size(), 1u);
  // The material's in each copy's: light, where a copy's is as it is seen.
  const auto light = [](float seen) { return std::pow(seen, 2.2f); };
  const PhColor &base = result.materials[0].baseColor;
  const PhColor &first = result.copies[0].colors[0];
  EXPECT_NEAR(base.r * light(first.r), 0.5f, 1e-4f);
  EXPECT_NEAR(base.g * light(first.g), light(0.5f), 1e-4f);
  EXPECT_NEAR(base.b * light(first.b), 0.0f, 1e-4f);
  const PhColor &second = result.copies[0].colors[1];
  EXPECT_NEAR(base.r * light(second.r), 0.0f, 1e-4f);
  EXPECT_NEAR(base.g * light(second.g), 1.0f, 1e-4f);
  EXPECT_NEAR(base.b * light(second.b), 0.25f, 1e-4f);
}

// Several shapes, one of two meshes: each copy is the one it was, in its own
// materials, and the meshes are where they were in it.
TEST_F(PhUsdExport, CopiesOfSeveralShapesAreEachTheirs) {
  const auto red = std::make_shared<PhPbrMaterial3dResource>();
  red->setName("Red");
  red->setBaseColor({1.0f, 0.0f, 0.0f, 1.0f});
  const auto blue = std::make_shared<PhPbrMaterial3dResource>();
  blue->setName("Blue");
  blue->setBaseColor({0.0f, 0.0f, 1.0f, 1.0f});
  PhNode3d *group = _root.createChild("Shapes");
  draws(*group, "One", mesh(), {red});
  PhNode3d *two = draws(*group, "Two", mesh(), {blue});
  two->transform().setPosition({50, 0, 0}); // which does not matter
  two->transform().setScale({2, 2, 2});     // which does
  draws(*two, "Top", mesh(true), {red, blue})
      ->transform()
      .setPosition({0, 1, 3});
  group->setActive(false);

  auto copies = std::make_shared<PhMeshCopiesComponent3d>();
  copies->change(&PhMeshCopySettings::layout, PhMeshCopyLayout::Line, "layout");
  copies->change(&PhMeshCopySettings::count, 5, "count");
  copies->change(&PhMeshCopySettings::lineEnd, PhVector3f(8, 0, 4), "lineEnd");
  copies->setShapes(PhRef<PhNode3d>(group));
  const auto &placed = *copies;
  PhNode3d *field = _root.createChild("Field");
  field->addComponent(std::move(copies));
  const auto places = placed.places();
  ASSERT_EQ(places.copies.size(), 5u);
  ASSERT_EQ(places.shapes, (std::vector<uint32_t>{0, 1, 0, 1, 0}));

  const std::string path = write("a.usda");
  EXPECT_TRUE(_result.leftOut.empty());
  const Ph3dDecodeResult result = read(path);
  const auto colorOf = [&](int primitive) {
    const PhColor &color =
        result.materials[result.primitives[primitive].material].baseColor;
    return std::pair(color.r, color.b);
  };
  const std::pair kRed(1.0f, 0.0f), kBlue(0.0f, 1.0f);
  int ones = 0, twos = 0, tops = 0;
  for (const Ph3dDecodeNode &node : result.nodes) {
    if (node.copies < 0)
      continue;
    const Ph3dDecodeCopies &are = result.copies[node.copies];
    const bool isTop = node.primitives.size() == 2;
    ASSERT_FALSE(node.primitives.empty());
    const bool isOne = !isTop && colorOf(node.primitives[0]) == kRed;
    ++(isTop ? tops : isOne ? ones : twos);
    SCOPED_TRACE(isTop ? "Top" : isOne ? "One" : "Two");
    if (isTop) {
      EXPECT_EQ(colorOf(node.primitives[0]), kRed);
      EXPECT_EQ(colorOf(node.primitives[1]), kBlue);
    } else if (!isOne) {
      EXPECT_EQ(colorOf(node.primitives[0]), kBlue);
    }
    std::vector<PhVector3f> expected;
    for (size_t i = 0; i < places.copies.size(); ++i) {
      if ((places.shapes[i] == 0) != isOne)
        continue;
      const float *rows = places.copies[i].rows;
      // Of what is twice as large, twice as far from the copy's own place.
      const PhVector3f in = isTop ? PhVector3f(0, 2, 6) : PhVector3f(0, 0, 0);
      const auto along = [&](int row) {
        const float *of = rows + row * 4;
        return of[0] * in.x() + of[1] * in.y() + of[2] * in.z() + of[3];
      };
      expected.emplace_back(along(0), along(1), along(2));
    }
    ASSERT_EQ(are.positions.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
      // A stage turns copies in half precision.
      expectNear(are.positions[i], expected[i], 1e-2f);
      const float size = isOne ? 1.0f : 2.0f;
      expectNear(are.scales[i], {size, size, size}, 1e-3f);
    }
  }
  EXPECT_EQ(ones, 1);
  EXPECT_EQ(twos, 1);
  EXPECT_EQ(tops, 1);
}

// No preview surface adds its light to what is behind it.
TEST_F(PhUsdExport, SaysThatAGlowIsNotWritten) {
  const auto glow = std::make_shared<PhPbrMaterial3dResource>();
  glow->setName("Glow");
  glow->setAdditive(true);
  const auto shape = mesh();
  draws(_root, "Beam", shape, {glow});
  draws(_root, "Halo", shape, {glow});
  const Ph3dDecodeResult stage = read(write("glow.usda"));
  // Once, however many are drawn with it.
  ASSERT_EQ(_result.leftOut.size(), 1u);
  EXPECT_EQ(_result.leftOut[0], "1 light a material adds to what is behind it");
  // The rest of it is there.
  ASSERT_EQ(stage.materials.size(), 1u);
  EXPECT_EQ(stage.materials[0].name, "Glow");
}

TEST_F(PhUsdExport, FlatLightsKeepTheirSize) {
  using Type = PhLightComponent3d::LightType;
  const auto add = [&](const std::string &name, Type type, float width,
                       float height) {
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(type);
    light->setAreaWidth(width);
    light->setAreaHeight(height);
    light->setIntensity(7.0f);
    PhNode3d *node = _root.createChild(name);
    node->transform().setScale({2, 2, 2});
    node->addComponent(std::move(light));
  };
  add("Panel", Type::Rectangle, 0.5f, 2.0f);
  add("Dish", Type::Disk, 1.5f, 1.5f);
  add("Oval", Type::Disk, 1.0f, 3.0f);

  const std::string path = write("a.usda");
  EXPECT_TRUE(_result.leftOut.empty());
  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadFromFile(path));
  const auto root = PhScene3dArchive::instantiateContainer(model);
  ASSERT_NE(root, nullptr);
  int found = 0;
  const std::function<void(const PhNode3d &)> walk = [&](const PhNode3d &node) {
    if (const auto *light = node.getComponent<PhLightComponent3d>()) {
      ++found;
      const std::string name = node.name() == "Panel" || node.name() == "Dish"
                                   ? node.name()
                                   : "Oval";
      SCOPED_TRACE(name);
      EXPECT_EQ(light->lightType(),
                name == "Panel" ? Type::Rectangle : Type::Disk);
      EXPECT_NEAR(light->intensity(), 7.0f, 1e-3f);
      // As large as they stand in the scene.
      const auto world = node.worldMatrix().toEigen();
      EXPECT_NEAR(light->areaWidth() * world.col(0).norm(),
                  name == "Panel"  ? 1.0f
                  : name == "Dish" ? 3.0f
                                   : 2.0f,
                  1e-4f);
      EXPECT_NEAR(light->areaHeight() * world.col(1).norm(),
                  name == "Panel"  ? 4.0f
                  : name == "Dish" ? 3.0f
                                   : 6.0f,
                  1e-4f);
    }
    for (const PhNode3d *child : node.children())
      walk(*child);
  };
  walk(*root);
  EXPECT_EQ(found, 3);
}

TEST_F(PhUsdExport, BodiesAndJointsAreAsTheyWere) {
  auto world = std::make_shared<PhPhysicsWorldComponent3d>();
  world->setGravity({0, -3, 0});
  _root.createChild("World")->addComponent(std::move(world));

  const auto body = [&](const std::string &name, const PhVector3f &at) {
    PhNode3d *node = _root.createChild(name);
    node->transform().setPosition(at);
    auto shape = std::make_shared<PhCollisionShapeResource>();
    shape->setShapeType(PhCollisionShapeType::Box);
    shape->setHalfExtents({0.5f, 1.0f, 1.5f});
    auto collider = std::make_shared<PhColliderComponent3d>();
    collider->setShape(PhRef<PhCollisionShapeResource>(std::move(shape)));
    node->addComponent(std::move(collider));
    auto made = std::make_shared<PhRigidBodyComponent3d>();
    made->setMotionType(PhPhysicsBodyMotion::Dynamic);
    made->setMass(2.5f);
    node->addComponent(made);
    return made;
  };
  const auto base = body("Base", {0, 0, 0});
  const auto arm = body("Arm", {3, 0, 1});
  arm->setInertiaDiagonal({1, 2, 3});
  arm->setCenterOfMass({0, 0.1f, 0.2f});
  arm->setAngularVelocity({1, 2, 3});
  arm->node()->transform().setRotation(PhQuaternionf(
      Eigen::Quaternionf(Eigen::AngleAxisf(0.7f, Eigen::Vector3f::UnitX()))));

  auto hinge = std::make_shared<PhJointComponent3d>();
  hinge->setName("Elbow");
  hinge->setJointType(PhPhysicsJointType::Hinge);
  hinge->setConnectedBody(PhRef<PhRigidBodyComponent3d>(base));
  hinge->setAnchor({-1, 0.5f, 0.25f});
  hinge->setAxis({0, 0.6f, 0.8f});
  hinge->setLowerLimit(-0.5f);
  hinge->setUpperLimit(1.5f);
  hinge->setBreakForce(120.0f);
  hinge->setBreakTorque(30.0f);
  arm->node()->addComponent(hinge);
  auto servo = std::make_shared<PhActuatorComponent3d>();
  servo->setTargetJoint(PhRef<PhJointComponent3d>(hinge));
  servo->setActuatorType(PhPhysicsActuatorType::Position);
  servo->setGain(50.0f);
  servo->setDamping(5.0f);
  servo->setControl(0.9f);
  servo->setForceMin(-20.0f);
  servo->setForceMax(20.0f);
  arm->node()->addComponent(std::move(servo));

  const Ph3dDecodeResult result = read(write("a.usda"));
  EXPECT_TRUE(_result.leftOut.empty());
  ASSERT_TRUE(result.physics.gravity);
  expectNear(*result.physics.gravity, {0, -3, 0});
  const auto *moved = bodyOf(result, "Arm");
  ASSERT_NE(moved, nullptr);
  EXPECT_FLOAT_EQ(moved->mass, 2.5f);
  expectNear(moved->inertiaDiagonal, {1, 2, 3}, 1e-4f);
  expectNear(moved->centerOfMass, {0, 0.1f, 0.2f});
  expectNear(moved->angularVelocity, {1, 2, 3}, 1e-4f);
  ASSERT_EQ(result.physics.colliders.size(), 2u);
  expectNear(
      result.physics.shapes[result.physics.colliders[0].shape].halfExtents,
      {0.5f, 1.0f, 1.5f});

  ASSERT_EQ(result.physics.joints.size(), 1u);
  const auto &joint = result.physics.joints[0];
  EXPECT_EQ(joint.name, "Elbow");
  EXPECT_EQ(result.nodes[result.physics.bodies[joint.to].node].name, "Base");
  expectNear(joint.anchor, {-1, 0.5f, 0.25f}, 1e-4f);
  expectNear(joint.axis, {0, 0.6f, 0.8f}, 1e-4f);
  EXPECT_NEAR(joint.lowerLimit, -0.5f, 1e-4f);
  EXPECT_NEAR(joint.upperLimit, 1.5f, 1e-4f);
  EXPECT_FLOAT_EQ(joint.breakForce, 120.0f);
  EXPECT_FLOAT_EQ(joint.breakTorque, 30.0f);
  ASSERT_TRUE(joint.drive);
  EXPECT_NEAR(joint.drive->stiffness, 50.0f, 1e-3f);
  EXPECT_NEAR(joint.drive->damping, 5.0f, 1e-3f);
  EXPECT_NEAR(joint.drive->target, 0.9f, 1e-4f);
  EXPECT_NEAR(joint.drive->maxForce, 20.0f, 1e-3f);
}

TEST_F(PhUsdExport, ABodyOnAScaledNodeIsWhereItWas) {
  const auto body = [&](const std::string &name, PhPhysicsBodyMotion motion) {
    PhNode3d *node = _root.createChild(name);
    node->transform().setScale({2.0f, 0.5f, 4.0f});
    auto shape = std::make_shared<PhCollisionShapeResource>();
    shape->setShapeType(PhCollisionShapeType::Box);
    shape->setHalfExtents({0.5f, 1.0f, 1.5f});
    auto collider = std::make_shared<PhColliderComponent3d>();
    collider->setShape(PhRef<PhCollisionShapeResource>(std::move(shape)));
    PhTransformf at;
    at.setPosition({1, 2, 3});
    at.setRotation(PhQuaternionf(Eigen::Quaternionf(
        Eigen::AngleAxisf(0.7f, Eigen::Vector3f(1, 1, 0).normalized()))));
    collider->setLocalTransform(at);
    node->addComponent(std::move(collider));
    auto made = std::make_shared<PhRigidBodyComponent3d>();
    made->setMotionType(motion);
    made->setInertiaDiagonal({1, 2, 3});
    made->setCenterOfMass({0.3f, 0.1f, 0.2f});
    node->addComponent(std::move(made));
  };
  body("Falls", PhPhysicsBodyMotion::Dynamic);
  body("Stays", PhPhysicsBodyMotion::Static);

  const Ph3dDecodeResult result = read(write("a.usda"));
  const auto *falls = bodyOf(result, "Falls");
  ASSERT_NE(falls, nullptr);
  expectNear(falls->centerOfMass, {0.3f, 0.1f, 0.2f});
  expectNear(falls->inertiaDiagonal, {1, 2, 3}, 1e-4f);
  ASSERT_EQ(result.physics.colliders.size(), 2u);
  for (const auto &collider : result.physics.colliders) {
    // Along its own axes, as large as the node makes it.
    const Eigen::Matrix3f large =
        Eigen::Vector3f(2.0f, 0.5f, 4.0f).asDiagonal() *
        Eigen::AngleAxisf(0.7f, Eigen::Vector3f(1, 1, 0).normalized())
            .toRotationMatrix();
    expectNear(result.physics.shapes[collider.shape].halfExtents,
               PhVector3f(Eigen::Vector3f(
                   large.colwise().norm().transpose().cwiseProduct(
                       Eigen::Vector3f(0.5f, 1.0f, 1.5f)))),
               1e-3f);
    // The nodes of both are at the origin; what is not in the collider is in
    // that of a node of its own.
    const Ph3dDecodeNode &node = result.nodes[collider.node];
    expectNear(
        PhVector3f(node.position.toEigen() + collider.position.toEigen()),
        {2, 1, 12}, 1e-4f);
  }
}

namespace {

// What a backend is given of a scene, by the names of its nodes and in the
// world.
struct Simulated {
  struct Box {
    PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Static;
    float mass = 0.0f;
    Eigen::Matrix4f half; // from the middle to each side
  };
  struct Joint {
    std::string to;
    PhPhysicsJointType type = PhPhysicsJointType::Fixed;
    Eigen::Vector3f anchor, axis;
    float lower = 0.0f, upper = 0.0f;
  };
  std::map<std::string, Box> boxes;
  std::map<std::string, Joint> joints; // by what they hold
  std::set<std::pair<std::string, std::string>> passes;
};

Eigen::Isometry3f poseOf(const PhTransformf &at) {
  Eigen::Isometry3f pose = Eigen::Isometry3f::Identity();
  pose.translate(at.position().toEigen());
  pose.rotate(at.rotation().toEigen());
  return pose;
}

Simulated simulatedOf(std::unique_ptr<PhNode3d> model) {
  PhScene3d scene;
  scene.rootNode()->addChild(std::move(model));
  std::map<std::string, std::string> names;
  const std::function<void(const PhNode3d &)> walk = [&](const PhNode3d &node) {
    names[node.id()] = node.name();
    for (const PhNode3d *child : node.children())
      walk(*child);
  };
  walk(*scene.rootNode());

  Simulated out;
  const PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  std::map<std::string, const PhPhysicsBodyDesc *> bodies;
  for (const auto &body : snapshot.bodies)
    bodies[body.bodyId] = &body;
  const auto nameOf = [&](const std::string &body) {
    return bodies.contains(body) ? names[bodies[body]->nodeId] : std::string();
  };
  for (const auto &collider : snapshot.colliders) {
    const PhPhysicsBodyDesc *body = bodies[collider.bodyId];
    if (!body)
      continue;
    const auto shape = std::ranges::find(snapshot.shapes, collider.shapeId,
                                         &PhCollisionShapeDesc::shapeId);
    Simulated::Box &box = out.boxes[nameOf(collider.bodyId)];
    box.motion = body->motion;
    box.mass = body->mass;
    // A backend is told of no scale: it is in the shape.
    box.half = (poseOf(body->worldTransform) * poseOf(collider.localTransform))
                   .matrix();
    box.half.topLeftCorner<3, 3>() *= shape->halfExtents.toEigen().asDiagonal();
  }
  for (const auto &joint : snapshot.joints) {
    const Eigen::Isometry3f body = poseOf(bodies[joint.bodyId]->worldTransform);
    out.joints[nameOf(joint.bodyId)] = {nameOf(joint.connectedBodyId),
                                        joint.type,
                                        body * joint.anchor.toEigen(),
                                        body.linear() *
                                            joint.axis.toEigen().normalized(),
                                        joint.lowerLimit,
                                        joint.upperLimit};
  }
  for (const auto &body : snapshot.bodies)
    for (const std::string &other : body.collisionExclusions) {
      std::string a = nameOf(body.bodyId), b = nameOf(other);
      out.passes.insert(std::minmax(a, b));
    }
  return out;
}

} // namespace

// An arm whose links are under each other, in a node with a scale: a stage has
// it that the scale goes for what collides, and that no body is under another.
TEST_F(PhUsdExport, AnArmOfLinksIsTheSameToABackend) {
  auto robot = std::make_unique<PhNode3d>("Robot");
  robot->addComponent(std::make_shared<PhPhysicsWorldComponent3d>());
  robot->transform().setPosition({1, 2, 3});
  robot->transform().setScale({2, 2, 2});
  robot->transform().setRotation(PhQuaternionf(Eigen::Quaternionf(
      Eigen::AngleAxisf(0.6f, Eigen::Vector3f(1, 2, 3).normalized()))));

  std::shared_ptr<PhRigidBodyComponent3d> last;
  PhNode3d *parent = robot.get();
  for (const std::string name : {"Foot", "Upper", "Lower", "Grip"}) {
    PhNode3d *node = parent->createChild(name);
    node->transform().setPosition({0.1f, 0.4f, -0.2f});
    node->transform().setRotation(PhQuaternionf(Eigen::Quaternionf(
        Eigen::AngleAxisf(0.3f, Eigen::Vector3f(3, 1, 2).normalized()))));
    // Unlike along each axis on the last.
    if (name == "Grip")
      node->transform().setScale({0.5f, 3.0f, 1.5f});
    auto body = std::make_shared<PhRigidBodyComponent3d>();
    body->setMotionType(last ? PhPhysicsBodyMotion::Dynamic
                             : PhPhysicsBodyMotion::Static);
    body->setMass(last ? 1.5f : 1.0f);
    node->addComponent(body);

    // On a node of its own under the second, turned and scaled itself.
    PhNode3d *holder = node;
    if (name == "Upper") {
      holder = node->createChild("Guard");
      holder->transform().setPosition({0, 0.1f, 0});
      holder->transform().setScale({1, 2, 1});
    }
    auto shape = std::make_shared<PhCollisionShapeResource>();
    shape->setShapeType(PhCollisionShapeType::Box);
    shape->setHalfExtents({0.05f, 0.2f, 0.1f});
    auto collider = std::make_shared<PhColliderComponent3d>();
    collider->setShape(PhRef<PhCollisionShapeResource>(std::move(shape)));
    PhTransformf at;
    at.setPosition({0.02f, 0.2f, 0.01f});
    if (name != "Upper")
      at.setRotation(PhQuaternionf(Eigen::Quaternionf(
          Eigen::AngleAxisf(0.2f, Eigen::Vector3f::UnitZ()))));
    collider->setLocalTransform(at);
    holder->addComponent(std::move(collider));

    if (last) {
      auto joint = std::make_shared<PhJointComponent3d>();
      joint->setName(name + " Joint");
      joint->setJointType(name == "Grip" ? PhPhysicsJointType::Slider
                                         : PhPhysicsJointType::Hinge);
      joint->setConnectedBody(PhRef<PhRigidBodyComponent3d>(last));
      joint->setAnchor({0.01f, -0.1f, 0.03f});
      joint->setAxis({0.6f, 0, 0.8f});
      joint->setLowerLimit(-0.25f);
      joint->setUpperLimit(0.75f);
      node->addComponent(std::move(joint));
      body->setCollisionExclusions({last->id()});
    }
    last = body;
    parent = node;
  }
  PhNode3d *made = robot.get();
  _root.addChild(std::move(robot));
  const std::string path = (_files.root() / "arm.usda").generic_string();
  _result = PhUsdSceneExporter().write(*made, path);
  ASSERT_TRUE(_result.done) << _result.error;
  EXPECT_TRUE(_result.leftOut.empty());

  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadFromFile(path));
  auto again = PhScene3dArchive::instantiateContainer(model);
  ASSERT_NE(again, nullptr);
  const Simulated before = simulatedOf(
      PhScene3dArchive::instantiateNode(PhScene3dArchive::saveNode(*made)));
  const Simulated after = simulatedOf(std::move(again));

  ASSERT_EQ(before.boxes.size(), 4u);
  ASSERT_EQ(before.joints.size(), 3u);
  // The one that stands is its collider alone.
  const auto named = [](std::string name) {
    return name == "Foot" ? "Collider" : name;
  };
  for (const auto &[name, box] : before.boxes) {
    SCOPED_TRACE(name);
    const auto found = after.boxes.find(named(name));
    if (found == after.boxes.end()) {
      ADD_FAILURE() << "not there";
      continue;
    }
    EXPECT_EQ(found->second.motion, box.motion);
    if (box.motion == PhPhysicsBodyMotion::Dynamic)
      EXPECT_FLOAT_EQ(found->second.mass, box.mass);
    EXPECT_TRUE(found->second.half.isApprox(box.half, 1e-4f))
        << found->second.half << "\n\n"
        << box.half;
  }
  for (const auto &[name, joint] : before.joints) {
    SCOPED_TRACE(name);
    const auto found = after.joints.find(name);
    if (found == after.joints.end()) {
      ADD_FAILURE() << "not there";
      continue;
    }
    EXPECT_EQ(found->second.type, joint.type);
    EXPECT_LT((found->second.anchor - joint.anchor).norm(), 1e-4f);
    EXPECT_LT((found->second.axis - joint.axis).norm(), 1e-4f);
    EXPECT_NEAR(found->second.lower, joint.lower, 1e-4f);
    EXPECT_NEAR(found->second.upper, joint.upper, 1e-4f);
    if (joint.to != "Foot")
      EXPECT_EQ(found->second.to, joint.to);
  }
  for (const auto &[a, b] : before.passes)
    EXPECT_TRUE(after.passes.contains(std::minmax(named(a), named(b))))
        << a << " and " << b;
}

// A node alone is where it is in its scene, and one that is off is not there.
TEST_F(PhUsdExport, OnlyWhatIsAskedForAndOn) {
  PhNode3d *group = _root.createChild("Group");
  group->transform().setPosition({5, 0, 0});
  PhNode3d *kept = draws(*group, "Kept", mesh(), {});
  kept->transform().setPosition({0, 1, 0});
  draws(*kept, "Off", mesh(), {})->setActive(false);
  draws(_root, "Other", mesh(), {});

  const std::string path = (_files.root() / "a.usda").generic_string();
  ASSERT_TRUE(PhUsdSceneExporter().write(*kept, path).done);
  const Ph3dDecodeResult result = read(path);
  const Ph3dDecodeNode *node = nodeOf(result, "Kept");
  ASSERT_NE(node, nullptr);
  expectNear(node->position, {5, 1, 0});
  EXPECT_EQ(nodeOf(result, "Off"), nullptr);
  EXPECT_EQ(nodeOf(result, "Other"), nullptr);
}

TEST_F(PhUsdExport, RefusesWhatIsNoStage) {
  const PhSceneExport3d result = PhUsdSceneExporter().write(
      _root, (_files.root() / "a.obj").generic_string());
  EXPECT_FALSE(result.done);
  EXPECT_FALSE(result.error.empty());
}
