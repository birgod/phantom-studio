#include <kinematics/PhSwing.hpp>

#include <cmath>
#include <vector>

#include <gtest/gtest.h>

// A bone that hangs and swings, one short step after another.
namespace {

using Vec3 = Eigen::Vector3f;

struct Bone {
  PhSwingSettings settings;
  PhSwingEnd end{{0, -0.5f, 0}, Vec3::Zero()};
  Vec3 head = Vec3::Zero(), rests{0, -1, 0}, pull = Vec3::Zero();
  std::vector<PhSwingTouch> touches;

  void go(float seconds) {
    for (float t = 0.0f; t < seconds - 1e-4f; t += kPhSwingStep)
      phSwing(end, head, rests, 0.5f, settings, pull, touches, kPhSwingStep);
  }
};

} // namespace

TEST(PhSwing, StaysWhereItRests) {
  Bone bone;
  bone.go(1.0f);
  EXPECT_LT((bone.end.at - Vec3(0, -0.5f, 0)).norm(), 1e-5f);
}

TEST(PhSwing, SwingsAsOftenAsToldAndComesToRest) {
  Bone bone;
  bone.settings.stiffness = 2.0f;
  bone.settings.damping = 0.05f;
  bone.end.at = Vec3(0.05f, -0.4975f, 0);
  int crossings = 0;
  float last = bone.end.at.x();
  for (int i = 0; i < 480; ++i) {
    bone.go(kPhSwingStep);
    EXPECT_NEAR(bone.end.at.norm(), 0.5f, 1e-4f);
    if (bone.end.at.x() * last < 0.0f)
      ++crossings;
    last = bone.end.at.x();
  }
  // Two a second for four seconds, each through the middle twice.
  EXPECT_NEAR(crossings, 16, 1);

  bone.settings.damping = 1.0f;
  bone.end = {Vec3(0.3f, -0.4f, 0), Vec3::Zero()};
  float least = 1.0f;
  for (int i = 0; i < 240; ++i) {
    bone.go(kPhSwingStep);
    least = std::min(least, bone.end.at.x());
  }
  EXPECT_GT(least, -0.01f) << "it does not swing past";
  EXPECT_LT(bone.end.speed.norm(), 0.01f);
}

TEST(PhSwing, BendsNoFurtherThanTold) {
  Bone bone;
  bone.settings.mostAngle = 30.0f;
  bone.pull = Vec3(500, 0, 0);
  bone.go(1.0f);
  const float angle = std::atan2(bone.end.at.x(), -bone.end.at.y());
  EXPECT_NEAR(angle * 57.2958f, 30.0f, 1.0f);
}

TEST(PhSwing, StaysOutOfWhatItHits) {
  Bone bone;
  bone.settings.radius = 0.05f;
  bone.settings.mostAngle = 180.0f;
  bone.pull = Vec3(30, 0, 0);
  PhSwingShape ball;
  ball.kind = PhSwingShape::Kind::Capsule;
  ball.size = Vec3(0.1f, 0.0f, 0.1f);
  ball.place.translation() = Vec3(0.3f, -0.4f, 0);
  bone.touches = {{&ball, 0.0f}};
  bone.go(1.0f);
  Vec3 out;
  EXPECT_GT(ball.away(bone.end.at, out), 0.045f);
  EXPECT_GT(bone.end.at.x(), 0.05f);
  // One that it was made in does not throw it out.
  ball.place.translation() = Vec3(0, -0.5f, 0);
  bone.touches = {{&ball, -0.15f}};
  bone.pull = Vec3::Zero();
  bone.end = {Vec3(0, -0.5f, 0), Vec3::Zero()};
  bone.go(0.5f);
  EXPECT_LT((bone.end.at - Vec3(0, -0.5f, 0)).norm(), 1e-3f);
}

TEST(PhSwing, ShapesTellHowFarOutsideAPlaceIs) {
  using Kind = PhSwingShape::Kind;
  Vec3 out;
  PhSwingShape shape;
  shape.size = Vec3(0.5f, 1.0f, 0.5f);
  shape.kind = Kind::Plane;
  EXPECT_NEAR(shape.away(Vec3(3, 0.2f, 1), out), 0.2f, 1e-5f);
  EXPECT_NEAR(shape.away(Vec3(3, -0.2f, 1), out), -0.2f, 1e-5f);
  EXPECT_NEAR(out.y(), 1.0f, 1e-5f);
  shape.kind = Kind::Box;
  EXPECT_NEAR(shape.away(Vec3(0.7f, 0, 0), out), 0.2f, 1e-5f);
  EXPECT_NEAR(shape.away(Vec3(0.4f, 0, 0), out), -0.1f, 1e-5f);
  EXPECT_NEAR(out.x(), 1.0f, 1e-5f);
  shape.kind = Kind::Cylinder;
  EXPECT_NEAR(shape.away(Vec3(0, 1.3f, 0), out), 0.3f, 1e-5f);
  EXPECT_NEAR(shape.away(Vec3(0, 0, 0.4f), out), -0.1f, 1e-5f);
  EXPECT_NEAR(out.z(), 1.0f, 1e-5f);
  shape.kind = Kind::Capsule;
  EXPECT_NEAR(shape.away(Vec3(0, 1.7f, 0), out), 0.2f, 1e-5f);
  EXPECT_NEAR(shape.away(Vec3(0.3f, 0.5f, 0), out), -0.2f, 1e-5f);
  shape.kind = Kind::Ellipsoid;
  EXPECT_NEAR(shape.away(Vec3(0, 1.2f, 0), out), 0.2f, 0.02f);
  EXPECT_LT(shape.away(Vec3(0, 0.9f, 0), out), 0.0f);
}
