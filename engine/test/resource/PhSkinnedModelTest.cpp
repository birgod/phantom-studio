#include <PhEngine.hpp>
#include <animation/PhAnimationPlayer.hpp>
#include <codec/3d/Ph3dCodec.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhBase64.hpp>
#include <core/PhImage.hpp>
#include <device/sensor/PhSensors.hpp>
#include <os/PhFilePath.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/3d/PhSkin3dResource.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/PhScene3dPreview.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/3d/components/PhExpressionsComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMorphTargetsComponent3d.hpp>
#include <scene/3d/components/PhSkinComponent3d.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <numbers>
#include <string>

#include <gtest/gtest.h>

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
  append<float>(bin, {0, 0, 0, 1, 0, 0, s, s});    // rotations 240
  append<float>(bin, {0, 0, 0, 0, 0, 0, 0, 1, 0}); // Reach: the tip up, 272
  append<float>(bin, {0, 1}); // Reach's weight, nothing to all       308 8
  const std::string uri =
      "data:application/octet-stream;base64," + phBase64Encode(bin);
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
    "indices": 3, "targets": [{"POSITION": 7}]}],
    "extras": {"targetNames": ["Reach"]}}],
  "skins": [{"joints": [1, 2], "inverseBindMatrices": 4}],
  "animations": [{"name": "Wave",
    "channels": [{"sampler": 0, "target": {"node": 2, "path": "rotation"}},
                 {"sampler": 1, "target": {"node": 3, "path": "weights"}}],
    "samplers": [{"input": 5, "output": 6, "interpolation": "LINEAR"},
                 {"input": 5, "output": 8, "interpolation": "LINEAR"}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
     "min": [0, 0, 0], "max": [0.1, 2, 0]},
    {"bufferView": 1, "componentType": 5121, "count": 3, "type": "VEC4"},
    {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"},
    {"bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR"},
    {"bufferView": 4, "componentType": 5126, "count": 2, "type": "MAT4"},
    {"bufferView": 5, "componentType": 5126, "count": 2, "type": "SCALAR",
     "min": [0], "max": [1]},
    {"bufferView": 6, "componentType": 5126, "count": 2, "type": "VEC4"},
    {"bufferView": 7, "componentType": 5126, "count": 3, "type": "VEC3"},
    {"bufferView": 8, "componentType": 5126, "count": 2, "type": "SCALAR"}
  ],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 36},
    {"buffer": 0, "byteOffset": 36, "byteLength": 12},
    {"buffer": 0, "byteOffset": 48, "byteLength": 48},
    {"buffer": 0, "byteOffset": 96, "byteLength": 6},
    {"buffer": 0, "byteOffset": 104, "byteLength": 128},
    {"buffer": 0, "byteOffset": 232, "byteLength": 8},
    {"buffer": 0, "byteOffset": 240, "byteLength": 32},
    {"buffer": 0, "byteOffset": 272, "byteLength": 36},
    {"buffer": 0, "byteOffset": 308, "byteLength": 8}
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
      mesh.mesh()->vertexData().data());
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
  ASSERT_EQ(container->skins().size(), 1u);
  EXPECT_EQ(
      container->skins()[0].skin->jointPaths(),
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
  EXPECT_EQ(skin->skeleton().get(), root.get());

  // At rest the deformed mesh is the mesh.
  skin->deform();
  ASSERT_NE(skin->skinnedMesh(), nullptr) << skin->status().message;
  EXPECT_EQ(mesh->drawnMesh(), skin->skinnedMesh());
  EXPECT_LT((vertex(*skin->skinnedMesh(), 2) - PhVector3f(0, 2, 0)).norm(),
            1e-5f);

  // A quarter turn of the upper bone about Z takes the tip from (0, 2, 0) to
  // (-1, 1, 0); the vertices the lower bone holds stay.
  bone1->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), std::numbers::pi_v<float> / 2.0f));
  skin->deform();
  EXPECT_LT((vertex(*skin->skinnedMesh(), 2) - PhVector3f(-1, 1, 0)).norm(),
            1e-5f);
  EXPECT_LT((vertex(*skin->skinnedMesh(), 1) - PhVector3f(0.1f, 0, 0)).norm(),
            1e-5f);
  // What is saved is still the mesh as authored.
  EXPECT_LT((vertex(*mesh->mesh().get(), 2) - PhVector3f(0, 2, 0)).norm(),
            1e-6f);

  // Moving the whole model moves nothing relative to it.
  root->transform().setPosition(PhVector3f(5, 0, 0));
  skin->deform();
  EXPECT_LT((vertex(*skin->skinnedMesh(), 2) - PhVector3f(-1, 1, 0)).norm(),
            1e-5f);
}

// A blend shape moves the mesh as far as its weight, and the skin bends the
// moved mesh: morph, then skin.
TEST(PhSkinnedModel, ABlendShapeMovesTheMeshTheSkinBends) {
  Fixture fixture;
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(fixture.path()));
  std::unique_ptr<PhNode3d> root(
      PhScene3dArchive::instantiateContainer(*container));
  ASSERT_NE(root, nullptr);
  PhNode3d *meshNode = root->findByPath("Armature/Mesh");
  ASSERT_NE(meshNode, nullptr);
  auto *morphs = meshNode->getComponent<PhMorphTargetsComponent3d>();
  auto *skin = meshNode->getComponent<PhSkinComponent3d>();
  auto *mesh = meshNode->getComponent<PhMeshComponent3d>();
  ASSERT_NE(morphs, nullptr) << "a mesh with targets gets the component";
  ASSERT_NE(skin, nullptr);
  EXPECT_EQ(morphs->weights(), (std::map<std::string, double>{{"Reach", 0.0}}));

  // All at zero: nothing moved, nothing copied.
  morphs->morph();
  EXPECT_EQ(morphs->morphedMesh(), nullptr);

  // What it lies by goes along with it, through the skin too.
  const auto authored = mesh->mesh()->mesh();
  authored->setSecondTexCoords(
      std::vector<PhVector2f>(authored->vertexCount(), {0.25f, 0.75f}));

  // Halfway, then all the way; with the skin at rest the bent mesh is the
  // moved one.
  morphs->setWeight("Reach", 0.5);
  morphs->morph();
  ASSERT_NE(morphs->morphedMesh(), nullptr) << morphs->status().message;
  EXPECT_LT((vertex(*morphs->morphedMesh(), 2) - PhVector3f(0, 2.5f, 0)).norm(),
            1e-5f);
  morphs->setWeights({{"Reach", 1.0}});
  skin->deform();
  EXPECT_EQ(mesh->drawnMesh(), skin->skinnedMesh());
  EXPECT_LT((vertex(*skin->skinnedMesh(), 2) - PhVector3f(0, 3, 0)).norm(),
            1e-5f);
  EXPECT_EQ(morphs->morphedMesh()->mesh()->secondTexCoords(),
            authored->secondTexCoords());
  EXPECT_EQ(skin->skinnedMesh()->mesh()->secondTexCoords(),
            authored->secondTexCoords());

  // The upper bone a quarter turn about Z: the moved tip, two units up from
  // the joint, swings to (-2, 1, 0).
  root->findByPath("Armature/Bone0/Bone1")
      ->transform()
      .setRotation(
          PhQuaternionf(PhVector3f::UnitZ(), std::numbers::pi_v<float> / 2.0f));
  skin->deform();
  EXPECT_LT((vertex(*skin->skinnedMesh(), 2) - PhVector3f(-2, 1, 0)).norm(),
            1e-5f);

  // Without the skin, the moved mesh is what is drawn; the mesh itself as
  // authored.
  skin->setEnabled(false);
  EXPECT_EQ(mesh->drawnMesh(), morphs->morphedMesh());
  EXPECT_LT((vertex(*mesh->mesh().get(), 2) - PhVector3f(0, 2, 0)).norm(),
            1e-6f);
}

TEST(PhSkinnedModel, TheAnimationTurnsTheJointByItsPath) {
  Fixture fixture;
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(fixture.path()));
  ASSERT_EQ(container->animations().size(), 1u);
  EXPECT_EQ(container->animations()[0].name, "Wave");
  const auto held = container->animations()[0].clip->clip();
  const PhAnimationClip &clip = *held;
  ASSERT_EQ(clip.tracks().size(), 2u);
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
  player.evaluate([&](const std::string &path) -> PhObject * {
    return root->findByPath(path);
  });
  PhNode3d *bone1 = root->findByPath("Armature/Bone0/Bone1");
  const PhQuaternionf expected(PhVector3f::UnitZ(),
                               std::numbers::pi_v<float> / 4.0f);
  EXPECT_NEAR(
      std::abs(bone1->transform().rotation().toEigen().dot(expected.toEigen())),
      1.0f, 1e-5f);
}

// The blend shape's weights are a track too: on the mesh's morph targets
// component, by the target's name, played by the model's own animation.
TEST(PhSkinnedModel, TheAnimationMovesTheBlendShapesWeights) {
  Fixture fixture;
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(fixture.path()));
  const auto held = container->animations()[0].clip->clip();
  const PhAnimationClip &clip = *held;
  ASSERT_EQ(clip.tracks().size(), 2u);
  EXPECT_EQ(clip.tracks()[1].path(),
            "Armature/Mesh#MorphTargetsComponent3d:weights[Reach]");

  std::unique_ptr<PhNode3d> root(
      PhScene3dArchive::instantiateContainer(*container));
  ASSERT_NE(root, nullptr);
  auto *animation = root->getComponent<PhAnimationComponent3d>();
  ASSERT_NE(animation, nullptr);
  auto *morphs = root->findByPath("Armature/Mesh")
                     ->getComponent<PhMorphTargetsComponent3d>();
  ASSERT_NE(morphs, nullptr);
  PhAnimationPlayer player;
  player.setClip(clip);
  player.setTime(0.25);
  player.evaluate(animation->nodeFinder());
  EXPECT_NEAR(morphs->getWeight("Reach"), 0.25, 1e-5);
  // The rest of the map as it was: one entry written.
  EXPECT_EQ(morphs->weights().size(), 1u);
  morphs->morph();
  ASSERT_NE(morphs->morphedMesh(), nullptr);
  EXPECT_LT(
      (vertex(*morphs->morphedMesh(), 2) - PhVector3f(0, 2.25f, 0)).norm(),
      1e-5f);
}

namespace {
// A triangle in a Z-up, centimetre FBX with one blend channel, "Smile",
// lifting its top vertex 50 cm, its weight keyed from 0 to 100% over a second.
constexpr const char *kFbxBlendShape = R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
	FBXHeaderVersion: 1003
	FBXVersion: 7400
}
GlobalSettings:  {
	Version: 1000
	Properties70:  {
		P: "UpAxis", "int", "Integer", "",2
		P: "UpAxisSign", "int", "Integer", "",1
		P: "FrontAxis", "int", "Integer", "",1
		P: "FrontAxisSign", "int", "Integer", "",-1
		P: "CoordAxis", "int", "Integer", "",0
		P: "CoordAxisSign", "int", "Integer", "",1
		P: "UnitScaleFactor", "double", "Number", "",1
	}
}
Objects:  {
	Geometry: 100, "Geometry::Tri", "Mesh" {
		Vertices: *9 {
			a: 0,0,0,100,0,0,0,0,100
		}
		PolygonVertexIndex: *3 {
			a: 0,1,-3
		}
	}
	Model: 200, "Model::Tri", "Mesh" {
		Version: 232
	}
	Deformer: 300, "Deformer::Morpher", "BlendShape" {
		Version: 100
	}
	Deformer: 400, "SubDeformer::Smile", "BlendShapeChannel" {
		Version: 100
		DeformPercent: 0
		FullWeights: *1 {
			a: 100
		}
	}
	Geometry: 500, "Geometry::Smile", "Shape" {
		Version: 100
		Indexes: *1 {
			a: 2
		}
		Vertices: *3 {
			a: 0,0,50
		}
	}
	AnimationStack: 600, "AnimStack::Take", "" {
	}
	AnimationLayer: 700, "AnimLayer::Base", "" {
	}
	AnimationCurveNode: 800, "AnimCurveNode::DeformPercent", "" {
		Properties70:  {
			P: "d|DeformPercent", "Number", "", "A",0
		}
	}
	AnimationCurve: 900, "AnimCurve::", "" {
		Default: 0
		KeyVer: 4009
		KeyTime: *2 {
			a: 0,46186158000
		}
		KeyValueFloat: *2 {
			a: 0,100
		}
		KeyAttrFlags: *1 {
			a: 24836
		}
		KeyAttrDataFloat: *4 {
			a: 0,0,255790911,0
		}
		KeyAttrRefCount: *1 {
			a: 2
		}
	}
}
Connections:  {
	C: "OO",200,0
	C: "OO",100,200
	C: "OO",300,100
	C: "OO",400,300
	C: "OO",500,400
	C: "OO",700,600
	C: "OO",800,700
	C: "OP",800,400, "DeformPercent"
	C: "OP",900,800, "d|DeformPercent"
}
)";
} // namespace

// An FBX's blend shapes come in as morph targets -- through the file's axes
// and units, like its vertices -- and their keyed weights as tracks.
TEST(PhSkinnedModel, AnFbxsBlendShapesAndTheirWeights) {
  const fs::path dir =
      fs::temp_directory_path() /
      ("ph-fbx-blend-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(dir);
  std::ofstream(dir / "smile.fbx", std::ios::binary) << kFbxBlendShape;
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(PhFilePath::toUtf8(dir / "smile.fbx")));
  std::error_code ec;
  fs::remove_all(dir, ec);

  ASSERT_EQ(container->animations().size(), 1u);
  const auto held = container->animations()[0].clip->clip();
  const PhAnimationClip &clip = *held;
  const PhAnimationTrack *weight = nullptr;
  for (const auto &track : clip.tracks())
    if (track.path().ends_with("#MorphTargetsComponent3d:weights[Smile]"))
      weight = &track;
  ASSERT_NE(weight, nullptr) << "a track for the channel's weight";

  std::unique_ptr<PhNode3d> root(
      PhScene3dArchive::instantiateContainer(*container));
  ASSERT_NE(root, nullptr);
  PhMorphTargetsComponent3d *morphs = nullptr;
  const std::function<void(PhNode3d &)> find = [&](PhNode3d &node) {
    if (auto *m = node.getComponent<PhMorphTargetsComponent3d>())
      morphs = m;
    for (size_t i = 0; i < node.childCount(); ++i)
      find(*node.getChild(i));
  };
  find(*root);
  ASSERT_NE(morphs, nullptr);
  EXPECT_EQ(morphs->weights(), (std::map<std::string, double>{{"Smile", 0.0}}));

  // Halfway through the take, half the weight: the top vertex (a metre from
  // the corner, in the mesh's own space as the vertices are) a quarter of a
  // metre further that way.
  auto *animation = root->getComponent<PhAnimationComponent3d>();
  ASSERT_NE(animation, nullptr);
  PhAnimationPlayer player;
  player.setClip(clip);
  player.setTime(0.5);
  player.evaluate(animation->nodeFinder());
  EXPECT_NEAR(morphs->getWeight("Smile"), 0.5, 1e-3);
  morphs->morph();
  ASSERT_NE(morphs->morphedMesh(), nullptr);
  const auto *mesh = morphs->node()->getComponent<PhMeshComponent3d>();
  const PhMesh3dResource &base = *mesh->mesh().get();
  const size_t count = base.mesh()->vertexCount();
  int top = 0;
  for (size_t i = 0; i < count; ++i) {
    const PhVector3f at = vertex(base, i);
    const PhVector3f moved = vertex(*morphs->morphedMesh(), i);
    if (std::abs(at.x()) < 1e-4f && std::abs(at.norm() - 1.0f) < 1e-4f) {
      ++top;
      EXPECT_LT((moved - at - at * 0.25f).norm(), 1e-4f);
    } else {
      EXPECT_LT((moved - at).norm(), 1e-6f) << "only the top moves";
    }
  }
  EXPECT_GE(top, 1);
}

// A joint twisted half a turn: a vertex weighted half to each side of it,
// blended linearly, falls onto the bone (the pinched wrist); blended as dual
// quaternions it turns a quarter and keeps its distance.
TEST(PhSkinnedModel, DualQuaternionsKeepTheSkinsVolumeThroughATwist) {
  PhNode3d root("Root");
  PhNode3d *bone0 = root.createChild("Bone0");
  PhNode3d *bone1 = bone0->createChild("Bone1");
  bone1->transform().setPosition(PhVector3f(0, 1, 0));
  PhNode3d *meshNode = root.createChild("Mesh");

  std::vector<PhMesh3d::Vertex> vertices(3);
  vertices[0].position = PhVector3f(0.2f, 1, 0); // at the joint
  vertices[1].position = PhVector3f(0, 0, 0);
  vertices[2].position = PhVector3f(0, 2, 0);
  for (auto &v : vertices)
    v.normal = PhVector3f(1, 0, 0);
  auto data = std::make_shared<PhMesh3d>();
  data->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      3);
  const uint32_t indices[] = {0, 1, 2};
  data->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices), sizeof(indices)),
      3);
  data->setInfluences({{{0, 1, 0, 0}, PhVector4f(0.5f, 0.5f, 0, 0)},
                       {{0, 0, 0, 0}, PhVector4f(1, 0, 0, 0)},
                       {{1, 0, 0, 0}, PhVector4f(1, 0, 0, 0)}});
  auto meshComponent = std::make_shared<PhMeshComponent3d>();
  meshComponent->setMesh(
      PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(data)));
  meshNode->addComponent(meshComponent);
  auto skinResource = std::make_shared<PhSkin3dResource>();
  PhMatrix4f down = PhMatrix4f::Identity();
  down.toEigen()(1, 3) = -1.0f;
  skinResource->setJoints(
      {{"Bone0", PhMatrix4f::Identity()}, {"Bone0/Bone1", down}});
  auto skinComponent = std::make_shared<PhSkinComponent3d>();
  PhSkinComponent3d *skin = skinComponent.get();
  meshNode->addComponent(skinComponent);
  skin->setSkin(PhRef<PhSkin3dResource>(skinResource));
  skin->setSkeleton(PhRef<PhNode3d>(&root));

  bone1->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitY(), std::numbers::pi_v<float>));
  skin->deform();
  ASSERT_NE(skin->skinnedMesh(), nullptr) << skin->status().message;
  const auto offAxis = [&] {
    const PhVector3f at = vertex(*skin->skinnedMesh(), 0);
    return std::hypot(at.x(), at.z());
  };
  EXPECT_LT(offAxis(), 1e-4f) << "linear: pinched onto the bone";

  skin->setMethod(PhSkinMethod::DualQuaternion);
  skin->deform();
  EXPECT_NEAR(offAxis(), 0.2f, 1e-4f) << "dual quaternion: as far as it was";
  EXPECT_NEAR(vertex(*skin->skinnedMesh(), 0).y(), 1.0f, 1e-4f);
  // A vertex on one joint only goes where that joint takes it, either way.
  EXPECT_LT((vertex(*skin->skinnedMesh(), 2) - PhVector3f(0, 2, 0)).norm(),
            1e-4f);
}

namespace {
class FakeFace : public PhSensorSourceResource {
public:
  std::shared_ptr<PhExpressionSensor> face =
      std::make_shared<PhExpressionSensor>("Expressions");
  FakeFace() { setSensors({face}); }
};
} // namespace

// A device's expressions move the blend shapes of their names (case aside, or
// as mapped), laid over the weights set: what is saved stays as it was.
TEST(PhExpressionsComponent3d, ADevicesExpressionsMoveTheBlendShapes) {
  Fixture fixture;
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(fixture.path()));
  std::unique_ptr<PhNode3d> root(
      PhScene3dArchive::instantiateContainer(*container));
  PhNode3d *meshNode = root->findByPath("Armature/Mesh");
  auto *morphs = meshNode->getComponent<PhMorphTargetsComponent3d>();
  ASSERT_NE(morphs, nullptr);
  auto component = std::make_shared<PhExpressionsComponent3d>();
  PhExpressionsComponent3d *expressions = component.get();
  meshNode->addComponent(component);
  auto device = std::make_shared<FakeFace>();
  expressions->setDevice(PhRef<PhSensorSourceResource>(device));
  EXPECT_TRUE(expressions->hasLiveContent());
  root->loadNode();

  PhExpressionFrame frame;
  frame.weights = {{"reach", 0.5f}, {"Joy", 1.0f}}; // "Joy": no such target
  device->face->publish(frame);
  expressions->updateNodeContent();
  morphs->morph();
  ASSERT_NE(morphs->morphedMesh(), nullptr) << expressions->status().message;
  EXPECT_LT((vertex(*morphs->morphedMesh(), 2) - PhVector3f(0, 2.5f, 0)).norm(),
            1e-5f);
  EXPECT_NE(expressions->status().message.find("1 of 2"), std::string::npos)
      << expressions->status().message;
  EXPECT_EQ(morphs->getWeight("Reach"), 0.0) << "the weight set, unchanged";

  // Mapped: "Joy" moves Reach; and switched off, the face as it was set.
  expressions->setTargets({{"Joy", "Reach"}, {"reach", ""}});
  expressions->updateNodeContent();
  morphs->morph();
  EXPECT_LT((vertex(*morphs->morphedMesh(), 2) - PhVector3f(0, 3, 0)).norm(),
            1e-5f);
  expressions->setEnabled(false);
  morphs->morph();
  EXPECT_EQ(morphs->morphedMesh(), nullptr);
  root->unloadNode();
}

// A character from a tool, as it comes (a Mixamo download, say): set
// PHANTOM_SKINNED_FBX to it. It comes in standing in metres, its skin at rest
// is its mesh, and its take bends it.
TEST(PhSkinnedModel, AnFbxCharacterStandsBendsAndDances) {
  const char *path = std::getenv("PHANTOM_SKINNED_FBX");
  if (!path || !*path)
    GTEST_SKIP() << "set PHANTOM_SKINNED_FBX to a skinned, animated .fbx";
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(path));
  ASSERT_FALSE(container->skins().empty());
  ASSERT_FALSE(container->animations().empty());
  std::unique_ptr<PhNode3d> root(
      PhScene3dArchive::instantiateContainer(*container));
  ASSERT_NE(root, nullptr);

  std::vector<PhSkinComponent3d *> skins;
  std::function<void(PhNode3d &)> walk = [&](PhNode3d &node) {
    for (auto *skin : node.getComponents<PhSkinComponent3d>())
      skins.push_back(skin);
    for (auto *child : node.children())
      walk(*child);
  };
  walk(*root);
  ASSERT_FALSE(skins.empty());

  for (auto *skin : skins) {
    skin->deform();
    ASSERT_NE(skin->skinnedMesh(), nullptr) << skin->status().message;
    // At rest, the skin is where the mesh is: the bind matrices agree with
    // the skeleton as the file placed it.
    const auto &rest = *skin->skinnedMesh()->mesh();
    const auto &mesh =
        *skin->node()->getComponent<PhMeshComponent3d>()->mesh()->mesh();
    const auto *a =
        reinterpret_cast<const PhMesh3d::Vertex *>(rest.vertexData().data());
    const auto *b =
        reinterpret_cast<const PhMesh3d::Vertex *>(mesh.vertexData().data());
    float worst = 0.0f;
    for (uint32_t i = 0; i < mesh.vertexCount(); ++i)
      worst = std::max(worst, (a[i].position - b[i].position).norm());
    EXPECT_LT(worst, 1e-3f) << "the skin at rest moved a vertex";
  }
  // Standing, in metres: a person is between one and two and a half high.
  const PhAABB bounds = skins.front()->skinnedMesh()->localBounds();
  const float height = bounds.max.y() - bounds.min.y();
  EXPECT_GT(height, 1.0f);
  EXPECT_LT(height, 2.5f);

  // Halfway through the take, the vertices have moved.
  const auto held = container->animations()[0].clip->clip();
  const PhAnimationClip &clip = *held;
  PhAnimationPlayer player;
  player.setClip(clip);
  player.setTime(clip.effectiveDuration() * 0.5);
  player.evaluate(
      [&](const std::string &p) -> PhObject * { return root->findByPath(p); });
  skins.front()->deform();
  const PhAABB moved = skins.front()->skinnedMesh()->localBounds();
  EXPECT_GT((moved.min - bounds.min).norm() + (moved.max - bounds.max).norm(),
            0.01f);
}

TEST(PhSkinnedModel, TheClipsPreviewPlaysItOnTheModel) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";
  Fixture fixture;
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(fixture.path()));
  ASSERT_EQ(container->animations().size(), 1u);

  constexpr int kSize = 64;
  std::shared_ptr<PhImage> start, turned, again;
  {
    // Gone before the engine: its GPU targets belong to the device.
    PhScene3dPreview preview;
    ASSERT_TRUE(
        preview.openAnimation(*container, container->animations()[0].clip));
    EXPECT_NEAR(preview.duration(), 1.0, 1e-6);
    start = preview.render(kSize);
    // Halfway: the clip loops, so its end is its start again.
    preview.setTime(0.5);
    turned = preview.render(kSize);
    preview.setTime(0.0);
    again = preview.render(kSize);
  }
  container.reset();
  PhEngine::instance().finalize();
  if (!start)
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(turned && again);

  // The bent arm is drawn bent, and going back draws the start again.
  const auto differing = [&](const PhImage &a, const PhImage &b) {
    int count = 0;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x)
        if (std::abs(a.getPixel(x, y).a - b.getPixel(x, y).a) > 0.5f)
          ++count;
    return count;
  };
  EXPECT_GT(differing(*start, *turned), 10);
  EXPECT_EQ(differing(*start, *again), 0);
}
