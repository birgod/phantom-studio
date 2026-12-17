#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhRef.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>

#include <gtest/gtest.h>

namespace {

uint32_t triangles(const PhMesh3d &mesh) { return mesh.indexCount() / 3; }

} // namespace

TEST(PhCollisionShapeResource, CollidesWithItsSimplifiedMeshOnceMade) {
  PhCollisionShapeResource shape;
  shape.setShapeType(PhCollisionShapeType::ConvexHull);
  // A sphere finer than any solver wants: ~65k triangles.
  auto sphere = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 256, 128));
  shape.setMesh(PhRef<PhMesh3dResource>(sphere));
  EXPECT_EQ(shape.collisionMesh(), sphere->mesh())
      << "no error asked for: the mesh as it is";

  shape.setSimplifyError(0.0005f);
  const auto first = shape.collisionMesh();
  ASSERT_TRUE(first);
  EXPECT_LT(triangles(*first), triangles(*sphere->mesh()));
  EXPECT_EQ(shape.collisionMesh(), first) << "made once";

  shape.setSimplifyError(0.005f);
  EXPECT_NE(shape.collisionMesh(), first) << "remade for a new error";
}
