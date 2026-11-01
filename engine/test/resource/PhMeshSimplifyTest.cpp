#include <PhCollisionShapeResource.hpp>
#include <PhMesh3d.hpp>
#include <PhMesh3dResource.hpp>
#include <PhMeshSimplify.hpp>
#include <PhPrimitiveMesh3d.hpp>
#include <PhRef.hpp>
#include <array>
#include <cmath>
#include <functional>
#include <gtest/gtest.h>
#include <set>
#include <vector>

namespace {

// A sphere finer than any solver wants: ~65k triangles.
std::shared_ptr<PhMesh3dResource> denseSphere() {
  return std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 256, 128));
}

uint32_t triangles(const PhMesh3d &mesh) { return mesh.getIndexCount() / 3; }

const PhMesh3d::Vertex *verticesOf(const PhMesh3d &mesh) {
  return reinterpret_cast<const PhMesh3d::Vertex *>(
      mesh.getVertexData().data());
}

// As an STL arrives: every triangle with corners of its own and its face's
// normal, so no two triangles share a vertex. `slotOf` assigns each triangle
// its material.
std::shared_ptr<PhMesh3d>
flatShaded(const std::vector<std::array<PhVector3f, 3>> &faces,
           const std::function<uint32_t(size_t)> &slotOf = {}) {
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<PhMesh3d::PhSubMesh3d> subMeshes;
  for (size_t f = 0; f < faces.size(); ++f) {
    const auto &[a, b, c] = faces[f];
    const PhVector3f n = (b - a).cross(c - a).normalized();
    for (const auto &p : faces[f]) {
      indices.push_back(static_cast<uint32_t>(vertices.size()));
      vertices.push_back(
          {p, n, PhColor(1.0f, 1.0f, 1.0f, 1.0f), PhVector2f::Zero()});
    }
    const uint32_t slot = slotOf ? slotOf(f) : 0u;
    if (subMeshes.empty() || subMeshes.back().materialSlotIndex != slot)
      subMeshes.push_back({static_cast<uint32_t>(f * 3), 0, 0, slot});
    subMeshes.back().indexCount += 3;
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
  for (const auto &sub : subMeshes)
    mesh->addSubMesh(sub);
  return mesh;
}

// A square of n x n quads on y = 0, facing +y.
std::vector<std::array<PhVector3f, 3>> grid(int n) {
  std::vector<std::array<PhVector3f, 3>> faces;
  for (int i = 0; i < n; ++i)
    for (int j = 0; j < n; ++j) {
      const float x0 = float(i) / n, x1 = float(i + 1) / n;
      const float z0 = float(j) / n, z1 = float(j + 1) / n;
      faces.push_back({PhVector3f(x0, 0, z0), PhVector3f(x0, 0, z1),
                       PhVector3f(x1, 0, z1)});
      faces.push_back({PhVector3f(x0, 0, z0), PhVector3f(x1, 0, z1),
                       PhVector3f(x1, 0, z0)});
    }
  return faces;
}

} // namespace

TEST(PhMeshSimplify, KeepsTheShapeWithAFractionOfTheTriangles) {
  const std::shared_ptr<const PhMesh3d> source = denseSphere()->getMesh();
  constexpr float kError = 0.0005f;
  const auto simplified = phSimplifyCollisionMesh(source, kError);
  ASSERT_TRUE(simplified);
  ASSERT_NE(simplified, source);
  EXPECT_LE(triangles(*simplified), 4096u);
  EXPECT_LT(triangles(*simplified), triangles(*source) / 10);

  // Every point still on the surface, within the error (and the sphere's own
  // faceting, which the error is measured against).
  const auto *vertices = reinterpret_cast<const PhMesh3d::Vertex *>(
      simplified->getVertexData().data());
  for (uint32_t i = 0; i < simplified->getVertexCount(); ++i)
    EXPECT_NEAR(vertices[i].position.length(), 0.5f, 0.002f);
  const PhAABB &bounds = simplified->getLocalBounds();
  EXPECT_NEAR(bounds.max.x() - bounds.min.x(), 1.0f, 0.005f);
  EXPECT_NEAR(bounds.max.y() - bounds.min.y(), 1.0f, 0.005f);
}

TEST(PhMeshSimplify, LeavesAloneWhatThereIsNothingToGainFrom) {
  const std::shared_ptr<const PhMesh3d> dense = denseSphere()->getMesh();
  EXPECT_EQ(phSimplifyCollisionMesh(dense, 0.0f), dense) << "error 0 is off";
  const std::shared_ptr<const PhMesh3d> box =
      std::make_shared<PhMesh3dResource>(PhPrimitiveMesh3d::makeBoxGeometry())
          ->getMesh();
  EXPECT_EQ(phSimplifyCollisionMesh(box, 0.0005f), box) << "already small";
}

// An STL's flat surface, a corner per face: welded, it is two triangles.
TEST(PhMeshSimplify, AFlatShadedSurfaceCollapsesOnceItsCornersAreWelded) {
  const std::shared_ptr<PhMesh3d> plane = flatShaded(grid(16));
  const auto simplified = phSimplifyRenderMesh(plane, 0.001f);
  ASSERT_NE(simplified, plane);
  EXPECT_LE(triangles(*simplified), 4u) << "from " << triangles(*plane);
  const auto *v = verticesOf(*simplified);
  for (uint32_t i = 0; i < simplified->getVertexCount(); ++i)
    EXPECT_TRUE(v[i].normal.isApprox(PhVector3f(0, 1, 0), 1e-4f));
  const PhAABB &bounds = simplified->getLocalBounds();
  EXPECT_NEAR(bounds.max.x() - bounds.min.x(), 1.0f, 1e-5f);
  EXPECT_NEAR(bounds.max.z() - bounds.min.z(), 1.0f, 1e-5f);
}

// A cube's edges bend 90 degrees: past the crease, so they stay sharp.
TEST(PhMeshSimplify, EdgesSharperThanTheCreaseStaySharp) {
  std::vector<std::array<PhVector3f, 3>> faces;
  // Six faces of the unit cube, each a fine grid turned into place facing
  // out: a grid's normal is (its z) x (its x), and each turn keeps that out.
  const auto place = [&](const std::function<PhVector3f(PhVector3f)> &to) {
    for (const auto &f : grid(8))
      faces.push_back({to(f[0]), to(f[1]), to(f[2])});
  };
  place([](PhVector3f p) { return PhVector3f(p.x(), 1, p.z()); });     // +y
  place([](PhVector3f p) { return PhVector3f(p.x(), 0, 1 - p.z()); }); // -y
  place([](PhVector3f p) { return PhVector3f(1, p.z(), p.x()); });     // +x
  place([](PhVector3f p) { return PhVector3f(0, p.x(), p.z()); });     // -x
  place([](PhVector3f p) { return PhVector3f(p.z(), p.x(), 1); });     // +z
  place([](PhVector3f p) { return PhVector3f(1 - p.z(), p.x(), 0); }); // -z
  const std::shared_ptr<PhMesh3d> cube = flatShaded(faces);
  const auto simplified = phSimplifyRenderMesh(cube, 0.001f);
  ASSERT_NE(simplified, cube);
  EXPECT_LE(triangles(*simplified), 24u) << "from " << triangles(*cube);
  const auto *v = verticesOf(*simplified);
  for (uint32_t i = 0; i < simplified->getVertexCount(); ++i) {
    const PhVector3f n = v[i].normal;
    const float largest =
        std::max({std::abs(n.x()), std::abs(n.y()), std::abs(n.z())});
    EXPECT_NEAR(largest, 1.0f, 1e-4f) << "a face's own normal, not averaged";
  }
}

// The sphere's points, as an untextured export (STL) has them: nothing but
// position tells its corners apart.
std::shared_ptr<PhMesh3d> withoutTexture(const PhMesh3d &mesh) {
  std::vector<PhMesh3d::Vertex> vertices(
      verticesOf(mesh), verticesOf(mesh) + mesh.getVertexCount());
  for (auto &v : vertices)
    v.texCoord = PhVector2f::Zero();
  auto out = std::make_shared<PhMesh3d>();
  out->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      mesh.getVertexCount());
  out->setIndexData(mesh.getIndexData(), mesh.getIndexCount());
  for (const auto &sub : mesh.getSubMeshes())
    out->addSubMesh(sub);
  return out;
}

// How a sphere's normals point: the worst, and the share nearly radial.
struct Alignment {
  float worst = 1.0f;
  float radialShare = 0.0f;
};

Alignment alignmentOf(const PhMesh3d &mesh) {
  const auto *v = verticesOf(mesh);
  Alignment out;
  uint32_t radial = 0;
  for (uint32_t i = 0; i < mesh.getVertexCount(); ++i) {
    const float a = v[i].normal.dot(v[i].position.normalized());
    out.worst = std::min(out.worst, a);
    radial += a > 0.98f ? 1 : 0;
  }
  out.radialShare = float(radial) / float(mesh.getVertexCount());
  return out;
}

// Smooth, and facing out. A UV sphere's poles are where its finest slivers
// all meet in one point; there alone a few normals lean, never inward.
TEST(PhMeshSimplify, CurvedSurfacesComeOutSmooth) {
  const auto sphere = withoutTexture(*denseSphere()->getMesh());
  const auto simplified = phSimplifyRenderMesh(sphere, 0.0005f);
  ASSERT_NE(simplified, sphere);
  EXPECT_LT(triangles(*simplified), triangles(*sphere) / 4);
  const Alignment alignment = alignmentOf(*simplified);
  EXPECT_GT(alignment.worst, 0.2f) << "nothing turned in or on edge";
  EXPECT_GT(alignment.radialShare, 0.98f);
}

// Every corner leans toward its own face: one turned past it shades its
// triangle dark. A CAD part's slivers and narrow fillets are where that goes
// wrong.
TEST(PhMeshSimplify, NoCornerFacesAwayFromItsTriangle) {
  for (const bool textured : {false, true}) {
    const std::shared_ptr<PhMesh3d> sphere =
        textured ? denseSphere()->getMesh()
                 : withoutTexture(*denseSphere()->getMesh());
    const auto simplified = phSimplifyRenderMesh(sphere, 0.0005f);
    const auto *v = verticesOf(*simplified);
    const auto *index =
        reinterpret_cast<const uint32_t *>(simplified->getIndexData().data());
    for (uint32_t t = 0; t + 2 < simplified->getIndexCount(); t += 3) {
      const PhVector3f a = v[index[t]].position;
      const PhVector3f face = (v[index[t + 1]].position - a)
                                  .cross(v[index[t + 2]].position - a)
                                  .normalized();
      for (uint32_t k = 0; k < 3; ++k)
        ASSERT_GT(face.dot(v[index[t + k]].normal), 0.0f)
            << (textured ? "textured" : "untextured") << ", triangle " << t / 3;
    }
  }
}

// The same with its texture: corners split along the seam and at the poles,
// each its own coordinate, which the simplifier must leave where they are.
TEST(PhMeshSimplify, TextureSeamsKeepTheSurfaceFacingOut) {
  const std::shared_ptr<PhMesh3d> sphere = denseSphere()->getMesh();
  const auto simplified = phSimplifyRenderMesh(sphere, 0.0005f);
  ASSERT_NE(simplified, sphere);
  EXPECT_LT(triangles(*simplified), triangles(*sphere) / 4);
  const Alignment alignment = alignmentOf(*simplified);
  EXPECT_GT(alignment.worst, 0.2f);
  EXPECT_GT(alignment.radialShare, 0.98f);
}

TEST(PhMeshSimplify, EachMaterialKeepsItsSlot) {
  // Two halves of the square, in two materials.
  const auto faces = grid(16);
  const std::shared_ptr<PhMesh3d> plane = flatShaded(
      faces, [&](size_t f) { return faces[f][0].x() < 0.5f ? 0u : 1u; });
  const auto simplified = phSimplifyRenderMesh(plane, 0.001f);
  ASSERT_NE(simplified, plane);
  std::set<uint32_t> slots;
  for (const auto &sub : simplified->getSubMeshes())
    slots.insert(sub.materialSlotIndex);
  EXPECT_EQ(slots, (std::set<uint32_t>{0u, 1u}));
  // Sealed where they meet: both still reach the middle.
  const auto *v = verticesOf(*simplified);
  const auto *index =
      reinterpret_cast<const uint32_t *>(simplified->getIndexData().data());
  for (const auto &sub : simplified->getSubMeshes()) {
    float nearest = 1.0f;
    for (uint32_t i = sub.firstIndex; i < sub.firstIndex + sub.indexCount; ++i)
      nearest = std::min(nearest, std::abs(v[index[i]].position.x() - 0.5f));
    EXPECT_LT(nearest, 1e-5f) << "slot " << sub.materialSlotIndex;
  }
}

TEST(PhMeshSimplify, AShapeCollidesWithItsSimplifiedMeshOnceMade) {
  PhCollisionShapeResource shape;
  shape.setShapeType(PhCollisionShapeType::ConvexHull);
  auto sphere = denseSphere();
  shape.setMesh(PhSharedRef<PhMesh3dResource>(sphere));
  EXPECT_EQ(shape.getCollisionMesh(), sphere->getMesh())
      << "no error asked for: the mesh as it is";

  shape.setSimplifyError(0.0005f);
  const auto first = shape.getCollisionMesh();
  ASSERT_TRUE(first);
  EXPECT_LT(triangles(*first), triangles(*sphere->getMesh()));
  EXPECT_EQ(shape.getCollisionMesh(), first) << "made once";

  shape.setSimplifyError(0.005f);
  EXPECT_NE(shape.getCollisionMesh(), first) << "remade for a new error";
}
