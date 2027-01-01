#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhFurRoots.hpp>

#include <cmath>

#include <Eigen/Dense>
#include <gtest/gtest.h>

// Where a fur grows and how it lies, as the CPU works it out.
namespace {

using Root = PhFurRoots::Root;

Eigen::Vector3f placeOf(const PhMesh3d &mesh, const Root &root) {
  const auto vertices = mesh.vertices();
  const auto at = [&](int i) -> Eigen::Vector3f {
    return vertices[root.corners[size_t(i)]].position.toEigen();
  };
  return at(0) * (1.0f - root.second - root.third) + at(1) * root.second +
         at(2) * root.third;
}
Eigen::Vector3f wayOf(const PhMesh3d &mesh, const Root &root) {
  const auto vertices = mesh.vertices();
  const auto at = [&](int i) -> Eigen::Vector3f {
    return vertices[root.corners[size_t(i)]].position.toEigen();
  };
  return (at(1) - at(0)) * root.way[0] + (at(2) - at(0)) * root.way[1];
}

TEST(PhFurRootsTest, TheyLieOnTheMeshAndEvenly) {
  const auto mesh = PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f);
  PhFurRoots::Groom groom;
  groom.count = 4096;
  groom.guides = 100;
  const auto roots = PhFurRoots::grow(*mesh, groom);
  ASSERT_TRUE(roots);
  EXPECT_EQ(roots->strands().size(), 4096u);
  EXPECT_EQ(roots->guides().size(), 100u);
  EXPECT_NEAR(roots->area(), 4.0f, 1e-3f);
  // As many in each quarter, and of the first few of them as well.
  for (const size_t some : {size_t(256), roots->strands().size()}) {
    int quarters[4] = {};
    for (size_t i = 0; i < some; ++i) {
      const Root &root = roots->strands()[i];
      EXPECT_GE(root.second, 0.0f);
      EXPECT_GE(root.third, 0.0f);
      EXPECT_LE(root.second + root.third, 1.0001f);
      const Eigen::Vector3f at = placeOf(*mesh, root);
      EXPECT_NEAR(at.y(), 0.0f, 1e-5f);
      ++quarters[(at.x() > 0.0f ? 1 : 0) + (at.z() > 0.0f ? 2 : 0)];
    }
    for (const int quarter : quarters)
      EXPECT_NEAR(quarter, int(some) / 4, int(some) / 20) << some;
  }
}

TEST(PhFurRootsTest, TheyLieTheWayTheyAreCombed) {
  const auto mesh = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 32, 16);
  PhFurRoots::Groom groom;
  groom.count = 500;
  groom.combSpread = 0.0f;
  const auto roots = PhFurRoots::grow(*mesh, groom);
  ASSERT_TRUE(roots);
  for (const Root &root : roots->strands()) {
    const Eigen::Vector3f at = placeOf(*mesh, root);
    // At the poles there is no way down.
    if (std::abs(at.y()) < 0.45f)
      EXPECT_LT(wayOf(*mesh, root).normalized().y(), -0.05f);
  }
}

TEST(PhFurRootsTest, EachHasTheGuidesNextToIt) {
  const auto mesh = PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f);
  PhFurRoots::Groom groom;
  groom.count = 1000;
  groom.guides = 400;
  const auto roots = PhFurRoots::grow(*mesh, groom);
  ASSERT_TRUE(roots);
  for (const Root &root : roots->strands()) {
    const Eigen::Vector3f at = placeOf(*mesh, root);
    for (const uint32_t guide : root.guides) {
      ASSERT_LT(guide, roots->guides().size());
      EXPECT_LT((placeOf(*mesh, roots->guides()[guide]) - at).norm(), 0.2f);
    }
  }
}

TEST(PhFurRootsTest, ClumpsHaveTheirMiddleNearby) {
  const auto mesh = PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f);
  PhFurRoots::Groom groom;
  groom.count = 5000;
  groom.clumpSize = 0.1f;
  const auto roots = PhFurRoots::grow(*mesh, groom);
  ASSERT_TRUE(roots);
  for (const Root &root : roots->strands()) {
    ASSERT_LT(root.clump, 100u);
    EXPECT_EQ(roots->strands()[root.clump].clump, root.clump);
    EXPECT_LT(
        (placeOf(*mesh, roots->strands()[root.clump]) - placeOf(*mesh, root))
            .norm(),
        0.25f);
  }
}

TEST(PhFurRootsTest, LinesAreItsGuides) {
  const auto mesh = PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f);
  PhFurRoots::Groom groom;
  groom.count = 100;
  groom.unit = 2.0f; // the node is twice as large
  const PhFurRoots::Lines lines = {
      {{0.5f, 0.0f, 0.5f}, {0.5f, 0.3f, 0.5f}, {0.9f, 0.3f, 0.5f}},
      {{-0.5f, 0.0f, -0.5f}, {-0.5f, 0.1f, -0.5f}},
      {{0.0f, 0.0f, 0.0f}}, // no line
  };
  const auto roots = PhFurRoots::grow(*mesh, groom, lines);
  ASSERT_TRUE(roots);
  EXPECT_TRUE(roots->areMetres());
  ASSERT_EQ(roots->guides().size(), 2u);
  EXPECT_NEAR(roots->guides()[0].length, 1.4f, 1e-4f);
  EXPECT_NEAR(roots->guides()[1].length, 0.2f, 1e-4f);
  EXPECT_TRUE(placeOf(*mesh, roots->guides()[0])
                  .isApprox(Eigen::Vector3f(0.5f, 0.0f, 0.5f), 1e-4f));
  // Its tip, by its own way, up and across.
  const PhVector4f &tip = roots->shapes()[0].back();
  EXPECT_NEAR(tip.x(), 0.4f / 0.7f, 1e-4f);
  EXPECT_NEAR(tip.y(), 0.3f / 0.7f, 1e-4f);
  EXPECT_NEAR(tip.z(), 0.0f, 1e-4f);
  EXPECT_GT(wayOf(*mesh, roots->guides()[0]).x(), 0.0f);
}

TEST(PhFurRootsTest, GrowsOnlyNearLinesWhereItIsToldTo) {
  const auto mesh = PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f);
  PhFurRoots::Groom groom;
  groom.count = 4000;
  groom.reach = 0.5f;
  const auto roots = PhFurRoots::grow(
      *mesh, groom, {{{0.0f, 0.0f, 0.0f}, {0.0f, 0.3f, 0.0f}}});
  ASSERT_TRUE(roots);
  // A disk of so much of the four square metres.
  EXPECT_NEAR(float(roots->strands().size()), 4000.0f * 0.1963f, 40.0f);
  EXPECT_NEAR(roots->area(), 0.785f, 0.04f);
  for (const Root &root : roots->strands())
    EXPECT_LE(placeOf(*mesh, root).norm(), 0.5001f);
}

TEST(PhFurRootsTest, NothingGrowsWhereThereIsNoSurface) {
  const auto mesh = PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f);
  PhFurRoots::Groom groom;
  groom.materialSlot = 3;
  EXPECT_FALSE(PhFurRoots::grow(*mesh, groom));
  EXPECT_FALSE(PhFurRoots::grow(PhMesh3d(), PhFurRoots::Groom()));
}

} // namespace
