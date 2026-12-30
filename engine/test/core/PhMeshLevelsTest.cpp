#include <core/PhMesh3d.hpp>
#include <core/PhMeshLevels.hpp>
#include <core/PhPrimitiveMesh3d.hpp>

#include <cmath>
#include <memory>
#include <random>
#include <vector>

#include <gtest/gtest.h>

namespace {

std::shared_ptr<PhMesh3d> made(const std::vector<PhMesh3d::Vertex> &vertices,
                               const std::vector<uint32_t> &indices) {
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

std::vector<uint32_t> indicesOf(const PhMesh3d &mesh) {
  const auto *data =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  return {data, data + mesh.indexCount()};
}

double areaOf(const PhMesh3d &mesh) {
  const auto vertices = mesh.vertices();
  const auto indices = indicesOf(mesh);
  double twice = 0.0;
  for (size_t i = 0; i + 2 < indices.size(); i += 3) {
    const PhVector3f &a = vertices[indices[i]].position;
    twice += (vertices[indices[i + 1]].position - a)
                 .cross(vertices[indices[i + 2]].position - a)
                 .length();
  }
  return twice / 2.0;
}

// Leaves of 2 cm, four triangles each, that hang on nothing, in 2 m.
std::shared_ptr<PhMesh3d> leaves(int count) {
  std::mt19937 random(3);
  std::uniform_real_distribution<float> at(-1.0f, 1.0f);
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  for (int leaf = 0; leaf < count; ++leaf) {
    const PhVector3f center(at(random), at(random), at(random));
    const PhVector3f along =
        PhVector3f(at(random), at(random), at(random)).normalized();
    const PhVector3f aside =
        along.cross(PhVector3f(0.3f, 0.9f, 0.1f)).normalized();
    const PhVector3f normal = along.cross(aside);
    const auto first = static_cast<uint32_t>(vertices.size());
    for (int row = 0; row < 3; ++row)
      for (int side = 0; side < 2; ++side)
        vertices.push_back(
            {center + along * (0.01f * static_cast<float>(row - 1)) +
                 aside * (0.004f * static_cast<float>(side * 2 - 1)),
             normal, PhColor(1.0f, 1.0f, 1.0f, 1.0f),
             PhVector2f(static_cast<float>(side),
                        static_cast<float>(row) / 2.0f)});
    for (uint32_t row = 0; row < 2; ++row)
      for (uint32_t corner : {0u, 1u, 2u, 2u, 1u, 3u})
        indices.push_back(first + row * 2 + corner);
  }
  return made(vertices, indices);
}

// Twigs of 30 cm and 8 mm across, closed all round, that hang on nothing.
std::shared_ptr<PhMesh3d> twigs(int count) {
  std::mt19937 random(5);
  std::uniform_real_distribution<float> at(-1.0f, 1.0f);
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  constexpr uint32_t kRound = 6, kRows = 5;
  for (int twig = 0; twig < count; ++twig) {
    const PhVector3f center =
        PhVector3f(at(random), at(random), at(random)) * 2.0f;
    const PhVector3f along =
        PhVector3f(at(random), at(random), at(random)).normalized();
    const PhVector3f aside =
        along.cross(PhVector3f(0.3f, 0.9f, 0.1f)).normalized();
    const PhVector3f up = along.cross(aside);
    const auto first = static_cast<uint32_t>(vertices.size());
    for (uint32_t row = 0; row < kRows; ++row)
      for (uint32_t i = 0; i < kRound; ++i) {
        const float angle = 6.2831853f * static_cast<float>(i) / kRound;
        const PhVector3f out = aside * std::cos(angle) + up * std::sin(angle);
        const float t = static_cast<float>(row) / (kRows - 1) - 0.5f;
        vertices.push_back({center + along * (0.3f * t) +
                                aside * (0.1f * t * t) + out * 0.004f,
                            out, PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                            PhVector2f(static_cast<float>(i), t)});
      }
    for (uint32_t row = 0; row + 1 < kRows; ++row)
      for (uint32_t i = 0; i < kRound; ++i) {
        const uint32_t a = first + row * kRound + i;
        const uint32_t b = first + row * kRound + (i + 1) % kRound;
        for (uint32_t corner : {a, b, a + kRound, b, b + kRound, a + kRound})
          indices.push_back(corner);
      }
  }
  return made(vertices, indices);
}

} // namespace

TEST(PhMeshLevels, EachIsCoarserAndNoFurtherOffThanItSays) {
  const auto sphere = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 256, 128);
  const auto levels = phMakeMeshLevels(*sphere);
  ASSERT_GE(levels.size(), 3u);
  uint32_t before = sphere->indexCount();
  float error = 0.0f;
  for (const PhMeshLevel &level : levels) {
    EXPECT_LT(level.mesh->indexCount(), before / 2);
    EXPECT_GT(level.error, error);
    before = level.mesh->indexCount();
    error = level.error;
    const auto vertices = level.mesh->vertices();
    const auto indices = indicesOf(*level.mesh);
    float furthest = 0.0f;
    for (size_t i = 0; i < indices.size(); i += 3) {
      ASSERT_LT(std::max({indices[i], indices[i + 1], indices[i + 2]}),
                vertices.size());
      const PhVector3f middle =
          (vertices[indices[i]].position + vertices[indices[i + 1]].position +
           vertices[indices[i + 2]].position) *
          (1.0f / 3.0f);
      furthest = std::max(furthest, std::abs(middle.length() - 0.5f));
    }
    EXPECT_LE(furthest, error);
  }
}

// Each is thinner than the error long before the tree is small.
TEST(PhMeshLevels, LeavesStayAsMuch) {
  const auto tree = leaves(5000);
  const auto levels = phMakeMeshLevels(*tree);
  ASSERT_GE(levels.size(), 2u);
  EXPECT_LT(levels.back().mesh->indexCount(), tree->indexCount() / 10);
  for (const PhMeshLevel &level : levels)
    EXPECT_NEAR(areaOf(*level.mesh) / areaOf(*tree), 1.0, 0.2)
        << level.mesh->indexCount() / 3 << " triangles";
}

// Of closed ones the surface is four times what they cover. They get fewer, and
// those that stay wider but hardly longer, and may be seen from all sides.
TEST(PhMeshLevels, TwigsStayAsMuch) {
  const auto bush = twigs(3000);
  const auto levels = phMakeMeshLevels(*bush);
  ASSERT_GE(levels.size(), 3u);
  EXPECT_LT(levels.back().mesh->indexCount(), bush->indexCount() / 50);
  float before = 0.0f;
  for (const PhMeshLevel &level : levels) {
    const auto vertices = level.mesh->vertices();
    const auto indices = indicesOf(*level.mesh);
    EXPECT_GT(level.error, before);
    before = level.error;
    // Before each is one of four triangles, what is lost is in the error.
    if (indices.size() / 3 > 4 * 3000)
      continue;
    EXPECT_NEAR(areaOf(*level.mesh) / areaOf(*bush), 1.0, 0.25)
        << indices.size() / 3 << " triangles";
    size_t away = 0;
    for (size_t i = 0; i < indices.size(); i += 3) {
      const auto &a = vertices[indices[i]];
      const auto &b = vertices[indices[i + 1]];
      const auto &c = vertices[indices[i + 2]];
      const PhVector3f front =
          (b.position - a.position).cross(c.position - a.position);
      away += !(front.dot(a.normal + b.normal + c.normal) > 0.0f);
    }
    // Three normals may well come to nothing.
    EXPECT_LE(away, indices.size() / 300);
  }
}

TEST(PhMeshLevels, KeepsTheSlotsAndTheSecondTexCoords) {
  auto sphere = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 128, 64);
  sphere->clearSubMeshes();
  const uint32_t half = sphere->indexCount() / 6 * 3;
  sphere->addSubMesh({0, half, 0, 4});
  sphere->addSubMesh({half, sphere->indexCount() - half, 0, 2});
  std::vector<PhVector2f> second;
  for (const auto &vertex : sphere->vertices())
    second.emplace_back(vertex.position.x(), vertex.position.y());
  sphere->setSecondTexCoords(second);

  const auto levels = phMakeMeshLevels(*sphere);
  ASSERT_FALSE(levels.empty());
  for (const PhMeshLevel &level : levels) {
    const auto &parts = level.mesh->subMeshes();
    ASSERT_EQ(parts.size(), 2u);
    EXPECT_EQ(parts[0].materialSlotIndex, 4u);
    EXPECT_EQ(parts[1].materialSlotIndex, 2u);
    EXPECT_EQ(parts[1].firstIndex, parts[0].indexCount);
    EXPECT_EQ(parts[0].indexCount + parts[1].indexCount,
              level.mesh->indexCount());
    ASSERT_TRUE(level.mesh->hasSecondTexCoords());
    for (size_t i = 0; i < level.mesh->vertexCount(); ++i) {
      const auto &vertex = level.mesh->vertices()[i];
      EXPECT_EQ(level.mesh->secondTexCoords()[i],
                PhVector2f(vertex.position.x(), vertex.position.y()));
    }
  }
}

TEST(PhMeshLevels, NoneWhereThereIsNothingToGainOrNobodyWantsThem) {
  EXPECT_TRUE(phMakeMeshLevels(PhMesh3d()).empty());
  EXPECT_TRUE(phMakeMeshLevels(*PhPrimitiveMesh3d::makeBoxGeometry()).empty());
  const auto sphere = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 128, 64);
  EXPECT_TRUE(phMakeMeshLevels(*sphere, [] { return false; }).empty());
  sphere->setTopology(PhMesh3d::Topology::Lines);
  EXPECT_TRUE(phMakeMeshLevels(*sphere).empty());
}