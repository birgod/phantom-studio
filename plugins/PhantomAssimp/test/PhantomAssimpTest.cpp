#include <asset/PhAssetTypeDesc.hpp>
#include <codec/PhCodecs.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include "PhAssimpCodec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

// A unit right triangle in the XY plane (Z up in the file), facing +Z.
constexpr const char *AsciiTriangle = R"(solid tri
facet normal 0 0 1
  outer loop
    vertex 0 0 0
    vertex 10 0 0
    vertex 0 20 0
  endloop
endfacet
endsolid tri
)";

// Two facets of a tetrahedron-ish shape in binary STL.
std::string binaryStl() {
  std::string data(80, '\0');
  const uint32_t count = 2;
  data.append(reinterpret_cast<const char *>(&count), sizeof(count));
  const auto facet = [&data](const float values[12]) {
    data.append(reinterpret_cast<const char *>(values), 12 * sizeof(float));
    data.append(2, '\0');
  };
  const float a[12] = {0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0};
  const float b[12] = {0, 0, -1, 0, 0, 0, 0, 1, 0, 1, 0, 0};
  facet(a);
  facet(b);
  return data;
}

class TempFile {
public:
  TempFile(const std::string &name, const std::string &contents)
      : _path(fs::temp_directory_path() / name) {
    std::ofstream(_path, std::ios::binary) << contents;
  }
  ~TempFile() {
    std::error_code error;
    fs::remove(_path, error);
  }
  std::string path() const { return _path.string(); }

private:
  fs::path _path;
};

size_t triangleCount(const Ph3dDecodeResult &result) {
  size_t triangles = 0;
  for (const auto &primitive : result.primitives)
    if (primitive.mesh.topology == Ph3dDecodeTopology::Triangles)
      triangles += primitive.mesh.indices.size() / 3;
  return triangles;
}

} // namespace

TEST(PhAssimpCodecTest, ClaimsStlForTheSceneContainer) {
  const auto &extensions = PhAssimpCodec().extensions();
  EXPECT_NE(std::ranges::find(extensions, "stl"), extensions.end());
  EXPECT_NE(Ph3dCodecForExtension("STL"), nullptr);
  EXPECT_EQ(PhAssetTypes::typeForExtension("stl"), "SceneContainer3dResource");
}

TEST(PhAssimpCodecTest, LeavesTheEnginesOwnFormatsAlone) {
  const auto &extensions = PhAssimpCodec().extensions();
  for (const char *own : {"gltf", "glb", "fbx", "obj", "ply", "dxf", "stp"})
    EXPECT_EQ(std::ranges::find(extensions, own), extensions.end()) << own;
}

TEST(PhAssimpCodecTest, ReadsAsciiStlInMillimetresWithYUp) {
  TempFile file("phantom_assimp_ascii.stl", AsciiTriangle);
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhAssimpCodec().decode(file.path(), result));
  ASSERT_EQ(triangleCount(result), 1u);

  const auto &mesh = result.primitives.front().mesh;
  float maxX = 0.0f, maxZ = 0.0f;
  for (const auto &vertex : mesh.vertices) {
    maxX = std::max(maxX, vertex.position.x());
    maxZ = std::max(maxZ, vertex.position.z());
    // The file's XY plane is the ground, so every point sits at y = 0.
    EXPECT_NEAR(vertex.position.y(), 0.0f, 1e-6f);
    // Facing file +Z is facing engine +Y.
    EXPECT_NEAR(vertex.normal.y(), 1.0f, 1e-4f);
  }
  EXPECT_NEAR(maxX, 0.010f, 1e-6f); // 10 mm
  // Left handed: file +Y (away from a CAD front view) is engine +Z (away
  // from the Front view), so the Top view shows the file's plan unmirrored.
  EXPECT_NEAR(maxZ, 0.020f, 1e-6f);

  // Still facing out: the engine's front faces wind clockwise, which in its
  // left-handed frame is (b - a) x (c - a) along the normal.
  const auto &a = mesh.vertices[mesh.indices[0]];
  const auto &b = mesh.vertices[mesh.indices[1]];
  const auto &c = mesh.vertices[mesh.indices[2]];
  EXPECT_GT(
      (b.position - a.position).cross(c.position - a.position).dot(a.normal),
      0.0f);
}

TEST(PhAssimpCodecTest, ReadsBinaryStl) {
  TempFile file("phantom_assimp_binary.stl", binaryStl());
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhAssimpCodec().decode(file.path(), result));
  EXPECT_EQ(triangleCount(result), 2u);
}

TEST(PhAssimpCodecTest, UnitScaleAndRecenterAreParams) {
  TempFile file("phantom_assimp_params.stl", AsciiTriangle);
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhAssimpCodec().decode(
      file.path(), result,
      {{"unitScale", PhVariant(1.0)}, {"recenter", PhVariant(true)}}));
  float lo = 1e9f, hi = -1e9f;
  for (const auto &vertex : result.primitives.front().mesh.vertices) {
    lo = std::min(lo, vertex.position.x());
    hi = std::max(hi, vertex.position.x());
  }
  EXPECT_NEAR(hi - lo, 10.0f, 1e-5f);
  EXPECT_NEAR((hi + lo) * 0.5f, 0.0f, 1e-5f);
}

TEST(PhAssimpCodecTest, TheContainerPublishesATriangleMesh) {
  TempFile file("phantom_assimp_container.stl", AsciiTriangle);
  PhSceneContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(file.path()));
  ASSERT_EQ(container.getPrimitiveCount(), 1u);
  const auto mesh = container.getMesh(container.getPrimitives().front().meshId);
  ASSERT_NE(mesh, nullptr);
  EXPECT_EQ(mesh->getTopology(), PhMesh3d::Topology::Triangles);
  EXPECT_EQ(mesh->getIndexCount(), 3u);
  EXPECT_NE(container.getMaterial(container.getPrimitives().front().materialId),
            nullptr);
}

TEST(PhAssimpCodecTest, AFileThatIsNotStlFailsCleanly) {
  TempFile file("phantom_assimp_garbage.stl", "not a mesh");
  Ph3dDecodeResult result;
  EXPECT_FALSE(PhAssimpCodec().decode(file.path(), result));
}
