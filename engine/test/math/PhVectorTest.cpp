#include "PhVector.hpp"
#include <cmath>
#include <gtest/gtest.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// --- Constructors and Component Access ---

TEST(PhVectorTest, Constructors) {
  // Component-wise constructor
  PhVector3f a(1.f, 2.f, 3.f);
  EXPECT_FLOAT_EQ(a.x(), 1.f);
  EXPECT_FLOAT_EQ(a.y(), 2.f);
  EXPECT_FLOAT_EQ(a.z(), 3.f);

  // Dynamic-size constructor
  PhVectorXf b(5);
  ASSERT_EQ(b.size(), 5);
  EXPECT_TRUE(b.isZero());

  // Default fixed-size constructor
  PhVector2f c;
  EXPECT_TRUE(c.isZero());
}

TEST(PhVectorTest, ComponentAccess) {
  PhVector4f v;
  // Write access
  v.x() = 1.f;
  v.y() = 2.f;
  v.z() = 3.f;
  v.w() = 4.f;

  // Read access
  EXPECT_FLOAT_EQ(v[0], 1.f);
  EXPECT_FLOAT_EQ(v[1], 2.f);
  EXPECT_FLOAT_EQ(v[2], 3.f);
  EXPECT_FLOAT_EQ(v[3], 4.f);
}

// --- Vector Operations ---

TEST(PhVectorTest, DotAndCrossProducts) {
  PhVector3f i = PhVector3f::UnitX();
  PhVector3f j = PhVector3f::UnitY();
  PhVector3f k = PhVector3f::UnitZ();

  // Dot product
  EXPECT_FLOAT_EQ(i.dot(j), 0.f); // Orthogonal
  EXPECT_FLOAT_EQ(i.dot(i), 1.f); // Parallel unit vector

  // Cross product
  PhVector3f cross_result = i.cross(j);
  EXPECT_TRUE(cross_result.isApprox(k));
  EXPECT_TRUE(j.cross(i).isApprox(-k));
}

TEST(PhVectorTest, MagnitudeAndDistance) {
  PhVector3f v(3.f, 4.f, 0.f);
  EXPECT_FLOAT_EQ(v.lengthSquared(), 25.f);
  EXPECT_FLOAT_EQ(v.length(), 5.f);

  PhVector3f v_normalized = v.normalized();
  EXPECT_NEAR(v_normalized.length(), 1.f, 1e-6);

  PhVector3f p1(1.f, 2.f, 3.f);
  PhVector3f p2(4.f, 6.f, 3.f); // Distance is 5
  EXPECT_FLOAT_EQ(p1.distance(p2), 5.f);
  EXPECT_FLOAT_EQ(p1.distanceSquared(p2), 25.f);
}

TEST(PhVectorTest, AngleOperations) {
  PhVector2f a(1.f, 0.f);
  PhVector2f b(0.f, 1.f);
  PhVector2f c(-1.f, 0.f);

  EXPECT_NEAR(a.angle(b), M_PI / 2.0, 1e-6);
  EXPECT_NEAR(a.angle(c), M_PI, 1e-6);
  EXPECT_NEAR(a.angle(a), 0.0, 1e-6);

  EXPECT_TRUE(a.isOrthogonal(b));
  EXPECT_FALSE(a.isParallel(b));
  EXPECT_TRUE(a.isParallel(c));
}

TEST(PhVectorTest, ProjectionAndReflection) {
  PhVector2f v(3.f, 5.f);
  PhVector2f onto(1.f, 0.f); // X-axis

  // Projection
  PhVector2f proj = v.project(onto);
  EXPECT_TRUE(proj.isApprox(PhVector2f(3.f, 0.f)));

  // Reflection
  PhVector2f to_reflect(1.f, -1.f);
  PhVector2f normal(0.f, 1.f);
  PhVector2f reflected = to_reflect.reflect(normal);
  EXPECT_TRUE(reflected.isApprox(PhVector2f(1.f, 1.f)));
}

// --- Interpolation ---

TEST(PhVectorTest, Interpolation) {
  PhVector3f start = PhVector3f::UnitX(); // (1, 0, 0)
  PhVector3f end = PhVector3f::UnitY();   // (0, 1, 0)

  // Lerp
  PhVector3f midpoint = start.lerp(end, 0.5f);
  EXPECT_TRUE(midpoint.isApprox(PhVector3f(0.5f, 0.5f, 0.f)));
  EXPECT_TRUE(start.lerp(end, 0.f).isApprox(start));
  EXPECT_TRUE(start.lerp(end, 1.f).isApprox(end));

  // Slerp
  PhVector3f slerp_mid = start.slerp(end, 0.5f);
  EXPECT_NEAR(slerp_mid.length(), 1.f, 1e-6); // Length should be preserved
  EXPECT_FLOAT_EQ(slerp_mid.x(), std::sqrt(0.5f));
  EXPECT_FLOAT_EQ(slerp_mid.y(), std::sqrt(0.5f));
}

// --- 2D-Specific Operations ---

TEST(PhVectorTest, TwoDimensionalOps) {
  PhVector2f i(1.f, 0.f);
  PhVector2f j(0.f, 1.f);

  // 2D cross product (scalar)
  EXPECT_FLOAT_EQ(i.cross2D(j), 1.f);
  EXPECT_FLOAT_EQ(j.cross2D(i), -1.f);

  // Perpendicular
  EXPECT_TRUE(i.perpendicular().isApprox(j));

  // Angle from axes
  EXPECT_NEAR(PhVector2f(1.f, 1.f).angle2D(), M_PI / 4.0, 1e-6);

  // Vector from angle
  PhVector2f from_angle = PhVector2f::fromAngle(M_PI / 2.0);
  EXPECT_TRUE(from_angle.isApprox(j));
}

// --- Static Factories ---

TEST(PhVectorTest, StaticFactories) {
  PhVector3f x = PhVector3f::UnitX();
  PhVector3f y = PhVector3f::UnitY();
  PhVector3f z = PhVector3f::UnitZ();

  EXPECT_TRUE(x.isApprox(PhVector3f(1, 0, 0)));
  EXPECT_TRUE(y.isApprox(PhVector3f(0, 1, 0)));
  EXPECT_TRUE(z.isApprox(PhVector3f(0, 0, 1)));

  PhVector4f w = PhVector4f::UnitW();
  EXPECT_TRUE(w.isApprox(PhVector4f(0, 0, 0, 1)));
}

// --- Inherited Operator Functionality ---

TEST(PhVectorTest, InheritedOperators) {
  PhVector3f a(1, 2, 3);
  PhVector3f b(4, 5, 6);

  // Test inherited operator+
  PhVector3f sum = a + b;
  EXPECT_TRUE(sum.isApprox(PhVector3f(5, 7, 9)));

  // Test inherited operator* (scalar)
  PhVector3f scaled = a * 2.f;
  EXPECT_TRUE(scaled.isApprox(PhVector3f(2, 4, 6)));
}
