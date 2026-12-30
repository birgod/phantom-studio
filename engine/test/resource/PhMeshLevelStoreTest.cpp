#include <codec/3d/PhMeshLevelStore.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhMeshLevels.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <os/PhFile.hpp>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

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

} // namespace

TEST(PhMeshLevelStore, WhatIsKeptIsReadAsItWas) {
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

  const std::string key = phMeshLevelsKey(*sphere);
  EXPECT_FALSE(phReadMeshLevels(key));
  phKeepMeshLevels(key, levels);
  const auto read = phReadMeshLevels(key);
  ASSERT_TRUE(read);
  ASSERT_EQ(read->size(), levels.size());
  for (size_t i = 0; i < levels.size(); ++i) {
    const PhMesh3d &was = *levels[i].mesh;
    const PhMesh3d &is = *(*read)[i].mesh;
    EXPECT_EQ((*read)[i].error, levels[i].error);
    ASSERT_EQ(is.vertexCount(), was.vertexCount());
    ASSERT_EQ(is.indexCount(), was.indexCount());
    EXPECT_EQ(std::memcmp(is.vertexData().data(), was.vertexData().data(),
                          was.vertexData().size()),
              0);
    EXPECT_EQ(is.secondTexCoords(), was.secondTexCoords());
    ASSERT_EQ(is.subMeshes().size(), was.subMeshes().size());
    EXPECT_EQ(is.subMeshes()[1].firstIndex, was.subMeshes()[1].firstIndex);
    EXPECT_EQ(is.subMeshes()[1].materialSlotIndex, 2u);
    // The same triangles, each of which may begin with another corner.
    const auto before = indicesOf(was);
    const auto after = indicesOf(is);
    bool isSame = true;
    for (size_t at = 0; at < before.size(); at += 3)
      isSame = isSame &&
               std::is_permutation(before.begin() + at, before.begin() + at + 3,
                                   after.begin() + at);
    EXPECT_TRUE(isSame);
    EXPECT_NEAR(areaOf(is), areaOf(was), 1e-6);
  }
}

TEST(PhMeshLevelStore, ThePlacesOfALargeOneAreKeptToo) {
  const auto sphere = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 512, 128);
  const auto levels = phMakeMeshLevels(*sphere);
  ASSERT_FALSE(levels.empty());
  ASSERT_FALSE(levels[0].regions.empty());
  const std::string key = phMeshLevelsKey(*sphere);
  phKeepMeshLevels(key, levels);
  const auto read = phReadMeshLevels(key);
  ASSERT_TRUE(read);
  ASSERT_EQ(read->size(), levels.size());
  EXPECT_TRUE((*read)[0].mesh->vertexData().empty());
  EXPECT_EQ((*read)[0].mesh->vertexCount(), sphere->vertexCount());
  EXPECT_NEAR(areaOf(*(*read)[1].mesh), areaOf(*levels[1].mesh), 1e-6);
  for (size_t i = 0; i < levels.size(); ++i) {
    EXPECT_EQ((*read)[i].mesh->indexCount(), levels[i].mesh->indexCount());
    EXPECT_TRUE(std::ranges::equal(
        (*read)[i].regions, levels[i].regions,
        [](const PhMeshRegion &a, const PhMeshRegion &b) {
          return a.place == b.place && a.subMesh == b.subMesh &&
                 a.firstIndex == b.firstIndex && a.indexCount == b.indexCount;
        }));
  }
}

// So that it is not tried again each time.
TEST(PhMeshLevelStore, ThatThereAreNoneIsKeptToo) {
  const auto cube = PhPrimitiveMesh3d::makeBoxGeometry();
  const std::string key = phMeshLevelsKey(*cube);
  phKeepMeshLevels(key, {});
  const auto read = phReadMeshLevels(key);
  ASSERT_TRUE(read);
  EXPECT_TRUE(read->empty());
}

TEST(PhMeshLevelStore, AChangedMeshHasAnotherKey) {
  const auto sphere = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 32, 16);
  const std::string key = phMeshLevelsKey(*sphere);
  EXPECT_EQ(phMeshLevelsKey(PhMesh3d(*sphere)), key);
  PhMesh3d moved = *sphere;
  PhByteArray bytes = moved.vertexData();
  bytes[bytes.size() - 1] ^= 1;
  moved.setVertexData(std::move(bytes), moved.vertexCount());
  EXPECT_NE(phMeshLevelsKey(moved), key);
  PhMesh3d other = *sphere;
  other.addSubMesh({0, other.indexCount(), 0, 1});
  EXPECT_NE(phMeshLevelsKey(other), key);
}

TEST(PhMeshLevelStore, OneThatIsDamagedIsNotTaken) {
  const auto sphere = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 128, 64);
  const std::string key = phMeshLevelsKey(*sphere);
  phKeepMeshLevels(key, phMakeMeshLevels(*sphere));
  ASSERT_TRUE(phReadMeshLevels(key));
  const std::string path = "cache://mesh-levels/v3/" + key;
  std::string bytes;
  {
    PhFile file(path);
    ASSERT_TRUE(file.open(PhFile::ReadOnly));
    bytes = file.readAll();
  }
  const auto write = [&](const std::string &what) {
    PhFile file(path);
    ASSERT_TRUE(file.open(PhFile::WriteOnly | PhFile::Truncate));
    ASSERT_TRUE(file.write(what));
  };
  std::string wrong = bytes;
  wrong[wrong.size() / 2] ^= 0x10;
  write(wrong);
  EXPECT_FALSE(phReadMeshLevels(key));
  write(bytes.substr(0, bytes.size() / 2));
  EXPECT_FALSE(phReadMeshLevels(key));
  write("");
  EXPECT_FALSE(phReadMeshLevels(key));
  write(bytes);
  EXPECT_TRUE(phReadMeshLevels(key));
}
