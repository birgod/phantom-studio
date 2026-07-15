#include <PhMesh3dResource.hpp>
#include <PhPrimitiveMesh3d.hpp>
#include <gtest/gtest.h>

namespace {

void expectNonEmpty(const std::shared_ptr<PhMesh3dResource> &mesh) {
  ASSERT_NE(mesh, nullptr);
  EXPECT_GT(mesh->getVertexCount(), 0u);
  EXPECT_GT(mesh->getIndexCount(), 0u);
  EXPECT_EQ(mesh->getIndexCount() % 3u, 0u);
  EXPECT_TRUE(mesh->getLocalBounds().isValid());
}

} // namespace

TEST(PhPrimitiveMesh3dTest, AllGeneratorsProduceValidMeshes) {
  expectNonEmpty(PhPrimitiveMesh3d::createBox());
  expectNonEmpty(PhPrimitiveMesh3d::createPlane());
  expectNonEmpty(PhPrimitiveMesh3d::createSphere());
  expectNonEmpty(PhPrimitiveMesh3d::createCylinder());
  expectNonEmpty(PhPrimitiveMesh3d::createCone());
  expectNonEmpty(PhPrimitiveMesh3d::createTorus());
  expectNonEmpty(PhPrimitiveMesh3d::createCapsule());
  expectNonEmpty(PhPrimitiveMesh3d::createEllipsoid());
}

TEST(PhPrimitiveMesh3dTest, CapsuleBoundsSpanCylinderPlusHemispheres) {
  const float radius = 0.3f, height = 1.0f;
  auto capsule = PhPrimitiveMesh3d::createCapsule(radius, height);
  const PhAABB &b = capsule->getLocalBounds();
  // Total height = straight section + two hemispherical caps.
  const float expectedHalfY = height * 0.5f + radius;
  EXPECT_NEAR(b.max.y(), expectedHalfY, 1e-3f);
  EXPECT_NEAR(b.min.y(), -expectedHalfY, 1e-3f);
  EXPECT_NEAR(b.max.x(), radius, 1e-3f);
  EXPECT_NEAR(b.max.z(), radius, 1e-3f);
}

TEST(PhPrimitiveMesh3dTest, EllipsoidBoundsMatchPerAxisRadii) {
  auto ellipsoid = PhPrimitiveMesh3d::createEllipsoid(0.5f, 0.25f, 0.75f);
  const PhAABB &b = ellipsoid->getLocalBounds();
  EXPECT_NEAR(b.max.x(), 0.5f, 1e-3f);
  EXPECT_NEAR(b.max.y(), 0.25f, 1e-3f);
  EXPECT_NEAR(b.max.z(), 0.75f, 1e-3f);
}

TEST(PhPrimitiveMesh3dTest, UnitPrimitivesAreSharedAndFitUnitBox) {
  // Same call returns the same cached instance.
  EXPECT_EQ(PhPrimitiveMesh3d::unitBox(), PhPrimitiveMesh3d::unitBox());
  EXPECT_EQ(PhPrimitiveMesh3d::unitSphere(), PhPrimitiveMesh3d::unitSphere());

  for (auto mesh : {PhPrimitiveMesh3d::unitBox(), PhPrimitiveMesh3d::unitSphere(),
                    PhPrimitiveMesh3d::unitCylinder(),
                    PhPrimitiveMesh3d::unitPlane()}) {
    const PhAABB &b = mesh->getLocalBounds();
    EXPECT_LE(b.max.x(), 0.5f + 1e-4f);
    EXPECT_LE(b.max.y(), 0.5f + 1e-4f);
    EXPECT_LE(b.max.z(), 0.5f + 1e-4f);
    EXPECT_GE(b.min.x(), -0.5f - 1e-4f);
    EXPECT_GE(b.min.z(), -0.5f - 1e-4f);
  }
}
