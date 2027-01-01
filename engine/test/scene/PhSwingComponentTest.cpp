#include <core/PhPrimitiveMesh3d.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhSwingComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>

#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

// The bones that hang on a model swing as it moves.
namespace {

using Vec3 = Eigen::Vector3f;

// A body, 0.3 m wide, and a tail of four out from the back of it.
struct Animal {
  PhScene3d scene;
  PhNode3d *root = scene.rootNode()->createChild("Animal");
  PhNode3d *body = root->createChild("Body");
  std::vector<PhNode3d *> tail;
  std::shared_ptr<PhSwingComponent3d> swing =
      std::make_shared<PhSwingComponent3d>();

  explicit Animal(const std::string &name = "Tail") {
    body->transform().setPosition({0, 1, 0});
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(0.3f, 0.3f, 0.3f))));
    body->addComponent(mesh);
    PhNode3d *at = body;
    for (int i = 0; i < 4; ++i) {
      at = at->createChild(name + std::to_string(i));
      at->transform().setPosition({0, 0, i == 0 ? 0.2f : 0.15f});
      tail.push_back(at);
    }
    swing->setForceMask(0);
    swing->setKeepsOffBody(false);
    root->addComponent(swing);
  }
  void go(double seconds) {
    for (double t = 0.0; t < seconds - 1e-6; t += 1.0 / 60.0) {
      scene.advanceContent(0.0);
      swing->sway(1.0 / 60.0);
    }
  }
  Vec3 tip() const {
    return tail.back()->worldMatrix().toEigen().topRightCorner<3, 1>();
  }
  // How far the last bone points from how it was made, in degrees.
  float turned() const {
    const Eigen::Matrix3f turn =
        tail.back()->worldMatrix().toEigen().topLeftCorner<3, 3>();
    return Eigen::AngleAxisf(turn).angle() * 180.0f / std::numbers::pi_v<float>;
  }
};

} // namespace

TEST(PhSwingComponent, FindsATailAndLeavesItAsMade) {
  Animal animal;
  animal.go(1.0);
  EXPECT_EQ(animal.swing->boneCount(), 4);
  EXPECT_LT(animal.turned(), 0.1f) << animal.swing->status().message;
  EXPECT_LT((animal.tip() - Vec3(0, 1, 0.65f)).norm(), 1e-3f);
  EXPECT_FALSE(animal.swing->hasLiveContent());
}

TEST(PhSwingComponent, StaysBehindAndComesAfter) {
  Animal animal;
  animal.go(0.1);
  float most = 0.0f;
  for (int i = 0; i < 30; ++i) {
    animal.root->transform().setPosition(
        {static_cast<float>(i) * 0.05f, 0, 0}); // 3 m/s
    animal.go(1.0 / 60.0);
    most = std::max(most,
                    animal.root->transform().position().x() - animal.tip().x());
  }
  EXPECT_GT(most, 0.1f);
  EXPECT_TRUE(animal.swing->hasLiveContent());
  for (int i = 0; i < 4; ++i)
    EXPECT_NEAR(animal.tail[i]->transform().position().z(), i ? 0.15f : 0.2f,
                1e-5f)
        << "it does not stretch";
  animal.go(6.0);
  EXPECT_LT(animal.turned(), 1.0f);

  // Put elsewhere, it is there, and has not come all the way.
  animal.root->transform().setPosition({100, 0, 0});
  animal.go(1.0 / 60.0);
  EXPECT_LT(animal.turned(), 2.0f);
}

// A long row does not whip itself up: its last bone swings no further than a
// few of them together, and comes to rest.
TEST(PhSwingComponent, ALongOneComesToRest) {
  Animal animal;
  PhNode3d *at = animal.tail.back();
  for (int i = 4; i < 14; ++i) {
    at = at->createChild("Tail" + std::to_string(i));
    at->transform().setPosition({0, 0, 0.1f});
    animal.tail.push_back(at);
  }
  animal.swing->setStiffness(1.0f);
  animal.swing->setDamping(0.1f);
  animal.go(0.1);
  ASSERT_EQ(animal.swing->boneCount(), 14);
  for (int i = 0; i < 120; ++i) {
    animal.root->transform().setPosition(
        {0.15f * std::sin(static_cast<float>(i) * 0.1f), 0, 0});
    animal.go(1.0 / 60.0);
    EXPECT_GT(animal.tip().z(), 0.5f) << "it does not fold up";
  }
  animal.go(8.0);
  EXPECT_LT(animal.turned(), 3.0f);
}

TEST(PhSwingComponent, WithoutLagTheWayOfTheNodeDoesNotCount) {
  Animal animal;
  animal.swing->setLag(0.0f);
  animal.go(0.1);
  for (int i = 0; i < 30; ++i) {
    animal.root->transform().setPosition({static_cast<float>(i) * 0.05f, 0, 0});
    animal.go(1.0 / 60.0);
    EXPECT_LT(animal.turned(), 0.1f);
  }
}

TEST(PhSwingComponent, HangsWhenTheFigureLeansOver) {
  Animal animal;
  animal.swing->setStiffness(0.5f);
  animal.swing->setMostAngle(180.0f);
  // On its side: what was across is now down, and the tail's way is as it was.
  animal.root->transform().setRotation(PhQuaternionf(Eigen::Quaternionf(
      Eigen::AngleAxisf(std::numbers::pi_v<float> / 2, Vec3::UnitX()))));
  animal.go(6.0);
  // Its tail would point down; that is where it hangs, too.
  EXPECT_GT(Vec3(0, -1, 0).dot(
                (animal.tip() -
                 animal.body->worldMatrix().toEigen().topRightCorner<3, 1>())
                    .normalized()),
            0.7f);
  animal.root->transform().setRotation(PhQuaternionf(Eigen::Quaternionf(
      Eigen::AngleAxisf(-std::numbers::pi_v<float> / 2, Vec3::UnitX()))));
  animal.go(6.0);
  // Up it is pulled back by gravity, off the way it was made.
  EXPECT_GT(animal.turned(), 20.0f);
  animal.swing->setGravity(0.0f);
  animal.go(20.0);
  EXPECT_LT((animal.tip() - Vec3(0, 0.65f, -1)).norm(), 0.05f);
}

TEST(PhSwingComponent, IsNeverSavedAndGoesWithIt) {
  Animal animal;
  const PhArchive before = PhScene3dArchive::saveNode(*animal.body);
  animal.go(0.1);
  for (int i = 0; i < 20; ++i) {
    animal.root->transform().setPosition({static_cast<float>(i) * 0.05f, 0, 0});
    animal.go(1.0 / 60.0);
  }
  ASSERT_GT(animal.turned(), 5.0f);
  const auto saved = PhScene3dArchive::instantiateNode(
      PhScene3dArchive::saveNode(*animal.body));
  const PhNode3d *first = saved->getChild(0);
  ASSERT_TRUE(first);
  EXPECT_LT(first->transform().rotation().toEigen().angularDistance(
                Eigen::Quaternionf::Identity()),
            1e-4f);
  animal.swing->setEnabled(false);
  EXPECT_LT(animal.turned(), 0.01f);
}

TEST(PhSwingComponent, TakesTheBonesThatAreNamed) {
  Animal animal("Rope");
  animal.go(0.1);
  EXPECT_EQ(animal.swing->boneCount(), 0);
  EXPECT_EQ(animal.swing->status().severity, PhSeverity::Info);
  animal.swing->setBones("nothing, rope2*");
  animal.go(0.1);
  EXPECT_EQ(animal.swing->boneCount(), 2) << "it, and what is under it";
  animal.swing->setBones("ROPE*");
  animal.go(0.1);
  EXPECT_EQ(animal.swing->boneCount(), 4);
  animal.swing->setBones("Foot");
  animal.go(0.1);
  EXPECT_EQ(animal.swing->status().severity, PhSeverity::Warning);
}

TEST(PhSwingComponent, StaysOffCollidersAndTheBody) {
  Animal animal;
  animal.swing->setStiffness(0.0f);
  animal.swing->setMostAngle(180.0f);
  // Turned up so that it falls, onto a ball.
  PhNode3d *ball = animal.scene.rootNode()->createChild("Ball");
  ball->transform().setPosition({0, 0.75f, 0.55f});
  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setShapeType(PhCollisionShapeType::Sphere);
  shape->setRadius(0.15f);
  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setShape(PhRef<PhCollisionShapeResource>(shape));
  ball->addComponent(collider);
  const auto fall = [&](uint32_t mask) {
    animal.swing->setCollisionMask(mask);
    animal.root->transform().setRotation(PhQuaternionf(
        Eigen::Quaternionf(Eigen::AngleAxisf(0.0f, Vec3::UnitX()))));
    animal.swing->reset();
    animal.go(0.1);
    // Something pulls it down: the body turns under it.
    animal.body->transform().setRotation(PhQuaternionf(
        Eigen::Quaternionf(Eigen::AngleAxisf(0.9f, Vec3::UnitX()))));
    animal.go(3.0);
    float near = 1.0f;
    for (const PhNode3d *bone : animal.tail)
      near = std::min(
          near, (Vec3(bone->worldMatrix().toEigen().topRightCorner<3, 1>()) -
                 Vec3(0, 0.75f, 0.55f))
                    .norm());
    animal.body->transform().setRotation(PhQuaternionf());
    return near;
  };
  const float through = fall(0);
  const float off = fall(1);
  EXPECT_GT(off, 0.14f);
  EXPECT_LT(through, off);
}
