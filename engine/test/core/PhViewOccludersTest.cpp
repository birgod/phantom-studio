#include <core/PhMeshCut.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhViewOccluders.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <random>
#include <span>
#include <vector>

#include <gtest/gtest.h>

// What a picture has nothing of, by walls in front of it (PhViewOccluders) or
// as only a part of a mesh is in it (PhMeshCut): never anything it has.
namespace {

using Faces = PhViewOccluders::Faces;

constexpr float kNear = 0.1f;
constexpr float kFar = 100.0f;
constexpr float kWidth = 640.0f;
constexpr float kHeight = 360.0f;

// From the origin along z, half a right angle up and down.
PhMatrix4f perspective() {
  PhMatrix4f view = PhMatrix4f::Zero();
  view(0, 0) = kHeight / kWidth;
  view(1, 1) = 1.0f;
  view(2, 2) = kFar / (kFar - kNear);
  view(2, 3) = -kNear * kFar / (kFar - kNear);
  view(3, 2) = 1.0f;
  return view;
}
// 10 to each side of the origin and up and down, along z.
PhMatrix4f flat() {
  PhMatrix4f view = PhMatrix4f::Zero();
  view(0, 0) = view(1, 1) = 0.1f;
  view(2, 2) = 1.0f / (kFar - kNear);
  view(2, 3) = -kNear / (kFar - kNear);
  view(3, 3) = 1.0f;
  return view;
}

PhAABB box(const PhVector3f &middle, const PhVector3f &size) {
  PhAABB made;
  made.expand(middle - size * 0.5f);
  made.expand(middle + size * 0.5f);
  return made;
}
PhMatrix4f at(const PhAABB &place) {
  PhMatrix4f world = PhMatrix4f::Identity();
  for (int i = 0; i < 3; ++i) {
    world(i, i) = place.max[i] - place.min[i];
    world(i, 3) = (place.max[i] + place.min[i]) * 0.5f;
  }
  return world;
}
std::span<const uint32_t> indicesOf(const PhMesh3d &mesh) {
  return {reinterpret_cast<const uint32_t *>(mesh.indexData().data()),
          mesh.indexCount()};
}

struct Walls {
  explicit Walls(const PhMatrix4f &view) : occluders(view, kWidth, kHeight) {}
  void add(const PhAABB &place, Faces faces = Faces::Both) {
    static const auto cube = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
    occluders.add(cube->vertices(), indicesOf(*cube), at(place), faces);
    all.push_back(place);
  }
  // Whether one of them is before `place`, seen from the origin.
  bool hide(const PhVector3f &place) const {
    return std::ranges::any_of(all, [&](const PhAABB &each) {
      float t = 0.0f;
      return each.intersectRay(PhVector3f::Zero(), place, t) && t < 1.0f;
    });
  }
  // Or there is a gap that is no wider than a pixel.
  bool nearlyHide(const PhVector3f &place) const {
    const float pixel = 2.0f / kHeight * place.z();
    for (const float x : {0.0f, -pixel, pixel})
      for (const float y : {0.0f, -pixel, pixel})
        if (hide(place + PhVector3f(x, y, 0.0f)))
          return true;
    return false;
  }
  PhViewOccluders occluders;
  std::vector<PhAABB> all;
};

} // namespace

TEST(PhViewOccludersTest, WhatIsBehindAWallIsHidden) {
  for (const PhMatrix4f &view : {perspective(), flat()}) {
    Walls walls(view);
    EXPECT_FALSE(walls.occluders.hides(box({0, 0, 20}, {1, 1, 1})));
    walls.add(box({0, 0, 10}, {8, 8, 1}));
    EXPECT_TRUE(walls.occluders.isEmpty()) << "it is not drawn yet";
    walls.occluders.draw();
    ASSERT_FALSE(walls.occluders.isEmpty());

    EXPECT_TRUE(walls.occluders.hides(box({0, 0, 20}, {1, 1, 1})));
    EXPECT_TRUE(walls.occluders.hides(box({1, -2, 11}, {1, 1, 0.5f})));
    EXPECT_TRUE(walls.occluders.hides(box({0, 0, 500}, {1, 1, 1})));
    EXPECT_FALSE(walls.occluders.hides(box({0, 0, 5}, {1, 1, 1})));
    EXPECT_FALSE(walls.occluders.hides(box({0, 0, 10}, {1, 1, 9})))
        << "it stands out";
    EXPECT_FALSE(walls.occluders.hides(box({0, 0, 20}, {30, 1, 1})))
        << "it looks out at the sides";
    EXPECT_FALSE(walls.occluders.hides(box({7.9f, 0, 20}, {8, 1, 1})));
    EXPECT_FALSE(walls.occluders.hides(box({0, 0, 0}, {1, 1, 1})))
        << "the eye is in it";
    EXPECT_FALSE(walls.occluders.hides(box({0, 0, -20}, {1, 1, 1})));
    EXPECT_FALSE(walls.occluders.hides(PhAABB{}));
    EXPECT_FALSE(walls.occluders.hides(walls.all.front()))
        << "a wall hides itself";
    // Where it is placed.
    PhMatrix4f away = PhMatrix4f::Identity();
    away(2, 3) = 15.0f;
    EXPECT_TRUE(walls.occluders.hides(box({0, 0, 5}, {1, 1, 1}), away));
  }
}

TEST(PhViewOccludersTest, ADoorIsSeenThrough) {
  Walls walls(perspective());
  // A wall with a door in it, a tenth of a metre wide.
  walls.add(box({-10.05f, 0, 10}, {20, 40, 0.2f}));
  walls.add(box({10.05f, 0, 10}, {20, 40, 0.2f}));
  walls.occluders.draw();
  EXPECT_FALSE(walls.occluders.hides(box({0, 0, 20}, {2, 2, 2})));
  EXPECT_TRUE(walls.occluders.hides(box({3, 0, 20}, {2, 2, 2})));
  EXPECT_TRUE(walls.occluders.hides(box({-3, 0, 20}, {2, 2, 2})));
}

// The triangles of a wall leave nothing open where they meet, however many.
TEST(PhViewOccludersTest, TrianglesMeetWithoutAGap) {
  const auto sheet = PhPrimitiveMesh3d::makeSphereGeometry(1.0f, 96, 48);
  PhViewOccluders occluders(perspective(), kWidth, kHeight);
  PhMatrix4f world = PhMatrix4f::Identity();
  world(2, 3) = 2.0f;
  occluders.add(sheet->vertices(), indicesOf(*sheet), world, Faces::Both);
  occluders.draw();
  for (int i = 0; i < 24; ++i) {
    const float angle = 0.26f * static_cast<float>(i);
    const float out = 0.9f * static_cast<float>(i % 5) / 4.0f;
    EXPECT_TRUE(occluders.hides(
        box({std::cos(angle) * out, std::sin(angle) * out, 4.0f},
            {0.05f, 0.05f, 0.05f})))
        << i;
  }
}

TEST(PhViewOccludersTest, AFaceThatIsNotDrawnHidesNothing) {
  // Towards the eye at the origin, as PhPrimitiveMesh3d winds them.
  const PhVector3f corners[] = {{-9, -9, 5}, {-9, 9, 5}, {9, 9, 5}, {9, -9, 5}};
  std::vector<PhMesh3d::Vertex> vertices(4);
  for (size_t i = 0; i < 4; ++i)
    vertices[i].position = corners[i];
  const std::array<uint32_t, 6> clockwise{0, 1, 2, 0, 2, 3};
  const auto hides = [&](Faces faces) {
    PhViewOccluders occluders(perspective(), kWidth, kHeight);
    occluders.add(vertices, clockwise, PhMatrix4f::Identity(), faces);
    occluders.draw();
    return occluders.hides(box({0, 0, 9}, {1, 1, 1}));
  };
  EXPECT_TRUE(hides(Faces::Both));
  EXPECT_TRUE(hides(Faces::Front));
  EXPECT_FALSE(hides(Faces::Back));
}

// A room: the eye is in it, and walls, floor and ceiling go on behind.
TEST(PhViewOccludersTest, WallsRoundTheEyeHideWhatIsOutside) {
  Walls walls(perspective());
  walls.add(box({0, -1.5f, 0}, {12, 0.2f, 12}));
  walls.add(box({0, 1.5f, 0}, {12, 0.2f, 12}));
  walls.add(box({-4, 0, 0}, {0.2f, 3, 12}));
  walls.add(box({4, 0, 0}, {0.2f, 3, 12}));
  walls.add(box({0, 0, 5}, {8, 3, 0.2f}));
  walls.occluders.draw();
  EXPECT_TRUE(walls.occluders.hides(box({0, 0, 9}, {30, 30, 1})));
  EXPECT_TRUE(walls.occluders.hides(box({7, 0, 9}, {2, 2, 2})));
  EXPECT_FALSE(walls.occluders.hides(box({2, 0, 4}, {1, 1, 1})));
}

TEST(PhViewOccludersTest, NothingThatIsSeenIsHidden) {
  std::mt19937 random(5);
  const auto between = [&](float a, float b) {
    return std::uniform_real_distribution<float>(a, b)(random);
  };
  size_t hidden = 0;
  for (int scene = 0; scene < 20; ++scene) {
    Walls walls(perspective());
    for (int i = 0; i < 12; ++i)
      walls.add(box({between(-12, 12), between(-7, 7), between(3, 20)},
                    {between(0.2f, 9), between(0.2f, 9), between(0.1f, 3)}));
    walls.occluders.draw();
    for (int i = 0; i < 300; ++i) {
      const PhAABB each =
          box({between(-20, 20), between(-12, 12), between(4, 40)},
              {between(0.1f, 3), between(0.1f, 3), between(0.1f, 3)});
      if (!walls.occluders.hides(each))
        continue;
      ++hidden;
      for (int k = 0; k < 40; ++k) {
        const PhVector3f place(between(each.min.x(), each.max.x()),
                               between(each.min.y(), each.max.y()),
                               between(each.min.z(), each.max.z()));
        const bool isInPicture =
            std::abs(place.y()) < place.z() &&
            std::abs(place.x()) < place.z() * kWidth / kHeight;
        ASSERT_TRUE(!isInPicture || walls.nearlyHide(place))
            << scene << " " << i;
      }
    }
  }
  EXPECT_GT(hidden, 500u);
}

TEST(PhViewOccludersTest, APictureOfNoSizeOrAMatrixOfNothingHidesNothing) {
  for (const auto &[view, width] : {std::pair(perspective(), 0.0f),
                                    std::pair(PhMatrix4f::Zero(), kWidth)}) {
    PhViewOccluders occluders(view, width, kHeight);
    const auto cube = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
    occluders.add(cube->vertices(), indicesOf(*cube),
                  at(box({0, 0, 5}, {9, 9, 1})), Faces::Both);
    occluders.draw();
    EXPECT_FALSE(occluders.hides(box({0, 0, 9}, {1, 1, 1})));
  }
}

namespace {

// Whether each of the triangles of `mesh` is drawn, once.
std::vector<int> drawnOf(const PhMesh3d &mesh, const PhMeshCut &cut) {
  std::vector<int> drawn(mesh.indexCount() / 3, 0);
  const auto take = [&](uint32_t first, uint32_t count) {
    for (uint32_t i = first; i < first + count; ++i)
      drawn[i / 3] += i % 3 == 0;
  };
  if (mesh.subMeshes().empty())
    cut.each(0, 0, mesh.indexCount(), take);
  for (size_t i = 0; i < mesh.subMeshes().size(); ++i)
    cut.each(i, mesh.subMeshes()[i].firstIndex, mesh.subMeshes()[i].indexCount,
             take);
  return drawn;
}

} // namespace

TEST(PhMeshCutTest, AllThatIsInThePictureIsDrawn) {
  for (const bool hasParts : {false, true}) {
    const auto mesh = PhPrimitiveMesh3d::makeTorusGeometry(1.0f, 0.3f, 256, 64);
    if (hasParts) {
      mesh->clearSubMeshes();
      const uint32_t half = mesh->indexCount() / 6 * 3;
      mesh->addSubMesh({0, half, 0, 1});
      mesh->addSubMesh({half, mesh->indexCount() - half, 0, 0});
    }
    const auto cutter = PhMeshCutter::of(*mesh);
    ASSERT_NE(cutter, nullptr);
    const auto indices = indicesOf(*mesh);
    size_t most = 0, least = indices.size();
    for (int i = 0; i < 40; ++i) {
      PhMatrix4f world = PhMatrix4f::Identity();
      world(0, 3) = 0.15f * static_cast<float>(i % 8) * (i % 2 ? 1.0f : -1.0f);
      world(1, 3) = 0.2f * static_cast<float>(i / 8);
      world(2, 3) = 0.5f + 0.1f * static_cast<float>(i % 7);
      const PhMatrix4f transform = perspective() * world;
      const auto drawn = drawnOf(*mesh, cutter->seen(transform));
      size_t count = 0;
      for (size_t k = 0; k < drawn.size(); ++k) {
        ASSERT_LE(drawn[k], 1);
        count += drawn[k];
        for (int corner = 0; corner < 3; ++corner) {
          const PhVector3f &p =
              mesh->vertices()[indices[k * 3 + corner]].position;
          const auto place = transform * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
          if (place(3) > 0.0f && std::abs(place(0)) < place(3) &&
              std::abs(place(1)) < place(3))
            ASSERT_EQ(drawn[k], 1) << i;
        }
      }
      most = std::max(most, count);
      least = std::min(least, count);
    }
    EXPECT_LT(least, mesh->indexCount() / 3 / 2);
    EXPECT_GT(most, least);
  }
}

TEST(PhMeshCutTest, WhatIsAllInItOrNotAtAll) {
  const auto mesh = PhPrimitiveMesh3d::makeTorusGeometry(1.0f, 0.3f, 256, 64);
  const auto cutter = PhMeshCutter::of(*mesh);
  ASSERT_NE(cutter, nullptr);
  PhMatrix4f world = PhMatrix4f::Identity();
  world(2, 3) = 9.0f;
  EXPECT_TRUE(cutter->seen(perspective() * world).isWhole());
  world(2, 3) = -9.0f;
  EXPECT_TRUE(cutter->seen(perspective() * world).isNothing());

  // Half of it behind a wall.
  world(2, 3) = 9.0f;
  Walls walls(perspective());
  walls.add(box({-5, 0, 5}, {10, 20, 0.1f}));
  walls.occluders.draw();
  const PhMeshCut half = cutter->seen(perspective() * world, &walls.occluders);
  EXPECT_FALSE(half.isWhole());
  EXPECT_FALSE(half.isNothing());
  world(0, 3) = -3.0f;
  EXPECT_TRUE(
      cutter->seen(perspective() * world, &walls.occluders).isNothing());

  EXPECT_EQ(PhMeshCutter::of(*PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1)),
            nullptr);
  EXPECT_EQ(PhMeshCutter::of(PhMesh3d()), nullptr);
}