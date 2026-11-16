#include <reflection/PhBaseClassInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPrimitiveMeshResources.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {

template <typename T> std::shared_ptr<T> makeLoaded() {
  auto res = std::make_shared<T>();
  res->load(); // onLoad -> regenerate builds geometry from parameters
  return res;
}

void expectValidGeometry(const std::shared_ptr<PhMesh3dResource> &mesh) {
  ASSERT_NE(mesh, nullptr);
  EXPECT_GT(mesh->getVertexCount(), 0u);
  EXPECT_GT(mesh->getIndexCount(), 0u);
  EXPECT_EQ(mesh->getIndexCount() % 3u, 0u);
  EXPECT_TRUE(mesh->getLocalBounds().isValid());
}

} // namespace

TEST(PhPrimitiveMeshResourceTest, AllTypesBuildGeometryOnLoad) {
  expectValidGeometry(makeLoaded<PhBoxMesh3dResource>());
  expectValidGeometry(makeLoaded<PhPlaneMesh3dResource>());
  expectValidGeometry(makeLoaded<PhSphereMesh3dResource>());
  expectValidGeometry(makeLoaded<PhCylinderMesh3dResource>());
  expectValidGeometry(makeLoaded<PhConeMesh3dResource>());
  expectValidGeometry(makeLoaded<PhTorusMesh3dResource>());
  expectValidGeometry(makeLoaded<PhCapsuleMesh3dResource>());
  expectValidGeometry(makeLoaded<PhEllipsoidMesh3dResource>());
}

TEST(PhPrimitiveMeshResourceTest, BoxSizeControlsBounds) {
  auto box = std::make_shared<PhBoxMesh3dResource>();
  box->setSize(PhVector3f(2.0f, 4.0f, 6.0f));
  box->load();
  const PhAABB &b = box->getLocalBounds();
  EXPECT_NEAR(b.max.x(), 1.0f, 1e-4f);
  EXPECT_NEAR(b.max.y(), 2.0f, 1e-4f);
  EXPECT_NEAR(b.max.z(), 3.0f, 1e-4f);
}

TEST(PhPrimitiveMeshResourceTest, ParameterEditRegeneratesGeometry) {
  auto sphere = makeLoaded<PhSphereMesh3dResource>();
  EXPECT_NEAR(sphere->getLocalBounds().max.x(), 0.5f, 1e-4f);
  // Editing a parameter after load must rebuild the mesh in place.
  sphere->setRadius(2.0f);
  EXPECT_NEAR(sphere->getLocalBounds().max.x(), 2.0f, 1e-4f);
}

TEST(PhPrimitiveMeshResourceTest, NegativeAndDegenerateParamsAreClamped) {
  auto sphere = std::make_shared<PhSphereMesh3dResource>();
  sphere->setRadius(-3.0f);
  sphere->setSegments(0);
  sphere->setRings(-5);
  EXPECT_GE(sphere->getRadius(), 0.0f);
  EXPECT_GE(sphere->getSegments(), 3);
  EXPECT_GE(sphere->getRings(), 1);
  sphere->load();
  expectValidGeometry(sphere);
}

// The whole point of the resource layer: only parameters serialize (never the
// derived vertices), the concrete type is restored via __type, and geometry is
// regenerated on load. This is the sub-asset restore path a scene relies on.
TEST(PhPrimitiveMeshResourceTest,
     SerializeRoundTripRestoresConcreteTypeAndParams) {
  auto box = std::make_shared<PhBoxMesh3dResource>();
  box->setSize(PhVector3f(3.0f, 5.0f, 7.0f));

  auto *ti = PhTypeRegistry::getType<PhBoxMesh3dResource>();
  ASSERT_NE(ti, nullptr);
  const PhArchive node = PhReflectionArchive::save(box.get(), ti);

  // Serialized form carries the concrete type and parameters, not vertices.
  const std::string toml = node.dump(PhArchive::Format::TOML);
  EXPECT_NE(toml.find("BoxMesh3dResource"), std::string::npos);

  PhVariant restored = PhReflectionArchive::create(node);
  auto obj =
      std::static_pointer_cast<PhBoxMesh3dResource>(restored.getObjectRef());
  ASSERT_NE(obj, nullptr);
  EXPECT_NEAR(obj->getSize().x(), 3.0f, 1e-4f);
  EXPECT_NEAR(obj->getSize().y(), 5.0f, 1e-4f);
  EXPECT_NEAR(obj->getSize().z(), 7.0f, 1e-4f);

  obj->load();
  expectValidGeometry(obj);
  EXPECT_NEAR(obj->getLocalBounds().max.z(), 3.5f, 1e-4f);
}

// The asset browser's "New" menu enumerates constructible, non-abstract
// PhResource types that carry no "extensions" (import-only) metadata. Verify
// each primitive satisfies that filter so it appears as a creatable .res asset
// with no extra wiring, and that the abstract base is excluded.
TEST(PhPrimitiveMeshResourceTest, ConcreteTypesAreCreatableAssets) {
  for (const char *name :
       {"BoxMesh3dResource", "PlaneMesh3dResource", "SphereMesh3dResource",
        "CylinderMesh3dResource", "ConeMesh3dResource", "TorusMesh3dResource",
        "CapsuleMesh3dResource", "EllipsoidMesh3dResource"}) {
    PhTypeInfo *ti = PhTypeRegistry::getTypeByName(name);
    ASSERT_NE(ti, nullptr) << name;
    EXPECT_GT(ti->getConstructorCount(), 0u) << name;
    EXPECT_FALSE(ti->isAbstract()) << name;
    EXPECT_FALSE(ti->getMetadata("extensions").isValid()) << name;
  }

  PhTypeInfo *base = PhTypeRegistry::getTypeByName("PrimitiveMesh3dResource");
  ASSERT_NE(base, nullptr);
  EXPECT_EQ(base->getConstructorCount(),
            0u); // abstract: excluded from creation
}

namespace {
// Mirror the asset browser's category resolver: walk the base-class chain for
// the reflection "category" metadata.
std::string resolveCategory(PhTypeInfo *ti) {
  if (!ti)
    return {};
  const PhVariant c = ti->getMetadata("category");
  if (c.isValid() && !c.toString().empty())
    return c.toString();
  for (size_t i = 0; i < ti->getBaseClassCount(); ++i)
    if (std::string r = resolveCategory(ti->getBaseClassAt(i)->getType());
        !r.empty())
      return r;
  return {};
}
std::string categoryOf(const char *typeName) {
  return resolveCategory(PhTypeRegistry::getTypeByName(typeName));
}
} // namespace

// The asset-browser "New" menu groups by category. Leaf types inherit their
// family's category through the base chain; a few carry it directly.
TEST(PhPrimitiveMeshResourceTest, CategoryResolvesThroughBaseChain) {
  // Primitives inherit "Geometry" from the PhMesh3dResource base (not tagged
  // on each of the eight leaves).
  EXPECT_EQ(categoryOf("BoxMesh3dResource"), "Geometry");
  EXPECT_EQ(categoryOf("TorusMesh3dResource"), "Geometry");
  // Other families resolve through their own bases / direct tags.
  EXPECT_EQ(categoryOf("ImageTextureResource"), "Texture");
  EXPECT_EQ(categoryOf("PbrMaterial3dResource"), "Material");
  EXPECT_EQ(categoryOf("CollisionShapeResource"), "Physics");
}
