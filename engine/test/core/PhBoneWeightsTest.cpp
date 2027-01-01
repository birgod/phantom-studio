#include <core/PhBoneWeights.hpp>
#include <core/PhPrimitiveMesh3d.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

// How much each vertex of a mesh follows each of the bones in it.
namespace {

using Influence = PhMesh3d::Influence;

// A tube round the Y axis from `low` to `high`, open at its ends, with a seam.
struct Tube {
  float x = 0.0f, radius = 0.1f, low = 0.0f, high = 2.0f;
};
std::shared_ptr<PhMesh3d> tubes(const std::vector<Tube> &all, int round = 16,
                                int rows = 40) {
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  for (const Tube &tube : all) {
    const auto first = static_cast<uint32_t>(vertices.size());
    for (int r = 0; r <= rows; ++r)
      for (int s = 0; s <= round; ++s) {
        const float turn = 2.0f * std::numbers::pi_v<float> *
                           static_cast<float>(s % round) /
                           static_cast<float>(round);
        PhMesh3d::Vertex vertex;
        vertex.normal = {std::cos(turn), 0.0f, std::sin(turn)};
        vertex.position = {tube.x + tube.radius * vertex.normal.x(),
                           tube.low + (tube.high - tube.low) *
                                          static_cast<float>(r) /
                                          static_cast<float>(rows),
                           tube.radius * vertex.normal.z()};
        vertices.push_back(vertex);
      }
    const auto wide = static_cast<uint32_t>(round + 1);
    for (uint32_t r = 0; r < static_cast<uint32_t>(rows); ++r)
      for (uint32_t s = 0; s < static_cast<uint32_t>(round); ++s) {
        const uint32_t a = first + r * wide + s, b = a + 1, c = a + wide,
                       d = c + 1;
        indices.insert(indices.end(), {a, c, b, b, c, d});
      }
  }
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

float follows(const Influence &influence, uint16_t bone) {
  float sum = 0.0f;
  for (int k = 0; k < 4; ++k)
    if (influence.joints[k] == bone)
      sum += influence.weights[k];
  return sum;
}
void expectWhole(const PhMesh3d &mesh, const std::vector<Influence> &all,
                 size_t bones) {
  ASSERT_EQ(all.size(), mesh.vertexCount());
  for (const Influence &influence : all) {
    float sum = 0.0f;
    for (int k = 0; k < 4; ++k) {
      EXPECT_GE(influence.weights[k], 0.0f);
      EXPECT_LT(influence.joints[k], bones);
      sum += influence.weights[k];
    }
    ASSERT_NEAR(sum, 1.0f, 1e-4f);
  }
}

} // namespace

TEST(PhBoneWeights, GoOverFromOneBoneToTheNext) {
  const auto mesh = tubes({{}});
  const std::vector<PhBoneLine> bones{{{0, 0, 0}, {0, 1, 0}},
                                      {{0, 1, 0}, {0, 2, 0}}};
  const auto weights = phBoneWeights(*mesh, bones);
  expectWhole(*mesh, weights, 2);
  float least = 1.0f, last = 1.0f;
  for (uint32_t i = 0; i < mesh->vertexCount(); ++i) {
    const float y = mesh->vertices()[i].position.y();
    const float lower = follows(weights[i], 0);
    if (y < 0.6f)
      EXPECT_GT(lower, 0.97f) << y;
    if (y > 1.4f)
      EXPECT_LT(lower, 0.03f) << y;
    if (std::abs(y - 1.0f) < 1e-4f)
      EXPECT_NEAR(lower, 0.5f, 0.02f);
    // The same all round, and never back.
    if (i % 17 == 0) {
      EXPECT_LE(lower, last + 1e-4f);
      last = lower;
    } else {
      EXPECT_NEAR(lower, last, 0.02f);
    }
    least = std::min(least, lower);
  }
  EXPECT_LT(least, 0.01f);
}

// A leg next to the other is nearer to that one's bone than the far side of
// its own hip may be, and is still not moved by it.
TEST(PhBoneWeights, DoNotGoOverToWhatIsOnlyNear) {
  const auto mesh = tubes({{-0.11f}, {0.11f}});
  const std::vector<PhBoneLine> bones{{{-0.19f, 0, 0}, {-0.19f, 2, 0}},
                                      {{0.11f, 0, 0}, {0.11f, 2, 0}}};
  const auto weights = phBoneWeights(*mesh, bones);
  expectWhole(*mesh, weights, 2);
  for (uint32_t i = 0; i < mesh->vertexCount(); ++i)
    if (mesh->vertices()[i].position.x() > 0.0f)
      EXPECT_GT(follows(weights[i], 1), 0.99f);
  // The one whose bone is not in its middle follows it where it is open to it.
  for (uint32_t i = 0; i < mesh->vertexCount(); ++i)
    if (mesh->vertices()[i].position.x() < -0.15f)
      EXPECT_GT(follows(weights[i], 0), 0.9f);
}

TEST(PhBoneWeights, WhatSeesNoBoneFollowsWhatIsNextToIt) {
  // A bead on the tube, its one bone hidden in it from its far side.
  const auto mesh = tubes({{}, {0.12f, 0.01f, 1.7f, 1.72f}});
  const std::vector<PhBoneLine> bones{{{0, 0, 0}, {0, 1, 0}},
                                      {{0, 1, 0}, {0, 2, 0}}};
  const auto weights = phBoneWeights(*mesh, bones);
  expectWhole(*mesh, weights, 2);
  for (uint32_t i = mesh->vertexCount() / 2; i < mesh->vertexCount(); ++i)
    EXPECT_GT(follows(weights[i], 1), 0.95f);
}

TEST(PhBoneWeights, NothingFromNothing) {
  const auto mesh = tubes({{}});
  EXPECT_TRUE(phBoneWeights(*mesh, {}).empty());
  EXPECT_TRUE(
      phBoneWeights(PhMesh3d(), std::vector<PhBoneLine>{{{0, 0, 0}, {0, 1, 0}}})
          .empty());
  const std::atomic<bool> stop{true};
  EXPECT_TRUE(phBoneWeights(
                  *mesh, std::vector<PhBoneLine>{{{0, 0, 0}, {0, 1, 0}}}, &stop)
                  .empty());
  // One bone without a length, and outside: all follow it.
  const auto weights =
      phBoneWeights(*mesh, std::vector<PhBoneLine>{{{1, 1, 0}, {1, 1, 0}}});
  expectWhole(*mesh, weights, 1);
}

TEST(PhBoneWeights, AreFastEnoughForAPerson) {
  std::vector<Tube> limbs;
  std::vector<PhBoneLine> bones;
  for (int i = 0; i < 6; ++i) {
    const float x = static_cast<float>(i) * 0.5f;
    limbs.push_back({x});
    for (int k = 0; k < 10; ++k)
      bones.push_back({{x, static_cast<float>(k) * 0.2f, 0},
                       {x, static_cast<float>(k + 1) * 0.2f, 0}});
  }
  const auto mesh = tubes(limbs, 60, 140);
  const auto start = std::chrono::steady_clock::now();
  const auto weights = phBoneWeights(*mesh, bones);
  const double took =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
          .count();
  expectWhole(*mesh, weights, bones.size());
  std::printf("  %u vertices, %zu bones: %.2f s\n", mesh->vertexCount(),
              bones.size(), took);
  EXPECT_LT(took, 20.0);
}
