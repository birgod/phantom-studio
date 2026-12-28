#include <core/PhMesh3d.hpp>
#include <core/PhMeshRays.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <resource/3d/PhMesh3dResource.hpp>

#include <cstddef>
#include <limits>
#include <memory>
#include <random>
#include <vector>

#include <gtest/gtest.h>

// A ray that tries few of the triangles of a mesh (PhMeshRays) meets what one
// that tries all of them does.
namespace {

std::shared_ptr<PhMesh3d> made(const std::vector<PhVector3f> &corners,
                               const std::vector<uint32_t> &indices) {
  std::vector<PhMesh3d::Vertex> vertices;
  for (const PhVector3f &corner : corners)
    vertices.push_back({corner, PhVector3f::UnitY(),
                        PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                        PhVector2f(corner.x(), corner.z())});
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  return mesh;
}

// Triangles anywhere in 2 m, those that follow each other nowhere near.
std::shared_ptr<PhMesh3d> anywhere(int count, float size) {
  std::mt19937 random(5);
  std::uniform_real_distribution<float> at(-1.0f, 1.0f);
  std::vector<PhVector3f> corners;
  std::vector<uint32_t> indices;
  for (int i = 0; i < count; ++i) {
    const PhVector3f middle(at(random), at(random), at(random));
    for (int corner = 0; corner < 3; ++corner) {
      indices.push_back(static_cast<uint32_t>(corners.size()));
      corners.push_back(middle +
                        PhVector3f(at(random), at(random), at(random)) * size);
    }
  }
  return made(corners, indices);
}

void expectSame(const PhMeshRayHit &one, const PhMeshRayHit &other) {
  ASSERT_EQ(one.t, other.t);
  EXPECT_EQ(one.materialSlot, other.materialSlot);
  EXPECT_EQ(one.uv, other.uv);
  EXPECT_EQ(one.normal, other.normal);
}

// From everywhere round it and from in it; how many met something.
int compare(const PhMesh3d &mesh, int count, float scale = 1.0f) {
  const PhMeshRays rays(mesh);
  std::mt19937 random(11);
  std::uniform_real_distribution<float> at(-1.0f, 1.0f);
  const auto any = [&] {
    return PhVector3f(at(random), at(random), at(random)) * scale;
  };
  int met = 0;
  for (int i = 0; i < count; ++i) {
    const PhVector3f from = any() * (i % 3 ? 4.0f : 0.5f);
    PhVector3f along = any() - from;
    if (i % 7 == 0) // along an axis
      along = PhVector3f(i % 2 ? 1.0f : 0.0f, i % 2 ? 0.0f : -1.0f, 0.0f);
    const PhMeshRayHit all = PhMeshRays::nearestOfAll(mesh, from, along);
    expectSame(rays.nearest(mesh, from, along), all);
    met += all.t >= 0.0f;
    if (all.t < 0.0f)
      continue;
    // Up to there and no further.
    EXPECT_EQ(rays.nearest(mesh, from, along, all.t).t, all.t);
    EXPECT_LT(rays.nearest(mesh, from, along, all.t * 0.999f).t, 0.0f);
  }
  return met;
}

} // namespace

TEST(PhMeshRays, MeetsWhatTryingAllDoes) {
  EXPECT_GT(compare(*PhPrimitiveMesh3d::makeSphereGeometry(0.7f, 96, 48), 2000),
            300);
  EXPECT_GT(compare(*anywhere(3000, 0.1f), 2000), 300);
  EXPECT_GT(compare(*anywhere(3000, 0.02f), 2000), 10);
  // One run, and none.
  compare(*PhPrimitiveMesh3d::makeBoxGeometry(), 200);
  EXPECT_EQ(compare(PhMesh3d(), 20), 0);
}

// Flat along an axis: the boxes have no inside.
TEST(PhMeshRays, NothingSlipsBetweenFlatOnes) {
  constexpr uint32_t kSide = 65;
  for (const float away : {0.0f, 1.7f, 1000.3f}) {
    std::vector<PhVector3f> corners;
    std::vector<uint32_t> indices;
    for (uint32_t z = 0; z < kSide; ++z)
      for (uint32_t x = 0; x < kSide; ++x)
        corners.emplace_back(away + float(x) / 64.0f, away,
                             away + float(z) / 64.0f);
    for (uint32_t z = 0; z + 1 < kSide; ++z)
      for (uint32_t x = 0; x + 1 < kSide; ++x) {
        const uint32_t at = z * kSide + x;
        for (const uint32_t corner :
             {at, at + 1, at + kSide, at + kSide, at + 1, at + kSide + 1})
          indices.push_back(corner);
      }
    const auto mesh = made(corners, indices);
    const PhMeshRays rays(*mesh);
    std::mt19937 random(2);
    std::uniform_real_distribution<float> at(0.0f, 1.0f);
    for (int i = 0; i < 2000; ++i) {
      // On the seams, too.
      const float x = i % 2 ? at(random) : float(i / 2 % 65) / 64.0f;
      const PhVector3f to(away + x, away, away + at(random));
      const PhVector3f from = i % 4 ? to + PhVector3f(at(random), 3.0f, 0.2f)
                                    : to + PhVector3f(0.0f, 3.0f, 0.0f);
      expectSame(rays.nearest(*mesh, from, to - from),
                 PhMeshRays::nearestOfAll(*mesh, from, to - from));
    }
  }
}

TEST(PhMeshRays, KnowsTheSlotsAndLeavesOutWhatIsNoTriangle) {
  // Twice the same sheet: the first of two at one place is met.
  std::vector<PhVector3f> corners;
  std::vector<uint32_t> indices;
  for (int i = 0; i < 200; ++i) {
    const float x = 0.01f * static_cast<float>(i);
    corners.emplace_back(x, 0.0f, 0.0f);
    corners.emplace_back(x, 0.0f, 1.0f);
    corners.emplace_back(x + 0.01f, 0.0f, 0.0f);
    for (uint32_t corner = 0; corner < 3; ++corner)
      indices.push_back(static_cast<uint32_t>(i) * 3 + corner);
  }
  const auto count = static_cast<uint32_t>(indices.size());
  indices.insert(indices.end(), indices.begin(), indices.end());
  indices.insert(indices.end(), {5000u, 1u, 2u}); // no such vertex
  auto mesh = made(corners, indices);
  mesh->addSubMesh({count, count, 0, 3});
  mesh->addSubMesh({0, count, 0, 5});
  mesh->addSubMesh({count * 2, 30, 0, 7}); // more than there is
  const PhMeshRays rays(*mesh);
  for (int i = 0; i < 200; ++i) {
    const PhVector3f from(0.01f * static_cast<float>(i) + 0.002f, 1.0f, 0.1f);
    const PhMeshRayHit hit = rays.nearest(*mesh, from, -PhVector3f::UnitY());
    EXPECT_EQ(hit.t, 1.0f);
    EXPECT_EQ(hit.materialSlot, 3u);
  }
  compare(*mesh, 300);
}

// Another mesh in its place is met as it is, asked once or often.
TEST(PhMeshRays, AMeshThatIsReplacedIsMetAsItIs) {
  PhMesh3dResource resource;
  const auto meets = [&] {
    return resource.raycast({0.0f, 0.0f, -5.0f}, PhVector3f::UnitZ()).t;
  };
  EXPECT_LT(meets(), 0.0f);
  for (const float radius : {0.5f, 1.0f, 2.0f}) {
    resource.setMesh(PhPrimitiveMesh3d::makeSphereGeometry(radius, 64, 32));
    for (int i = 0; i < 3; ++i)
      EXPECT_NEAR(meets(), 5.0f - radius, 0.01f);
  }
  resource.setMeshFromOwner(
      PhPrimitiveMesh3d::makeSphereGeometry(3.0f, 64, 32));
  const size_t before = resource.contentBytes();
  EXPECT_NEAR(meets(), 2.0f, 0.02f);
  EXPECT_GT(resource.contentBytes(), before);
}
