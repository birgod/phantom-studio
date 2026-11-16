#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>

#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

void expectNonEmpty(const std::shared_ptr<PhMesh3d> &mesh) {
  ASSERT_NE(mesh, nullptr);
  EXPECT_GT(mesh->getVertexCount(), 0u);
  EXPECT_GT(mesh->getIndexCount(), 0u);
  EXPECT_EQ(mesh->getIndexCount() % 3u, 0u);
  EXPECT_TRUE(mesh->getLocalBounds().isValid());
}

} // namespace

TEST(PhPrimitiveMesh3dTest, AllGeneratorsProduceValidMeshes) {
  expectNonEmpty(PhPrimitiveMesh3d::makeBoxGeometry());
  expectNonEmpty(PhPrimitiveMesh3d::makePlaneGeometry());
  expectNonEmpty(PhPrimitiveMesh3d::makeSphereGeometry());
  expectNonEmpty(PhPrimitiveMesh3d::makeCylinderGeometry());
  expectNonEmpty(PhPrimitiveMesh3d::makeConeGeometry());
  expectNonEmpty(PhPrimitiveMesh3d::makeTorusGeometry());
  expectNonEmpty(PhPrimitiveMesh3d::makeCapsuleGeometry());
  expectNonEmpty(PhPrimitiveMesh3d::makeEllipsoidGeometry());
}

TEST(PhPrimitiveMesh3dTest, CapsuleBoundsSpanCylinderPlusHemispheres) {
  const float radius = 0.3f, height = 1.0f;
  auto capsule = PhPrimitiveMesh3d::makeCapsuleGeometry(radius, height);
  const PhAABB &b = capsule->getLocalBounds();
  // Total height = straight section + two hemispherical caps.
  const float expectedHalfY = height * 0.5f + radius;
  EXPECT_NEAR(b.max.y(), expectedHalfY, 1e-3f);
  EXPECT_NEAR(b.min.y(), -expectedHalfY, 1e-3f);
  EXPECT_NEAR(b.max.x(), radius, 1e-3f);
  EXPECT_NEAR(b.max.z(), radius, 1e-3f);
}

TEST(PhPrimitiveMesh3dTest, EllipsoidBoundsMatchPerAxisRadii) {
  auto ellipsoid = PhPrimitiveMesh3d::makeEllipsoidGeometry(0.5f, 0.25f, 0.75f);
  const PhAABB &b = ellipsoid->getLocalBounds();
  EXPECT_NEAR(b.max.x(), 0.5f, 1e-3f);
  EXPECT_NEAR(b.max.y(), 0.25f, 1e-3f);
  EXPECT_NEAR(b.max.z(), 0.75f, 1e-3f);
}

// The engine is left handed (Y up, Z forward, X right -- SDL GPU's own), and a
// front face is wound clockwise. Every primitive has to be both:
//
// - **Wound to face out.** (b - a) x (c - a) points the way the normals do.
// - **Textured the way it reads from outside.** A picture is not a mirror
//   image of itself: with u to the right and v down the image, left handed,
//   dP/du x dP/dv points out of the surface. The generators were written right
//   handed, which wound them right but laid every texture down mirrored -- a
//   movie on a box read backwards from every side.
TEST(PhPrimitiveMesh3dTest, EveryFaceIsWoundOutAndTexturedTheRightWayRound) {
  const std::vector<std::pair<std::string, std::shared_ptr<PhMesh3d>>> meshes{
      {"box", PhPrimitiveMesh3d::makeBoxGeometry()},
      {"plane", PhPrimitiveMesh3d::makePlaneGeometry()},
      {"quad", PhPrimitiveMesh3d::makeQuadGeometry()},
      {"sphere", PhPrimitiveMesh3d::makeSphereGeometry()},
      {"cylinder", PhPrimitiveMesh3d::makeCylinderGeometry()},
      {"cone", PhPrimitiveMesh3d::makeConeGeometry()},
      {"torus", PhPrimitiveMesh3d::makeTorusGeometry()},
      {"capsule", PhPrimitiveMesh3d::makeCapsuleGeometry()},
      {"ellipsoid", PhPrimitiveMesh3d::makeEllipsoidGeometry()},
  };
  for (const auto &[name, mesh] : meshes) {
    std::vector<PhMesh3d::Vertex> vertices(mesh->getVertexCount());
    std::memcpy(vertices.data(), mesh->getVertexData().data(),
                vertices.size() * sizeof(PhMesh3d::Vertex));
    std::vector<uint32_t> indices(mesh->getIndexCount());
    std::memcpy(indices.data(), mesh->getIndexData().data(),
                indices.size() * sizeof(uint32_t));

    int checked = 0, inward = 0, mirrored = 0;
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
      const auto &a = vertices[indices[i]];
      const auto &b = vertices[indices[i + 1]];
      const auto &c = vertices[indices[i + 2]];
      const PhVector3f e1 = b.position - a.position;
      const PhVector3f e2 = c.position - a.position;
      const PhVector3f face = e1.cross(e2);
      if (face.norm() < 1e-7f)
        continue; // a degenerate triangle at a pole has no side
      const PhVector3f normal = a.normal + b.normal + c.normal;
      const float du1 = b.texCoord.x() - a.texCoord.x();
      const float dv1 = b.texCoord.y() - a.texCoord.y();
      const float du2 = c.texCoord.x() - a.texCoord.x();
      const float dv2 = c.texCoord.y() - a.texCoord.y();
      const float det = du1 * dv2 - du2 * dv1;
      if (std::abs(det) < 1e-9f)
        continue; // collapsed in texture space (a cap's centre fan)
      const PhVector3f dPdu = (e1 * dv2 - e2 * dv1) / det;
      const PhVector3f dPdv = (e2 * du1 - e1 * du2) / det;
      ++checked;
      if (face.dot(normal) <= 0.0f)
        ++inward;
      if (dPdu.cross(dPdv).dot(normal) <= 0.0f)
        ++mirrored;
    }
    EXPECT_GT(checked, 0) << name;
    EXPECT_EQ(inward, 0) << name << ": faces wound inward";
    EXPECT_EQ(mirrored, 0) << name << ": " << mirrored << " of " << checked
                           << " faces show their texture mirrored";
  }
}

// Where a round shape closes on itself -- the texture seam (u = 0 and u = 1)
// and a pole (v = 0 or 1, every column on one point) -- the corners must be
// the same position to the bit. In float sin(pi) and sin(2 pi) are not 0; left
// as they come, the bottom pole was a ring of points a hair apart and the seam
// two columns that never met, and whatever welds by position (the simplifier,
// a collider) saw the surface torn there.
TEST(PhPrimitiveMesh3dTest, SeamsAndPolesCloseExactly) {
  const std::vector<std::pair<std::string, std::shared_ptr<PhMesh3d>>> meshes =
      {
          {"sphere", PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 64, 32)},
          {"ellipsoid", PhPrimitiveMesh3d::makeEllipsoidGeometry()},
          {"capsule", PhPrimitiveMesh3d::makeCapsuleGeometry()},
          {"torus", PhPrimitiveMesh3d::makeTorusGeometry()},
  };
  for (const auto &[name, mesh] : meshes) {
    std::vector<PhMesh3d::Vertex> vertices(mesh->getVertexCount());
    std::memcpy(vertices.data(), mesh->getVertexData().data(),
                vertices.size() * sizeof(PhMesh3d::Vertex));
    int seams = 0;
    for (const auto &a : vertices) {
      if (a.texCoord.x() != 0.0f)
        continue;
      for (const auto &b : vertices)
        if (b.texCoord.x() == 1.0f && b.texCoord.y() == a.texCoord.y()) {
          EXPECT_EQ(a.position, b.position)
              << name << " seam at v " << a.texCoord.y();
          ++seams;
        }
    }
    EXPECT_GT(seams, 0) << name;
    if (name == "torus")
      continue; // no poles
    for (const float v : {0.0f, 1.0f}) {
      const PhMesh3d::Vertex *first = nullptr;
      for (const auto &vertex : vertices)
        if (vertex.texCoord.y() == v) {
          if (!first)
            first = &vertex;
          EXPECT_EQ(vertex.position, first->position)
              << name << " pole at v " << v;
        }
      EXPECT_NE(first, nullptr) << name;
    }
  }
}
