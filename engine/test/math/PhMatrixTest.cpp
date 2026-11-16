#include <math/PhMatrix.hpp>

#include <sstream>

#include <gtest/gtest.h>

// --- Constructors and Initialization ---

TEST(PhMatrixTest, DefaultConstructorFixed) {
  // A fixed-size square matrix defaults to the multiplicative identity.
  PhMatrix4f m;
  EXPECT_EQ(m.rows(), 4);
  EXPECT_EQ(m.cols(), 4);
  EXPECT_TRUE(m.isIdentity());
}

TEST(PhMatrixTest, DefaultConstructorFixedNonSquare) {
  // Non-square matrices have no multiplicative identity and remain zeroed.
  PhMatrix<float, 2, 3> m;
  EXPECT_EQ(m.rows(), 2);
  EXPECT_EQ(m.cols(), 3);
  EXPECT_TRUE(m.isZero());
}

TEST(PhMatrixTest, DefaultConstructorDynamic) {
  // Dynamic-size default ctor should create a 0x0 matrix.
  PhMatrixXf m;
  EXPECT_EQ(m.rows(), 0);
  EXPECT_EQ(m.cols(), 0);
}

TEST(PhMatrixTest, SizedConstructorDynamic) {
  // Dynamic-size ctor should create a zero matrix of the given size.
  PhMatrixXf m(3, 5);
  EXPECT_EQ(m.rows(), 3);
  EXPECT_EQ(m.cols(), 5);
  EXPECT_TRUE(m.isZero());
}

TEST(PhMatrixTest, InitializerListConstructor) {
  // Initializer list ctor should follow Eigen's default column-major order.
  PhMatrix2f m = {1.f, 2.f, 3.f, 4.f};
  EXPECT_FLOAT_EQ(m(0, 0), 1.f); // col 0
  EXPECT_FLOAT_EQ(m(1, 0), 2.f);
  EXPECT_FLOAT_EQ(m(0, 1), 3.f); // col 1
  EXPECT_FLOAT_EQ(m(1, 1), 4.f);
}

TEST(PhMatrixTest, SetAndFactoryMethods) {
  // Test setIdentity() and the Identity() factory.
  PhMatrix3f m;
  m.setIdentity();
  PhMatrix3f id = PhMatrix3f::Identity();
  EXPECT_EQ(m, id);
  EXPECT_TRUE(m.isIdentity());

  // Test setZero() and the Zero() factory.
  m.setRandom();
  m.setZero();
  EXPECT_EQ(m, PhMatrix3f::Zero());

  // Test setOnes().
  m.setOnes();
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      EXPECT_FLOAT_EQ(m(i, j), 1.f);
    }
  }

  // Test setConstant().
  m.setConstant(5.f);
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      EXPECT_FLOAT_EQ(m(i, j), 5.f);
    }
  }
}

// --- Element Access and Sizing ---

TEST(PhMatrixTest, ElementAccess) {
  PhMatrix3f m = PhMatrix3f::Identity();
  // Read access
  EXPECT_FLOAT_EQ(m(0, 0), 1.f);
  EXPECT_FLOAT_EQ(m(1, 0), 0.f);

  // Write access
  m(1, 2) = 10.f;
  EXPECT_FLOAT_EQ(m(1, 2), 10.f);
}

TEST(PhMatrixTest, VectorAccess) {
  PhMatrix<float, 3, 1> v;
  v(0) = 1.f;
  v(1) = 2.f;
  v[2] = 3.f;
  EXPECT_FLOAT_EQ(v[0], 1.f);
  EXPECT_FLOAT_EQ(v(1), 2.f);
  EXPECT_FLOAT_EQ(v[2], 3.f);
}

TEST(PhMatrixTest, DynamicMatrixResize) {
  PhMatrixXf m;
  EXPECT_EQ(m.size(), 0);

  m.resize(4, 4);
  EXPECT_EQ(m.rows(), 4);
  EXPECT_EQ(m.cols(), 4);
  EXPECT_EQ(m.size(), 16);

  m(0, 0) = 1.f;
  m.conservativeResize(2, 2);
  EXPECT_EQ(m.rows(), 2);
  EXPECT_EQ(m.cols(), 2);
  EXPECT_FLOAT_EQ(m(0, 0), 1.f); // Check that data is preserved.
}

// --- Arithmetic Operators ---

TEST(PhMatrixTest, AdditionAndSubtraction) {
  PhMatrix2f m1 = {1, 2, 3, 4};
  PhMatrix2f m2 = {5, 6, 7, 8};
  PhMatrix2f sum = m1 + m2;
  PhMatrix2f diff = m1 - m2;

  EXPECT_FLOAT_EQ(sum(0, 0), 6.f);
  EXPECT_FLOAT_EQ(sum(1, 1), 12.f);
  EXPECT_FLOAT_EQ(diff(0, 0), -4.f);
  EXPECT_FLOAT_EQ(diff(1, 1), -4.f);
}

TEST(PhMatrixTest, ScalarMultiplicationAndDivision) {
  PhMatrix2f m = {1, 2, 3, 4};
  PhMatrix2f mul = m * 2.f;
  PhMatrix2f div = m / 2.f;
  PhMatrix2f non_member_mul = 2.f * m;

  EXPECT_FLOAT_EQ(mul(0, 1), 6.f);
  EXPECT_FLOAT_EQ(div(0, 1), 1.5f);
  EXPECT_EQ(mul, non_member_mul);
}

TEST(PhMatrixTest, MatrixMultiplication) {
  PhMatrix<float, 2, 3> m1; // 2x3
  m1.toEigen() << 1, 2, 3, 4, 5, 6;
  PhMatrix<float, 3, 2> m2; // 3x2
  m2.toEigen() << 7, 8, 9, 10, 11, 12;

  auto result = m1 * m2; // Should be 2x2
  EXPECT_EQ(result.rows(), 2);
  EXPECT_EQ(result.cols(), 2);

  EXPECT_FLOAT_EQ(result(0, 0), 58);
  EXPECT_FLOAT_EQ(result(0, 1), 64);
  EXPECT_FLOAT_EQ(result(1, 0), 139);
  EXPECT_FLOAT_EQ(result(1, 1), 154);
}

TEST(PhMatrixTest, InPlaceOperators) {
  PhMatrix2f m1 = {1, 2, 3, 4};
  PhMatrix2f m2 = {5, 6, 7, 8};
  m1 += m2;
  EXPECT_FLOAT_EQ(m1(0, 0), 6.f);

  m1 -= m2;
  EXPECT_FLOAT_EQ(m1(0, 0), 1.f);

  m1 *= 3.f;
  EXPECT_FLOAT_EQ(m1(0, 1), 9.f);
}

// --- Linear Algebra Operations ---

TEST(PhMatrixTest, Transpose) {
  PhMatrix2f m = {1, 2, 3, 4};
  auto mt = m.transpose();

  EXPECT_EQ(mt.rows(), 2);
  EXPECT_EQ(mt.cols(), 2);
  EXPECT_FLOAT_EQ(mt(0, 0), m(0, 0));
  EXPECT_FLOAT_EQ(mt(1, 0), m(0, 1)); // (0,1) -> (1,0)
}

TEST(PhMatrixTest, InverseAndDeterminant) {
  PhMatrix2f m = {4, 2, 7, 6};
  EXPECT_FLOAT_EQ(m.determinant(), 10.f);

  PhMatrix2f inv = m.inverse();
  PhMatrix2f identity = PhMatrix2f::Identity();
  PhMatrix2f result = m * inv;

  EXPECT_TRUE(result.isApprox(identity));
}

TEST(PhMatrixTest, VectorNorms) {
  PhMatrix<float, 3, 1> v;
  // Test Eigen's comma initializer syntax.
  v << 3.f, 4.f, 0.f;

  EXPECT_FLOAT_EQ(v.norm(), 5.f);
  EXPECT_FLOAT_EQ(v.squaredNorm(), 25.f);

  PhMatrix<float, 3, 1> v_normalized = v.normalized();
  EXPECT_NEAR(v_normalized.norm(), 1.f, 1e-6);

  v.normalize();
  EXPECT_NEAR(v.norm(), 1.f, 1e-6);
}

TEST(PhMatrixTest, Reductions) {
  PhMatrix2f m = {1, 2, 3, 4};
  EXPECT_FLOAT_EQ(m.sum(), 10.f);
  EXPECT_FLOAT_EQ(m.mean(), 2.5f);
  EXPECT_FLOAT_EQ(m.minCoeff(), 1.f);
  EXPECT_FLOAT_EQ(m.maxCoeff(), 4.f);
}

// --- Comparison Operators ---

TEST(PhMatrixTest, Comparison) {
  PhMatrix2f m1 = {1, 2, 3, 4};
  PhMatrix2f m2 = {1, 2, 3, 4};
  PhMatrix2f m3 = {1, 2, 3, 5};

  EXPECT_TRUE(m1 == m2);
  EXPECT_FALSE(m1 == m3);
  EXPECT_TRUE(m1 != m3);
}

// --- Stream Output ---

TEST(PhMatrixTest, StreamOutput) {
  PhMatrix2f m = {1, 0, 0, 1};
  std::stringstream ss;
  ss << m;
  // Output can vary, so just check for key numbers.
  EXPECT_NE(ss.str().find("1"), std::string::npos);
  EXPECT_NE(ss.str().find("0"), std::string::npos);
}
