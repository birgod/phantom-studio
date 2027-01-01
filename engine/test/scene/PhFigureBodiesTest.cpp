#include <resource/3d/PhSkin3dResource.hpp>
#include <scene/3d/PhHumanoid3d.hpp>
#include <scene/3d/components/PhSkinComponent3d.hpp>
#include "PhRagdollStage.hpp"

#include <numbers>
#include <set>

// The capsules that a figure is made of to fall, from what its meshes are like.
namespace {

using namespace PhRagdollStage;

const PhFigureBody3d *bodyOf(const PhFigureBodies3d &figure,
                             const PhNode3d *node) {
  for (const PhFigureBody3d &body : figure.bodies)
    if (body.node == node)
      return &body;
  return nullptr;
}

// A bar of `size` round `middle`, in the space of `mesh`, all of it of joint 0.
std::shared_ptr<PhMesh3d> bar(const Vec3 &size, const Vec3 &middle) {
  const auto box =
      PhPrimitiveMesh3d::makeBoxGeometry(size.x(), size.y(), size.z());
  std::vector<PhMesh3d::Vertex> vertices(box->vertices().begin(),
                                         box->vertices().end());
  for (PhMesh3d::Vertex &vertex : vertices)
    vertex.position = vertex.position + PhVector3f(middle);
  auto mesh = std::make_shared<PhMesh3d>(*box);
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  return mesh;
}

// A bar round `middle` in the space of `bone`, which a skin has follow it.
void dress(PhNode3d *root, PhNode3d *bone, const Vec3 &size,
           const Vec3 &middle) {
  auto geometry = bar(size, middle);
  geometry->setInfluences(
      std::vector<PhMesh3d::Influence>(geometry->vertexCount()));
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(
      PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(geometry)));
  std::string path = bone->name();
  for (const PhNode3d *at = bone->parent(); at != root; at = at->parent())
    path = at->name() + "/" + path;
  auto joints = std::make_shared<PhSkin3dResource>();
  joints->setJoints({{path, PhMatrix4f::Identity()}});
  auto skin = std::make_shared<PhSkinComponent3d>();
  skin->setSkin(PhRef<PhSkin3dResource>(joints));
  skin->setSkeleton(PhRef<PhNode3d>(root));
  PhNode3d *flesh = root->createChild(bone->name() + " flesh");
  flesh->addComponent(mesh);
  flesh->addComponent(skin);
}

} // namespace

TEST(PhFigureBodies, APersonIsThePartsItBendsAt) {
  PhScene3d scene;
  Person person(scene, {2, 0, 1});
  PhHumanoidMap3d map;
  const PhFigureBodies3d figure = phFigureBodiesOf(*person.root, map);
  ASSERT_TRUE(figure.isHuman());
  EXPECT_LT((figure.up.toEigen() - Vec3(0, 1, 0)).norm(), 0.05f);
  EXPECT_LT((figure.forward.toEigen() - Vec3(0, 0, -1)).norm(), 0.1f);
  EXPECT_EQ(std::ranges::count_if(
                figure.bodies,
                [](const PhFigureBody3d &body) { return body.parent < 0; }),
            1);
  for (size_t i = 0; i < figure.bodies.size(); ++i)
    EXPECT_LT(figure.bodies[i].parent, static_cast<int>(i));

  const auto *thigh = bodyOf(figure, person.bones["LeftUpperLeg"]);
  ASSERT_TRUE(thigh);
  EXPECT_NEAR(std::abs(thigh->along.y()), 1.0f, 0.02f);
  EXPECT_NEAR(thigh->radius, 0.07f, 0.03f);
  EXPECT_NEAR(thigh->half + thigh->radius, 0.21f, 0.05f);
  EXPECT_NEAR(thigh->center.y(), -0.21f, 0.05f);
  // A head goes with its neck.
  const auto *head = bodyOf(figure, person.bones["Neck"]);
  ASSERT_TRUE(head);
  EXPECT_NEAR(head->radius, 0.09f, 0.04f);
}

// An armature that is a hundredth as large, as FBX has them: in metres it is
// the same.
TEST(PhFigureBodies, AreInMetresWhateverTheArmatureIsScaledBy) {
  PhScene3d scene;
  Person person(scene);
  PhHumanoidMap3d map;
  const float before = phFigureBodiesOf(*person.root, map).volume();
  PhNode3d *hips = person.bones["Hips"];
  hips->transform().setPosition({0, 95, 0});
  const auto enlarge = [](const auto &self, PhNode3d &node) -> void {
    for (PhNode3d *child : node.children()) {
      if (child->getComponent<PhMeshComponent3d>())
        child->transform().setScale({100, 100, 100});
      child->transform().setPosition(
          PhVector3f(child->transform().position() * 100.0f));
      self(self, *child);
    }
  };
  enlarge(enlarge, *hips);
  person.root->transform().setScale({0.01f, 0.01f, 0.01f});
  PhHumanoidMap3d other;
  const PhFigureBodies3d figure = phFigureBodiesOf(*person.root, other);
  EXPECT_NEAR(figure.volume(), before, before * 0.02f);
}

TEST(PhFigureBodies, HairIsNoPartOfAPerson) {
  PhScene3d scene;
  Person person(scene);
  PhHumanoidMap3d map;
  const size_t before = phFigureBodiesOf(*person.root, map).bodies.size();
  // Down her back, bent by bones of its own.
  PhNode3d *at = person.bones["Head"];
  for (int i = 0; i < 4; ++i) {
    at = at->createChild("Hair" + std::to_string(i));
    at->transform().setPosition({0, i ? -0.1f : 0.1f, i ? 0.0f : 0.1f});
    dress(person.root, at, {0.1f, 0.1f, 0.03f}, {0, -0.05f, 0});
  }
  PhHumanoidMap3d other;
  const PhFigureBodies3d figure = phFigureBodiesOf(*person.root, other);
  EXPECT_EQ(figure.bodies.size(), before);
  const auto *head = bodyOf(figure, person.bones["Neck"]);
  ASSERT_TRUE(head);
  EXPECT_LT(head->half + head->radius, 0.2f) << "nor is its head as long";
}

// The bones of an animal are called as a person's are, and bend as its own do.
TEST(PhFigureBodies, WhatGoesOnFourLegsIsNoPerson) {
  for (const bool hasLegs : {true, false}) {
    PhScene3d scene;
    Person person(scene);
    person.bones["Spine"]->transform().setRotation(
        PhQuaternionf(Eigen::Quaternionf(
            Eigen::AngleAxisf(-std::numbers::pi_v<float> / 2, Vec3::UnitX()))));
    if (!hasLegs)
      for (const char *side : {"Left", "Right"})
        for (const char *part : {"UpperLeg", "LowerLeg", "Foot"})
          person.bones[std::string(side) + part]->setName(std::string(part) +
                                                          "Thing");
    PhHumanoidMap3d map;
    const PhFigureBodies3d figure = phFigureBodiesOf(*person.root, map);
    EXPECT_FALSE(figure.isHuman());
    EXPECT_GT(figure.bodies.size(), 8u);
  }
}

// What is no person is its bones, by what its skin has of each.
TEST(PhFigureBodies, AWormIsItsBones) {
  PhScene3d scene;
  PhNode3d *root = scene.createNode("Worm");
  PhNode3d *at = root;
  std::set<const PhNode3d *> bones;
  for (int i = 0; i < 5; ++i) {
    at = at->createChild("Ring" + std::to_string(i));
    at->transform().setPosition({0, i ? 0.0f : 0.1f, i ? 0.3f : 0.0f});
    bones.insert(at);
    dress(root, at, {0.2f, 0.2f, 0.3f}, {0, 0, 0.15f});
  }
  PhHumanoidMap3d map;
  const PhFigureBodies3d figure = phFigureBodiesOf(*root, map);
  EXPECT_FALSE(figure.isHuman());
  ASSERT_EQ(figure.bodies.size(), 5u);
  for (const PhFigureBody3d &body : figure.bodies) {
    EXPECT_TRUE(bones.contains(body.node));
    EXPECT_NEAR(std::abs(body.along.z()), 1.0f, 0.05f);
    EXPECT_NEAR(body.center.z(), 0.15f, 0.03f);
    EXPECT_NEAR(body.radius, 0.12f, 0.03f) << "a bar's side to its edge";
  }
}

TEST(PhFigureBodies, CapsulesKnowHowFarApartTheyAre) {
  const PhVector3f a0(0, 0, 0), a1(0, 1, 0);
  EXPECT_NEAR(phCapsuleGap(a0, a1, 0.1f, {1, 0.5f, -1}, {1, 0.5f, 1}, 0.2f),
              0.7f, 1e-5f);
  EXPECT_NEAR(phCapsuleGap(a0, a1, 0.1f, {0, 1.5f, 0}, {0, 2, 0}, 0.1f), 0.3f,
              1e-5f);
  EXPECT_LT(phCapsuleGap(a0, a1, 0.1f, {-1, 0.5f, 0}, {1, 0.5f, 0}, 0.1f),
            0.0f);
}
