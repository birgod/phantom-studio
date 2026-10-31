#include <Ph3dCodec.hpp>
#include <PhAnimationClipResource.hpp>
#include <PhAnimationComponent3d.hpp>
#include <PhAnimationPlayer.hpp>
#include <PhBase64.hpp>
#include <PhCodecs.hpp>
#include <PhFilePath.hpp>
#include <PhMesh3dResource.hpp>
#include <PhMeshComponent3d.hpp>
#include <PhNode3d.hpp>
#include <PhScene3dArchive.hpp>
#include <PhSceneContainer3dResource.hpp>
#include <PhSkin3dResource.hpp>
#include <PhSkinComponent3d.hpp>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <memory>
#include <numbers>
#include <string>

// A skinned, animated glTF from the file to a mesh that bends: the codec keeps
// the hierarchy, the container makes a skin and a clip that name joints by
// path, the model is built with a skin and an animation on it, and moving a
// joint moves the vertices it holds.
namespace {

namespace fs = std::filesystem;

template <typename T>
void append(std::string &bytes, std::initializer_list<T> values) {
  for (T value : values)
    bytes.append(reinterpret_cast<const char *>(&value), sizeof(T));
}

// Two bones standing on Y, one unit each, and a triangle whose tip (0, 2, 0)
// follows the upper bone. The animation turns the upper bone a quarter turn
// about Z over a second.
//
//   Armature
//   ├─ Bone0          at the origin
//   │  └─ Bone1       one unit up
//   └─ Mesh           skinned by both
std::string skinnedArm() {
  std::string bin;
  append<float>(bin, {0, 0, 0, 0.1f, 0, 0, 0, 2, 0}); // positions      0  36
  append<uint8_t>(bin, {0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0}); // joints 36 12
  append<float>(bin, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0});   // weights 48 48
  append<uint16_t>(bin, {0, 1, 2, 0});                        // indices 96 8
  // Inverse bind matrices, column major: identity, and one unit down.
  append<float>(bin, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}); // 104
  append<float>(bin, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 1});
  append<float>(bin, {0, 1}); // times  232 8
  const float s = std::sqrt(0.5f);
  append<float>(bin, {0, 0, 0, 1, 0, 0, s, s}); // rotations 240
  const std::string uri =
      "data:application/octet-stream;base64," +
      phBase64Encode(reinterpret_cast<const uint8_t *>(bin.data()), bin.size());
  return R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [
    {"name": "Armature", "children": [1, 3]},
    {"name": "Bone0", "children": [2]},
    {"name": "Bone1", "translation": [0, 1, 0]},
    {"name": "Mesh", "mesh": 0, "skin": 0}
  ],
  "meshes": [{"name": "Arm", "primitives": [{
    "attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2},
    "indices": 3}]}],
  "skins": [{"joints": [1, 2], "inverseBindMatrices": 4}],
  "animations": [{"name": "Wave",
    "channels": [{"sampler": 0, "target": {"node": 2, "path": "rotation"}}],
    "samplers": [{"input": 5, "output": 6, "interpolation": "LINEAR"}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
     "min": [0, 0, 0], "max": [0.1, 2, 0]},
    {"bufferView": 1, "componentType": 5121, "count": 3, "type": "VEC4"},
    {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"},
    {"bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR"},
    {"bufferView": 4, "componentType": 5126, "count": 2, "type": "MAT4"},
    {"bufferView": 5, "componentType": 5126, "count": 2, "type": "SCALAR",
     "min": [0], "max": [1]},
    {"bufferView": 6, "componentType": 5126, "count": 2, "type": "VEC4"}
  ],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 36},
    {"buffer": 0, "byteOffset": 36, "byteLength": 12},
    {"buffer": 0, "byteOffset": 48, "byteLength": 48},
    {"buffer": 0, "byteOffset": 96, "byteLength": 6},
    {"buffer": 0, "byteOffset": 104, "byteLength": 128},
    {"buffer": 0, "byteOffset": 232, "byteLength": 8},
    {"buffer": 0, "byteOffset": 240, "byteLength": 32}
  ],
  "buffers": [{"byteLength": )" +
         std::to_string(bin.size()) + R"(, "uri": ")" + uri + R"("}]
})";
}

class Fixture {
public:
  Fixture()
      : _dir(fs::temp_directory_path() /
             ("ph-skinned-model-" +
              std::to_string(std::chrono::steady_clock::now()
                                 .time_since_epoch()
                                 .count()))) {
    fs::create_directories(_dir);
    std::ofstream(_dir / "arm.gltf", std::ios::binary) << skinnedArm();
  }
  ~Fixture() {
    std::error_code ec;
    fs::remove_all(_dir, ec);
  }
  std::string path() const { return PhFilePath::toUtf8(_dir / "arm.gltf"); }

private:
  fs::path _dir;
};

PhVector3f vertex(const PhMesh3dResource &mesh, size_t i) {
  const auto *vertices = reinterpret_cast<const PhMesh3d::Vertex *>(
      mesh.getMesh()->getVertexData().data());
  return vertices[i].position;
}

} // namespace

TEST(PhSkinnedModel, TheCodecKeepsTheHierarchyTheSkinAndTheAnimation) {
  Fixture fixture;
  Ph3dDecodeResult result;
  auto *codec = Ph3dCodecForExtension("gltf");
  ASSERT_NE(codec, nullptr);
  ASSERT_TRUE(codec->decode(fixture.path(), result));

  ASSERT_EQ(result.nodes.size(), 4u);
  EXPECT_EQ(result.nodes[2].name, "Bone1");
  EXPECT_EQ(result.nodes[2].parent, 1);
  EXPECT_NEAR(result.nodes[2].position.y(), 1.0f, 1e-6f);
  ASSERT_EQ(result.nodes[3].primitives.size(), 1u);
  EXPECT_EQ(result.nodes[3].skin, 0);

  // Not baked: the primitive is in its node's space.
  ASSERT_EQ(result.primitives.size(), 1u);
  const auto &mesh = result.primitives[0].mesh;
  ASSERT_EQ(mesh.joints.size(), 3u);
  ASSERT_EQ(mesh.weights.size(), 3u);

  ASSERT_EQ(result.skins.size(), 1u);
  EXPECT_EQ(result.skins[0].joints, (std::vector<int>{1, 2}));
  EXPECT_NEAR(result.skins[0].inverseBindMatrices[1].toEigen()(1, 3), -1.0f,
              1e-6f);

  ASSERT_EQ(result.animations.size(), 1u);
  const auto &channel = result.animations[0].channels.at(0);
  EXPECT_EQ(channel.node, 2);
  EXPECT_EQ(channel.property, Ph3dDecodeChannel::Property::Rotation);
  EXPECT_EQ(channel.times, (std::vector<float>{0.0f, 1.0f}));
}

TEST(PhSkinnedModel, AJointThatMovesBendsTheVerticesItHolds) {
  Fixture fixture;
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(fixture.path()));
  ASSERT_EQ(container->getSkins().size(), 1u);
  EXPECT_EQ(
      container->getSkins()[0].skin->getJointPaths(),
      (std::vector<std::string>{"Armature/Bone0", "Armature/Bone0/Bone1"}));

  std::unique_ptr<PhNode3d> root(
      PhScene3dArchive::instantiateContainer(*container));
  ASSERT_NE(root, nullptr);
  PhNode3d *bone1 = root->findByPath("Armature/Bone0/Bone1");
  PhNode3d *meshNode = root->findByPath("Armature/Mesh");
  ASSERT_NE(bone1, nullptr);
  ASSERT_NE(meshNode, nullptr);
  auto *skin = meshNode->getComponent<PhSkinComponent3d>();
  auto *mesh = meshNode->getComponent<PhMeshComponent3d>();
  ASSERT_NE(skin, nullptr);
  ASSERT_NE(mesh, nullptr);
  EXPECT_EQ(skin->getSkeleton().get(), root.get());

  // At rest the deformed mesh is the mesh.
  skin->deform();
  ASSERT_NE(skin->getSkinnedMesh(), nullptr) << skin->getStatus();
  EXPECT_EQ(mesh->getDrawnMesh(), skin->getSkinnedMesh());
  EXPECT_LT((vertex(*skin->getSkinnedMesh(), 2) - PhVector3f(0, 2, 0)).norm(),
            1e-5f);

  // A quarter turn of the upper bone about Z takes the tip from (0, 2, 0) to
  // (-1, 1, 0); the vertices the lower bone holds stay.
  bone1->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), std::numbers::pi_v<float> / 2.0f));
  skin->deform();
  EXPECT_LT((vertex(*skin->getSkinnedMesh(), 2) - PhVector3f(-1, 1, 0)).norm(),
            1e-5f);
  EXPECT_LT(
      (vertex(*skin->getSkinnedMesh(), 1) - PhVector3f(0.1f, 0, 0)).norm(),
      1e-5f);
  // What is saved is still the mesh as authored.
  EXPECT_LT((vertex(*mesh->getMesh().get(), 2) - PhVector3f(0, 2, 0)).norm(),
            1e-6f);

  // Moving the whole model moves nothing relative to it.
  root->transform().setPosition(PhVector3f(5, 0, 0));
  skin->deform();
  EXPECT_LT((vertex(*skin->getSkinnedMesh(), 2) - PhVector3f(-1, 1, 0)).norm(),
            1e-5f);
}

TEST(PhSkinnedModel, TheAnimationTurnsTheJointByItsPath) {
  Fixture fixture;
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(fixture.path()));
  ASSERT_EQ(container->getAnimations().size(), 1u);
  EXPECT_EQ(container->getAnimations()[0].name, "Wave");
  const PhAnimationClip &clip = container->getAnimations()[0].clip->clip();
  ASSERT_EQ(clip.tracks().size(), 1u);
  EXPECT_EQ(clip.tracks()[0].path(), "Armature/Bone0/Bone1:rotation");

  std::unique_ptr<PhNode3d> root(
      PhScene3dArchive::instantiateContainer(*container));
  ASSERT_NE(root, nullptr);
  EXPECT_NE(root->getComponent<PhAnimationComponent3d>(), nullptr);

  // Played where the model is, the track finds its joint by path: no id.
  PhAnimationPlayer player;
  player.setClip(clip);
  // Halfway: the clip loops, so its end is its start again.
  player.setTime(0.5);
  player.evaluate(nullptr, [&](const std::string &path) -> PhObject * {
    return root->findByPath(path);
  });
  PhNode3d *bone1 = root->findByPath("Armature/Bone0/Bone1");
  const PhQuaternionf expected(PhVector3f::UnitZ(),
                               std::numbers::pi_v<float> / 4.0f);
  EXPECT_NEAR(
      std::abs(bone1->transform().rotation().toEigen().dot(expected.toEigen())),
      1.0f, 1e-5f);
}
