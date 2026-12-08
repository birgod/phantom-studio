#include <device/sensor/PhSensor.hpp>
#include <math/PhCameraIntrinsics.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/cv/PhPixelToPlaneNode.hpp>

#include <cmath>
#include <memory>
#include <numbers>

#include <gtest/gtest.h>

// A camera above a table, pixels sent back down onto it. Points on the table
// are projected through the camera by hand and must come back where they were.
namespace {

constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;

std::shared_ptr<PhCameraFrame> frameOf(const PhCameraIntrinsics &k) {
  auto frame = std::make_shared<PhCameraFrame>();
  frame->intrinsics = k;
  return frame;
}

PhCameraIntrinsics webcam() {
  PhCameraIntrinsics k;
  k.width = 640;
  k.height = 480;
  k.fx = 520.0f;
  k.fy = 515.0f;
  k.cx = 330.0f;
  k.cy = 236.0f;
  return k;
}

// Where a scene point shows in a camera at `eye`, turned by `euler` (degrees,
// the panel's order), looking down its +z with y up.
PhVector2f pixelOf(const PhCameraIntrinsics &k, const PhVector3f &eye,
                   const PhVector3f &euler, const PhVector3f &point) {
  const PhQuaternionf turn = PhQuaternionf::fromEulerYXZ(euler * kDegree);
  PhVector3f local = turn.conjugate() * PhVector3f(point - eye);
  return k.project(PhVector3f(local.x(), -local.y(), local.z()));
}

struct Landing {
  bool hit = false;
  PhVector3f point = PhVector3f::Zero();
};

Landing run(PhPixelToPlaneNode &node, const PhCameraIntrinsics &k,
            const PhVector2f &pixel, const PhVector3f &eye,
            const PhVector3f &euler) {
  node.findInput("frame")->setValue(PhVariant(frameOf(k)));
  node.findInput("pixel")->setValue(
      PhVariant(std::make_shared<PhVector2f>(pixel)));
  node.findInput("position")
      ->setValue(PhVariant(std::make_shared<PhVector3f>(eye)));
  node.findInput("rotation")
      ->setValue(PhVariant(std::make_shared<PhVector3f>(euler)));
  node.process();
  Landing result;
  result.hit = node.findOutput("hit")->value().toBool();
  if (const auto p = node.findOutput("point")->value().getAs<PhVector3f>())
    result.point = *p;
  return result;
}

} // namespace

TEST(PhPixelToPlaneNode, APixelLandsWhereThePointOnTheTableWas) {
  PhPixelToPlaneNode node;
  node.setHeight(0.012f); // a ball's middle above the table
  const PhCameraIntrinsics k = webcam();
  // Straight down (x 90) from 25 cm, and leaning forward and turned.
  const PhVector3f eyes[] = {{0.20f, 0.26f, 0.05f}, {0.0f, 0.30f, -0.10f}};
  const PhVector3f turns[] = {{90.0f, 0.0f, 0.0f}, {55.0f, 30.0f, 10.0f}};
  const PhVector3f points[] = {
      {0.20f, 0.012f, 0.05f}, {0.25f, 0.012f, 0.02f}, {0.12f, 0.012f, 0.11f}};
  for (int c = 0; c < 2; ++c)
    for (const PhVector3f &point : points) {
      const PhVector2f pixel = pixelOf(k, eyes[c], turns[c], point);
      const Landing found = run(node, k, pixel, eyes[c], turns[c]);
      ASSERT_TRUE(found.hit) << c;
      EXPECT_NEAR(found.point.x(), point.x(), 1e-4f) << c;
      EXPECT_NEAR(found.point.y(), point.y(), 1e-5f) << c;
      EXPECT_NEAR(found.point.z(), point.z(), 1e-4f) << c;
    }
}

TEST(PhPixelToPlaneNode, ThroughABentLens) {
  PhPixelToPlaneNode node;
  PhCameraIntrinsics k = webcam();
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {-0.3f, 0.1f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  const PhVector3f eye{0.0f, 0.3f, 0.0f}, turn{90.0f, 0.0f, 0.0f};
  const PhVector3f point{0.12f, 0.0f, -0.08f}; // well off the axis
  const Landing found = run(node, k, pixelOf(k, eye, turn, point), eye, turn);
  ASSERT_TRUE(found.hit);
  EXPECT_NEAR(found.point.x(), point.x(), 1e-3f);
  EXPECT_NEAR(found.point.z(), point.z(), 1e-3f);
}

TEST(PhPixelToPlaneNode, MissesAPlaneItLooksAwayFrom) {
  PhPixelToPlaneNode node;
  // Looking level, and up from below it: no point on the table.
  EXPECT_FALSE(run(node, webcam(), {330.0f, 236.0f}, {0.0f, 0.2f, 0.0f},
                   {0.0f, 0.0f, 0.0f})
                   .hit);
  EXPECT_FALSE(run(node, webcam(), {330.0f, 236.0f}, {0.0f, 0.2f, 0.0f},
                   {-60.0f, 0.0f, 0.0f})
                   .hit);
  node.findInput("frame")->setValue(PhVariant());
  node.process();
  EXPECT_FALSE(node.findOutput("hit")->value().toBool());
  EXPECT_FALSE(node.findOutput("error")->value().toString().empty());
}
