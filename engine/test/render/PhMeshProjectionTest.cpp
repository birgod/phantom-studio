#include "render/PhMeshProjection.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhPrimitiveMesh3d.hpp"

#include <gtest/gtest.h>

namespace {

// 2 wide (x), 1 tall (y), 4 deep (z), centered on the origin.
std::shared_ptr<PhMesh3d> box() {
  return PhPrimitiveMesh3d::makeBoxGeometry(2.0f, 1.0f, 4.0f);
}

void expectNear(const PhVector3f &actual, const PhVector3f &expected) {
  EXPECT_NEAR(actual.x(), expected.x(), 1e-3f);
  EXPECT_NEAR(actual.y(), expected.y(), 1e-3f);
  EXPECT_NEAR(actual.z(), expected.z(), 1e-3f);
}

PhMeshProjection::View view(PhVector3f direction, PhVector3f up, int size) {
  PhMeshProjection::View v;
  v.direction = direction;
  v.up = up;
  v.size = size;
  return v;
}

} // namespace

// Square pixels: a picture's proportions are the mesh's, and the mapping puts
// every pixel back where it came from.
TEST(PhMeshProjection, PixelsMapBackToLocalPositions) {
  PhMeshProjection projection;
  ASSERT_TRUE(projection.render(*box(), view({0, 0, -1}, {0, 1, 0}, 200)));
  EXPECT_EQ(projection.image().width(), 200);
  EXPECT_EQ(projection.image().height(), 100);
  EXPECT_NEAR(projection.pixelSize(), 0.01f, 1e-6f);
  expectNear(projection.origin(), {-1.0f, 0.5f, 2.0f});

  const auto center = projection.probe(100.0f, 50.0f);
  ASSERT_TRUE(center.hit);
  expectNear(center.position, {0.0f, 0.0f, 2.0f}); // the +Z face
  expectNear(center.normal, {0.0f, 0.0f, 1.0f});

  const auto corner = projection.probe(10.0f, 10.0f);
  ASSERT_TRUE(corner.hit);
  expectNear(corner.position, {-0.9f, 0.4f, 2.0f});
  EXPECT_FALSE(projection.probe(-1.0f, 0.0f).hit);
}

TEST(PhMeshProjection, ViewsLookWhereTheirAxesSay) {
  PhMeshProjection projection;

  // From above with -Z at the top of the picture.
  ASSERT_TRUE(projection.render(*box(), view({0, -1, 0}, {0, 0, -1}, 200)));
  EXPECT_EQ(projection.image().width(), 100);
  EXPECT_EQ(projection.image().height(), 200);
  const auto nearTop = projection.probe(50.0f, 1.0f);
  ASSERT_TRUE(nearTop.hit);
  expectNear(nearTop.position, {0.0f, 0.5f, -1.98f});

  // From +X, where the back (-Z) is on the right.
  ASSERT_TRUE(projection.render(*box(), view({-1, 0, 0}, {0, 1, 0}, 200)));
  const auto nearRight = projection.probe(199.0f, 25.0f);
  ASSERT_TRUE(nearRight.hit);
  expectNear(nearRight.position, {1.0f, 0.0f, -1.98f});
}

// A region is a box: what lies outside it is cut away, so the face behind
// shows.
TEST(PhMeshProjection, RegionCutsASection) {
  PhMeshProjection::View v = view({0, 0, -1}, {0, 1, 0}, 200);
  PhAABB region;
  region.expand({-1.0f, -0.5f, -2.0f});
  region.expand({1.0f, 0.5f, 0.0f});
  v.region = region;

  PhMeshProjection projection;
  ASSERT_TRUE(projection.render(*box(), v));
  const auto hit = projection.probe(100.0f, 50.0f);
  ASSERT_TRUE(hit.hit);
  expectNear(hit.position, {0.0f, 0.0f, -2.0f});
}

// Looking straight down needs no up of its own: -Z is up, as a top view has
// it.
TEST(PhMeshProjection, LooksStraightDownWithoutBeingToldWhichWayIsUp) {
  PhMeshProjection projection;
  ASSERT_TRUE(projection.render(*box(), view({0, -1, 0}, {0, 1, 0}, 200)));
  const auto nearTop = projection.probe(50.0f, 1.0f);
  ASSERT_TRUE(nearTop.hit);
  expectNear(nearTop.position, {0.0f, 0.5f, -1.98f});
}

TEST(PhMeshProjection, RefusesWhatItCannotDraw) {
  PhMeshProjection projection;
  EXPECT_FALSE(projection.render(*box(), view({0, 0, 0}, {0, 1, 0}, 200)));

  PhMeshProjection::View v = view({0, 0, -1}, {0, 1, 0}, 200);
  PhAABB empty;
  empty.expand({5.0f, 5.0f, 5.0f});
  empty.expand({6.0f, 6.0f, 6.0f});
  v.region = empty;
  EXPECT_FALSE(projection.render(*box(), v));
}
