#include "PhQuaternion.hpp"
#include "PhVector.hpp"
#include <cmath>
#include <gtest/gtest.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Helper function for floating point comparison
constexpr float deg2rad(float degrees) { return degrees * M_PI / 180.0f; }

// --- Constructors and Factories ---

TEST(PhQuaternionTest, DefaultConstructorIsIdentity) {
  PhQuaternionf q;
  EXPECT_FLOAT_EQ(q.w(), 1.f);
  EXPECT_FLOAT_EQ(q.x(), 0.f);
  EXPECT_FLOAT_EQ(q.y(), 0.f);
  EXPECT_FLOAT_EQ(q.z(), 0.f);
  EXPECT_TRUE(q.isIdentity());
}

TEST(PhQuaternionTest, AxisAngleConstructor) {
  // 90 degrees around Y axis
  PhQuaternionf q(PhVector3f::UnitY(), deg2rad(90.0f));
  EXPECT_NEAR(q.w(), std::sqrt(0.5f), 1e-6);
  EXPECT_NEAR(q.y(), std::sqrt(0.5f), 1e-6);
  EXPECT_NEAR(q.x(), 0.f, 1e-6);
  EXPECT_NEAR(q.z(), 0.f, 1e-6);
}

TEST(PhQuaternionTest, FromEulerConstructor) {
  // 90 degrees yaw
  PhQuaternionf q = PhQuaternionf::fromEuler(0, 0, deg2rad(90.0f));
  PhVector3f v = {1.f, 0.f, 0.f};
  PhVector3f rotated = q.rotate(v);
  EXPECT_TRUE(rotated.isApprox({0.f, 1.f, 0.f}, 1e-6));
}

TEST(PhQuaternionTest, FromTwoVectors) {
  PhVector3f from = PhVector3f::UnitX();
  PhVector3f to = PhVector3f::UnitY();
  PhQuaternionf q = PhQuaternionf::fromTwoVectors(from, to);
  PhVector3f rotated = q.rotate(from);
  EXPECT_TRUE(rotated.isApprox(to, 1e-6));
}

TEST(PhQuaternionTest, LookAt) {
  PhVector3f forward_dir = {0, 0, -1};
  PhVector3f eye_forward = {0, 0, 1}; // Standard "forward" for an observer
  PhQuaternionf look = PhQuaternionf::lookAt(forward_dir);
  PhVector3f result = look.rotate(eye_forward);
  EXPECT_TRUE(result.isApprox(forward_dir, 1e-6));
}

// --- Conversions ---

TEST(PhQuaternionTest, ToRotationMatrix) {
  PhVector3f axis = PhVector3f::UnitZ();
  PhQuaternionf q(axis, deg2rad(90.0f));
  PhMatrix3f rot_mat = q.toRotationMatrix();
  PhVector3f v = {1.f, 0.f, 0.f};
  PhVector3f rotated = PhVector3f(rot_mat.toEigen() * v.toEigen());
  EXPECT_TRUE(rotated.isApprox({0.f, 1.f, 0.f}, 1e-6));
}

TEST(PhQuaternionTest, ToAxisAngle) {
  PhVector3f axis = PhVector3f(1.f, 2.f, 3.f).normalized();
  float angle = deg2rad(45.0f);
  PhQuaternionf q(axis, angle);

  auto [result_axis, result_angle] = q.toAxisAngle();
  EXPECT_TRUE(result_axis.isApprox(axis));
  EXPECT_NEAR(result_angle, angle, 1e-6);
}

// --- Operations ---

TEST(PhQuaternionTest, InverseAndConjugate) {
  PhQuaternionf q(PhVector3f::UnitY(), deg2rad(90.0f));
  PhQuaternionf inv = q.inverse();
  PhQuaternionf conj = q.conjugate();

  // For unit quaternions, inverse equals conjugate
  EXPECT_TRUE(inv.isApprox(conj));

  PhQuaternionf identity = q * inv;
  EXPECT_TRUE(identity.isIdentity());
}

TEST(PhQuaternionTest, Normalize) {
  PhQuaternionf q(2.f, 3.f, 4.f, 5.f);
  q.normalize();
  EXPECT_NEAR(q.norm(), 1.f, 1e-6);
}

// --- Rotation ---

TEST(PhQuaternionTest, VectorRotation) {
  // 90 degrees around Y axis
  PhQuaternionf rot_y_90(PhVector3f::UnitY(), deg2rad(90.0f));
  PhVector3f v = {1.f, 0.f, 0.f};
  PhVector3f rotated_v = rot_y_90 * v;
  PhVector3f expected_v = {0.f, 0.f, -1.f}; // Rotates X to -Z
  EXPECT_TRUE(rotated_v.isApprox(expected_v, 1e-6));
}

TEST(PhQuaternionTest, Multiplication) {
  // 90 deg around Y then 90 deg around Z
  PhQuaternionf rot_y(PhVector3f::UnitY(), deg2rad(90.0f));
  PhQuaternionf rot_z(PhVector3f::UnitZ(), deg2rad(90.0f));
  PhQuaternionf combined = rot_z * rot_y;

  PhVector3f v = {1.f, 0.f, 0.f};
  PhVector3f rotated = combined * v;

  // Y rotation: (1,0,0) -> (0,0,-1)
  // Z rotation: (0,0,-1) -> (0,0,-1) (no change)
  // Hmm, order matters. Let's check Eigen's convention.
  // Eigen applies rotations right to left. So rot_z * rot_y means apply rot_y
  // first.
  EXPECT_TRUE(rotated.isApprox({0.f, 0.f, -1.f}, 1e-6));
}

// --- Interpolation ---

TEST(PhQuaternionTest, Slerp) {
  PhQuaternionf start = PhQuaternionf::Identity();
  PhQuaternionf end(PhVector3f::UnitZ(), deg2rad(90.0f));

  PhQuaternionf half = start.slerp(end, 0.5f);
  PhQuaternionf expected_half(PhVector3f::UnitZ(), deg2rad(45.0f));

  EXPECT_TRUE(half.isApprox(expected_half, 1e-6));
  EXPECT_TRUE(start.slerp(end, 0.f).isApprox(start));
  EXPECT_TRUE(start.slerp(end, 1.f).isApprox(end));
}

// --- Comparison ---

TEST(PhQuaternionTest, IsApproxEquivalentRotation) {
  // q and -q represent the same rotation
  PhQuaternionf q1(0.5f, 0.5f, 0.5f, 0.5f);
  PhQuaternionf q2(-0.5f, -0.5f, -0.5f, -0.5f);
  EXPECT_TRUE(q1.isApprox(q2));

  // But they are not equal component-wise
  EXPECT_FALSE(q1 == q2);
}
