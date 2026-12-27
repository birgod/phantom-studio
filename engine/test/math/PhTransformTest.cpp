#include <math/PhMath.hpp>
#include <math/PhTransform.hpp>

#include <gtest/gtest.h>

// --- Constructors and Defaults ---

TEST(PhTransformTest, DefaultConstructorIsIdentity) {
  PhTransformf t;
  EXPECT_TRUE(t.position().isZero());
  EXPECT_TRUE(t.rotation().isIdentity());
  EXPECT_TRUE(t.scale().isApprox(PhVector3f::Ones()));
  EXPECT_TRUE(t.toMatrix().isApprox(PhMatrix4f::Identity()));
}

// --- Component Modification and Matrix Dirty Flag ---

TEST(PhTransformTest, SettersUpdateMatrix) {
  PhTransformf t;
  t.setPosition({1, 2, 3});
  t.setRotation(PhQuaternionf({0, 1, 0}, PH_HALF_PI_F)); // 90 deg yaw
  t.setScale(2.0f);

  EXPECT_FALSE(t.toMatrix().isApprox(PhMatrix4f::Identity()));

  // Check if position is correctly applied in the matrix
  EXPECT_FLOAT_EQ(t.toMatrix()(0, 3), 1.f);
  EXPECT_FLOAT_EQ(t.toMatrix()(1, 3), 2.f);
  EXPECT_FLOAT_EQ(t.toMatrix()(2, 3), 3.f);
}

// --- Matrix Conversion and Decomposition ---

TEST(PhTransformTest, MatrixDecomposition) {
  PhVector3f pos = {10, 20, 30};
  PhQuaternionf rot(PhVector3f::UnitY(), PH_PI_F / 3.0f); // 60 degrees
  PhVector3f scale = {1, 2, 3};

  PhTransformf original(pos, rot, scale);
  PhMatrix4f matrix = original.toMatrix();

  // Decompose the matrix back into a new transform
  PhTransformf decomposed(matrix);

  // Check if the decomposed components are close to the original
  EXPECT_TRUE(decomposed.position().isApprox(original.position(), 1e-5f));
  EXPECT_TRUE(decomposed.rotation().isApprox(original.rotation(), 1e-5f));
  EXPECT_TRUE(decomposed.scale().isApprox(original.scale(), 1e-5f));
}

// --- Transform Operations ---

TEST(PhTransformTest, Translate) {
  PhTransformf t;
  t.translate({10, -5, 2});
  EXPECT_TRUE(t.position().isApprox({10, -5, 2}));
}

TEST(PhTransformTest, TranslateLocal) {
  PhTransformf t;
  // Rotate 90 degrees around Y, so local Z becomes world +X
  t.setRotation(PhQuaternionf(PhVector3f::UnitY(), PH_HALF_PI_F));
  t.translateLocal({0, 0, 10}); // Move 10 units in local forward (+Z)

  // The new position should be on the world +X axis.
  EXPECT_TRUE(t.position().isApprox({10, 0, 0}, 1e-6f));
}

TEST(PhTransformTest, RotateAround) {
  PhTransformf t;
  t.setPosition({5, 0, 0}); // Start at (5,0,0)

  PhVector3f point = PhVector3f::Zero(); // Rotate around origin
  PhVector3f axis = PhVector3f::UnitZ(); // Around Z-axis
  float angle = PH_HALF_PI_F;            // 90 degrees

  t.rotateAround(point, axis, angle);

  // New position should be (0, 5, 0)
  EXPECT_TRUE(t.position().isApprox({0, 5, 0}, 1e-6f));

  // Rotation should also be updated by the rotation
  PhQuaternionf expectedRot(axis, angle);
  EXPECT_TRUE(t.rotation().isApprox(expectedRot));
}

// --- Direction Vectors and LookAt ---

TEST(PhTransformTest, DirectionVectors) {
  PhTransformf t;
  // Rotate 90 degrees around Y (yaw)
  t.setRotation(PhQuaternionf(PhVector3f::UnitY(), PH_HALF_PI_F));

  // Default forward (+Z) should now point along world's +X axis.
  EXPECT_TRUE(t.forward().isApprox({1, 0, 0}, 1e-6f));

  // Default right (+X) should now point along world's -Z axis.
  EXPECT_TRUE(t.right().isApprox({0, 0, -1}, 1e-6f));

  // Up should be unchanged.
  EXPECT_TRUE(t.up().isApprox({0, 1, 0}, 1e-6f));
}

TEST(PhTransformTest, LookAt) {
  PhTransformf t;
  t.setPosition({0, 0, 0});
  t.lookAt({0, 0, 10}); // Look at a point on the +Z axis

  // Forward vector should now be (0, 0, 1)
  EXPECT_TRUE(t.forward().isApprox({0, 0, 1}, 1e-6f));
}

// --- Hierarchy ---

TEST(PhTransformTest, Hierarchy) {
  PhTransformf parent;
  parent.setPosition({10, 0, 0});
  parent.setRotation(PhQuaternionf(PhVector3f::UnitZ(), PH_HALF_PI_F));

  PhTransformf child;
  child.setPosition({0, 5, 0}); // Local position
  child.setParent(&parent);

  // Child's world position should be parent's pos + parent's rot * child's
  // local pos (10,0,0) + 90degZ * (0,5,0) = (10,0,0) + (-5,0,0) = (5,0,0)
  PhVector3f expectedWorldPos = {5, 0, 0};
  EXPECT_TRUE(child.worldPosition().isApprox(expectedWorldPos, 1e-6f));

  // Test world matrix
  PhMatrix4f pMat = parent.worldMatrix();
  PhMatrix4f cMat = child.toMatrix();
  PhMatrix4f expectedWorldMat = pMat * cMat;
  EXPECT_TRUE(child.worldMatrix().isApprox(expectedWorldMat));
}

TEST(PhTransformTest, WorldMatrixFollowsWhateverIsAboveIt) {
  PhTransformf top;
  PhTransformf middle;
  PhTransformf bottom;
  middle.setParent(&top);
  bottom.setParent(&middle);
  bottom.setPosition({1, 0, 0});
  EXPECT_FLOAT_EQ(bottom.worldMatrix()(0, 3), 1.0f);

  // Asked in between and not, so that some of them know theirs and some do not.
  top.setPosition({10, 0, 0});
  EXPECT_FLOAT_EQ(bottom.worldMatrix()(0, 3), 11.0f);
  middle.setPosition({100, 0, 0});
  top.setPosition({20, 0, 0});
  EXPECT_FLOAT_EQ(middle.worldMatrix()(0, 3), 120.0f);
  EXPECT_FLOAT_EQ(bottom.worldMatrix()(0, 3), 121.0f);

  PhTransformf other;
  other.setPosition({0, 5, 0});
  middle.setParent(&other);
  EXPECT_FLOAT_EQ(bottom.worldMatrix()(0, 3), 101.0f);
  EXPECT_FLOAT_EQ(bottom.worldMatrix()(1, 3), 5.0f);
  top.setPosition({7, 0, 0});
  EXPECT_FLOAT_EQ(bottom.worldMatrix()(0, 3), 101.0f);
  middle.setParent(nullptr);
  EXPECT_FLOAT_EQ(bottom.worldMatrix()(1, 3), 0.0f);
}

TEST(PhTransformTest, AnAssignedOneStaysWhereItHangs) {
  PhTransformf parent;
  parent.setPosition({10, 0, 0});
  PhTransformf node;
  PhTransformf child;
  node.setParent(&parent);
  child.setParent(&node);
  int told = 0;
  node.setOnChangedCallback([&] { ++told; });
  EXPECT_FLOAT_EQ(child.worldMatrix()(0, 3), 10.0f);

  {
    PhTransformf stranger;
    PhTransformf strangerParent;
    stranger.setParent(&strangerParent);
    stranger.setPosition({1, 0, 0});
    node = stranger;
  }
  EXPECT_EQ(told, 1);
  EXPECT_EQ(node.parent(), &parent);
  EXPECT_FLOAT_EQ(child.worldMatrix()(0, 3), 11.0f);
  node.setPosition({2, 0, 0});
  EXPECT_EQ(told, 2);
  EXPECT_FLOAT_EQ(child.worldMatrix()(0, 3), 12.0f);

  const PhTransformf copy = node;
  EXPECT_EQ(copy.parent(), nullptr);
  EXPECT_FLOAT_EQ(copy.worldMatrix()(0, 3), 2.0f);
}

// Only what is changed itself tells: a thing that is moved does not have each
// of the thousands below it say so.
TEST(PhTransformTest, OnlyTheOneChangedTells) {
  PhTransformf parent;
  PhTransformf child;
  child.setParent(&parent);
  int parentTold = 0;
  int childTold = 0;
  parent.setOnChangedCallback([&] { ++parentTold; });
  child.setOnChangedCallback([&] { ++childTold; });
  parent.setPosition({1, 0, 0});
  EXPECT_EQ(parentTold, 1);
  EXPECT_EQ(childTold, 0);
  child.setPosition({1, 0, 0});
  EXPECT_EQ(childTold, 1);
}

// --- Combination and Inverse ---

TEST(PhTransformTest, Combination) {
  PhTransformf translate(PhVector3f(10, 0, 0));
  PhTransformf rotate(PhVector3f::Zero(),
                      PhQuaternionf(PhVector3f::UnitZ(), PH_PI_F));

  PhTransformf combined = translate * rotate;

  // Applying translate then rotate is equivalent to T * R matrix multiplication
  PhMatrix4f T = translate.toMatrix();
  PhMatrix4f R = rotate.toMatrix();
  PhMatrix4f M_combined = T * R;

  EXPECT_TRUE(combined.toMatrix().isApprox(M_combined));
}

TEST(PhTransformTest, Inverse) {
  PhTransformf t;
  t.setPosition({1, 2, 3});
  t.setRotation(PhQuaternionf({0, 1, 0}, PH_QUARTER_PI_F));
  t.setScale(2.0f);

  PhTransformf inv_t = t.inverse();
  PhTransformf identity = t * inv_t;

  EXPECT_TRUE(identity.isApprox(PhTransformf::Identity(), 1e-6f));
}

// --- Interpolation ---

TEST(PhTransformTest, Lerp) {
  PhTransformf start = PhTransformf::Translation({0, 0, 0});
  PhTransformf end = PhTransformf::Translation({10, 10, 10});

  PhTransformf midpoint = start.lerp(end, 0.5f);

  EXPECT_TRUE(midpoint.position().isApprox({5, 5, 5}));
}
