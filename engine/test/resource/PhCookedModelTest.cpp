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
  made.materials[1].coatColor = PhColor(0.6f, 0.5f, 0.4f, 1.0f);
  made.materials[1].coatRoughnessAnisotropy = 0.65f;
  made.materials[1].geometryCoatTangentRotation = 70.0f;
  made.materials[1].coatDarkening = 0.85f;
  made.materials[1].thinFilmWeight = 0.35f;
  made.materials[1].thinFilmThickness = 0.45f;
  made.materials[1].thinFilmIor = 1.55f;
  made.materials[1].fuzzWeight = 0.6f;
  made.materials[1].fuzzColor = PhColor(0.9f, 0.8f, 0.7f, 1.0f);
  made.materials[1].fuzzRoughness = 0.2f;
  made.materials[1].transmissionWeight = 0.8f;
  made.materials[1].transmissionColor = PhColor(0.2f, 0.7f, 0.4f, 1.0f);
  made.materials[1].transmissionDepth = 0.3f;
  made.materials[1].transmissionDispersionScale = 0.4f;
  made.materials[1].transmissionDispersionAbbeNumber = 55.0f;
  made.materials[1].geometryThickness = 0.6f;
  made.materials[1].geometryThinWalled = true;
  made.materials[1].subsurfaceWeight = 0.45f;
  made.materials[1].subsurfaceColor = PhColor(0.3f, 0.9f, 0.1f, 1.0f);
  made.materials[1].subsurfaceRadius = 0.02f;
  made.materials[1].subsurfaceRadiusScale = PhColor(0.9f, 0.4f, 0.2f, 1.0f);
  made.materials[1].subsurfaceScatterAnisotropy = -0.3f;
  made.materials[1].subsurfaceTranslucency = 0.65f;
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
  made.lights[0].isInUnits = true;
  made.copies.resize(1);
  made.copies[0].positions.assign(2, PhVector3f(1.0f, 0.0f, 0.0f));
  Ph3dDecodePhysics &physics = made.physics;
  physics.bodies.resize(2);
  physics.bodies[0].node = 0;
  physics.bodies[0].motion = PhPhysicsBodyMotion::Static;
  physics.bodies[1].node = 1;
  physics.bodies[1].mass = 2.5f;
  physics.bodies[1].centerOfMass = PhVector3f(0.0f, 0.1f, 0.2f);
  physics.bodies[1].inertiaDiagonal = PhVector3f(1.0f, 2.0f, 3.0f);
  physics.bodies[1].inertiaRotation = PhQuaternionf(0.5f, 0.5f, 0.5f, 0.5f);
  physics.bodies[1].linearVelocity = PhVector3f(4.0f, 0.0f, 0.0f);
  physics.bodies[1].angularVelocity = PhVector3f(0.0f, 5.0f, 0.0f);
  physics.bodies[1].startAsleep = true;
  physics.bodies[1].passes = {0};
  physics.shapes.resize(2);
  physics.shapes[0].name = "Ball";
  physics.shapes[0].key = "Ball";
  physics.shapes[0].type = PhCollisionShapeType::Sphere;
  physics.shapes[0].radius = 0.75f;
  physics.shapes[1].type = PhCollisionShapeType::ConvexHull;
  physics.shapes[1].primitive = 0;
  physics.surfaces.resize(1);
  physics.surfaces[0].key = "Ice";
  physics.surfaces[0].friction = 0.05f;
  physics.surfaces[0].restitution = 0.5f;
  physics.colliders.resize(1);
  physics.colliders[0].node = 1;
  physics.colliders[0].shape = 0;
  physics.colliders[0].surface = 0;
  physics.colliders[0].position = PhVector3f(0.0f, 0.5f, 0.0f);
  physics.colliders[0].layer = 2;
  physics.colliders[0].mask = 5;
  physics.joints.resize(2);
  physics.joints[0].name = "Hinge";
  physics.joints[0].body = 1;
  physics.joints[0].to = 0;
  physics.joints[0].type = PhPhysicsJointType::Hinge;
  physics.joints[0].anchor = PhVector3f(0.0f, 1.0f, 0.0f);
  physics.joints[0].axis = PhVector3f(1.0f, 0.0f, 0.0f);
  physics.joints[0].lowerLimit = -0.5f;
  physics.joints[0].upperLimit = 1.5f;
  physics.joints[0].drive = Ph3dDecodePhysics::Drive{0.25f, 10.0f, 1.0f, 50.0f};
  physics.gravity = PhVector3f(0.0f, -1.62f, 0.0f);
  return made;
}

} // namespace

TEST(PhCookedModel, ComesBackWhole) {
  Ph3dDecodeResult was = model();
  was.materials[1].specularRoughnessAnisotropyMap = 2;
  was.materials[1].fuzzColorMap = 0;
  was.materials[1].fuzzRoughnessMap = 1;
  was.materials[1].coatWeightMap = 2;
  was.materials[1].coatRoughnessMap = 1;
  was.materials[1].coatNormalMap = 0;
  was.primitives[0].mesh.secondTexCoords = {
      {0.1f, 0.2f}, {0.3f, 0.4f}, {0.5f, 0.6f}};
  was.materials[1].placement = {{2.0f, 3.0f}, {0.5f, 0.25f}, 90.0f, 1};
  was.materials[1].mapPlacements = {{PhPbrMap::FuzzColor, {{4.0f, 5.0f}}}};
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
  EXPECT_FLOAT_EQ(is.materials[1].coatColor.b, 0.4f);
  EXPECT_FLOAT_EQ(is.materials[1].coatRoughnessAnisotropy, 0.65f);
  EXPECT_FLOAT_EQ(is.materials[1].geometryCoatTangentRotation, 70.0f);
  EXPECT_FLOAT_EQ(is.materials[1].coatDarkening, 0.85f);
  EXPECT_FLOAT_EQ(is.materials[1].thinFilmWeight, 0.35f);
  EXPECT_FLOAT_EQ(is.materials[1].thinFilmThickness, 0.45f);
  EXPECT_FLOAT_EQ(is.materials[1].thinFilmIor, 1.55f);
  EXPECT_FLOAT_EQ(is.materials[1].fuzzWeight, 0.6f);
  EXPECT_FLOAT_EQ(is.materials[1].fuzzColor.g, 0.8f);
  EXPECT_FLOAT_EQ(is.materials[1].fuzzRoughness, 0.2f);
  EXPECT_FLOAT_EQ(is.materials[1].transmissionWeight, 0.8f);
  EXPECT_FLOAT_EQ(is.materials[1].transmissionColor.g, 0.7f);
  EXPECT_FLOAT_EQ(is.materials[1].transmissionDepth, 0.3f);
  EXPECT_FLOAT_EQ(is.materials[1].transmissionDispersionScale, 0.4f);
  EXPECT_FLOAT_EQ(is.materials[1].transmissionDispersionAbbeNumber, 55.0f);
  EXPECT_FLOAT_EQ(is.materials[1].geometryThickness, 0.6f);
  EXPECT_TRUE(is.materials[1].geometryThinWalled);
  EXPECT_FLOAT_EQ(is.materials[1].subsurfaceWeight, 0.45f);
  EXPECT_FLOAT_EQ(is.materials[1].subsurfaceColor.g, 0.9f);
  EXPECT_FLOAT_EQ(is.materials[1].subsurfaceRadius, 0.02f);
  EXPECT_FLOAT_EQ(is.materials[1].subsurfaceRadiusScale.b, 0.2f);
  EXPECT_FLOAT_EQ(is.materials[1].subsurfaceScatterAnisotropy, -0.3f);
  EXPECT_FLOAT_EQ(is.materials[1].subsurfaceTranslucency, 0.65f);
  EXPECT_EQ(is.materials[1].specularRoughnessAnisotropyMap, 2);
  EXPECT_EQ(is.materials[1].fuzzColorMap, 0);
  EXPECT_EQ(is.materials[1].fuzzRoughnessMap, 1);
  EXPECT_EQ(is.materials[1].coatWeightMap, 2);
  EXPECT_EQ(is.materials[1].coatRoughnessMap, 1);
  EXPECT_EQ(is.materials[1].coatNormalMap, 0);
  EXPECT_EQ(is.materials[0].placement, PhUvPlacement());
  EXPECT_EQ(is.materials[1].placement, was.materials[1].placement);
  EXPECT_EQ(is.materials[1].mapPlacements, was.materials[1].mapPlacements);
  ASSERT_EQ(is.primitives.size(), 1u);
  const Ph3dDecodeMesh &mesh = is.primitives[0].mesh;
  EXPECT_EQ(mesh.indices, (std::vector<uint32_t>{0, 1, 2}));
  EXPECT_FLOAT_EQ(mesh.vertices[1].position.z(), 3.0f);
  EXPECT_FLOAT_EQ(mesh.vertices[2].texCoord.y(), 0.25f);
  EXPECT_EQ(mesh.secondTexCoords, was.primitives[0].mesh.secondTexCoords);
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
  EXPECT_TRUE(is.lights.at(0).isInUnits);
  EXPECT_EQ(is.copies.at(0).positions.size(), 2u);
  ASSERT_EQ(is.physics.bodies.size(), 2u);
  EXPECT_EQ(is.physics.bodies[0].motion, PhPhysicsBodyMotion::Static);
  const Ph3dDecodePhysics::Body &body = is.physics.bodies[1];
  EXPECT_EQ(body.node, 1);
  EXPECT_FLOAT_EQ(body.mass, 2.5f);
  EXPECT_FLOAT_EQ(body.centerOfMass.z(), 0.2f);
  EXPECT_FLOAT_EQ(body.inertiaDiagonal.y(), 2.0f);
  EXPECT_FLOAT_EQ(body.inertiaRotation.z(), 0.5f);
  EXPECT_FLOAT_EQ(body.linearVelocity.x(), 4.0f);
  EXPECT_FLOAT_EQ(body.angularVelocity.y(), 5.0f);
  EXPECT_TRUE(body.startAsleep);
  EXPECT_EQ(body.passes, std::vector<int>{0});
  ASSERT_EQ(is.physics.shapes.size(), 2u);
  EXPECT_EQ(is.physics.shapes[0].key, "Ball");
  EXPECT_EQ(is.physics.shapes[0].type, PhCollisionShapeType::Sphere);
  EXPECT_FLOAT_EQ(is.physics.shapes[0].radius, 0.75f);
  EXPECT_EQ(is.physics.shapes[1].primitive, 0);
  EXPECT_FLOAT_EQ(is.physics.surfaces.at(0).friction, 0.05f);
  EXPECT_FLOAT_EQ(is.physics.surfaces.at(0).restitution, 0.5f);
  const Ph3dDecodePhysics::Collider &collider = is.physics.colliders.at(0);
  EXPECT_EQ(collider.shape, 0);
  EXPECT_EQ(collider.surface, 0);
  EXPECT_FLOAT_EQ(collider.position.y(), 0.5f);
  EXPECT_EQ(collider.layer, 2u);
  EXPECT_EQ(collider.mask, 5u);
  ASSERT_EQ(is.physics.joints.size(), 2u);
  const Ph3dDecodePhysics::Joint &joint = is.physics.joints[0];
  EXPECT_EQ(joint.name, "Hinge");
  EXPECT_EQ(joint.body, 1);
  EXPECT_EQ(joint.to, 0);
  EXPECT_EQ(joint.type, PhPhysicsJointType::Hinge);
  EXPECT_FLOAT_EQ(joint.axis.x(), 1.0f);
  EXPECT_FLOAT_EQ(joint.lowerLimit, -0.5f);
  EXPECT_FLOAT_EQ(joint.upperLimit, 1.5f);
  ASSERT_TRUE(joint.drive.has_value());
  EXPECT_FLOAT_EQ(joint.drive->stiffness, 10.0f);
  EXPECT_FLOAT_EQ(joint.drive->maxForce, 50.0f);
  EXPECT_FALSE(is.physics.joints[1].drive.has_value());
  ASSERT_TRUE(is.physics.gravity.has_value());
  EXPECT_FLOAT_EQ(is.physics.gravity->y(), -1.62f);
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
  EXPECT_EQ(uses[0], PhPictureUse::Cutout);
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

// The colour of a cloth's fibres and their roughness are often one picture,
// whose colours are not to be mixed by its alpha then.
TEST(PhCookedModel, HasThePicturesOfClothAndBrushedMetal) {
  Ph3dDecodeResult made = model();
  made.materials.resize(1);
  made.materials[0] = {};
  made.materials[0].fuzzColorMap = 0;
  made.materials[0].fuzzRoughnessMap = 1;
  made.materials[0].specularRoughnessAnisotropyMap = 2;
  auto uses = phModelPictureUses(made);
  ASSERT_EQ(uses.size(), 3u);
  EXPECT_EQ(uses[0], PhPictureUse::Color);
  EXPECT_EQ(uses[1], PhPictureUse::Data);
  EXPECT_EQ(uses[2], PhPictureUse::Data);
  made.materials[0].fuzzColorMap = 1;
  uses = phModelPictureUses(made);
  EXPECT_FALSE(uses[0].has_value());
  EXPECT_EQ(uses[1], PhPictureUse::Data);

  // A coat's.
  made.materials[0] = {};
  made.materials[0].coatWeightMap = 0;
  made.materials[0].coatRoughnessMap = 1;
  made.materials[0].coatNormalMap = 2;
  uses = phModelPictureUses(made);
  EXPECT_EQ(uses[0], PhPictureUse::Data);
  EXPECT_EQ(uses[1], PhPictureUse::Data);
  EXPECT_EQ(uses[2], PhPictureUse::Normal);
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
  // And moves as the file would have it.
  EXPECT_EQ(container.physics().bodies.size(), 2u);
  EXPECT_EQ(container.physics().joints.size(), 2u);
  EXPECT_TRUE(container.physics().gravity.has_value());
  EXPECT_NE(container.collisionSurface(0), nullptr);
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
