#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshModifierComponents3d.hpp>
#include <scene/3d/components/PhMeshRebuildComponents3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMorphTargetsComponent3d.hpp>

#include <cmath>
#include <memory>

#include <gtest/gtest.h>

// Components that change the mesh beside them: what is drawn is what they made
// of it, in their order, and the mesh itself stays.
namespace {

struct Shape {
  PhScene3d scene;
  PhNode3d *node = scene.rootNode()->createChild("Shape");
  std::shared_ptr<PhMeshComponent3d> component =
      std::make_shared<PhMeshComponent3d>();
  std::shared_ptr<PhMesh3dResource> mesh;
  double now = 0.0;

  explicit Shape(std::shared_ptr<PhMesh3d> geometry =
                     PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1)) {
    mesh = std::make_shared<PhMesh3dResource>(std::move(geometry));
    component->setMesh(PhRef<PhMesh3dResource>(mesh));
    node->addComponent(component);
  }
  template <typename T> std::shared_ptr<T> add() {
    auto made = std::make_shared<T>();
    node->addComponent(made);
    return made;
  }
  std::shared_ptr<PhMesh3d> drawn() {
    scene.advanceContent(now += 0.1);
    EXPECT_EQ(component->drawnMesh(), component->renderMesh());
    PhMesh3dResource *resource = component->drawnMesh();
    return resource ? resource->mesh() : nullptr;
  }
};

uint32_t trianglesIn(const std::shared_ptr<PhMesh3d> &mesh) {
  return mesh->indexCount() / 3;
}

} // namespace

TEST(PhMeshModifiers, ChangeWhatIsDrawnInTheirOrder) {
  Shape shape;
  EXPECT_EQ(shape.drawn(), shape.mesh->mesh());
  auto subdivide = shape.add<PhMeshSubdivideComponent3d>();
  subdivide->setRound(false);
  subdivide->setLevels(2);
  auto deform = shape.add<PhMeshDeformComponent3d>();
  deform->setKind(PhMeshDeformKind::Taper);
  deform->setWidth(2.0f);
  const auto made = shape.drawn();
  EXPECT_EQ(trianglesIn(made), 12u * 16);
  EXPECT_NEAR(made->localBounds().max.x(), 1.0f, 1e-5f);
  EXPECT_EQ(trianglesIn(shape.mesh->mesh()), 12u) << "the mesh is as it was";
  EXPECT_EQ(shape.component->mesh().get(), shape.mesh.get());

  // Nothing changed, nothing done.
  EXPECT_EQ(shape.drawn(), made);
  deform->setWidth(3.0f);
  EXPECT_NEAR(shape.drawn()->localBounds().max.x(), 1.5f, 1e-5f);
  subdivide->setLevels(1);
  EXPECT_EQ(trianglesIn(shape.drawn()), 12u * 4);
  EXPECT_NEAR(shape.drawn()->localBounds().max.x(), 1.5f, 1e-5f);

  // The last one switched off leaves what the one before it made.
  deform->setEnabled(false);
  EXPECT_EQ(trianglesIn(shape.drawn()), 12u * 4);
  EXPECT_NEAR(shape.drawn()->localBounds().max.x(), 0.5f, 1e-5f);
  subdivide->setEnabled(false);
  EXPECT_EQ(shape.drawn(), shape.mesh->mesh());

  // Another mesh.
  subdivide->setEnabled(true);
  shape.mesh->setMesh(PhPrimitiveMesh3d::makeBoxGeometry(4, 1, 1));
  EXPECT_NEAR(shape.drawn()->localBounds().max.x(), 2.0f, 1e-5f);
  shape.component->setMesh({});
  EXPECT_EQ(shape.drawn(), nullptr);
  EXPECT_EQ(subdivide->status().severity, PhSeverity::Info);
}

TEST(PhMeshModifiers, TwistBendAndTaperGoAlongTheAxis) {
  // A bar along Y, from 0 to 2, thin.
  auto bar = PhPrimitiveMesh3d::makeBoxGeometry(0.2f, 2.0f, 0.2f);
  Shape shape(bar);
  auto subdivide = shape.add<PhMeshSubdivideComponent3d>();
  subdivide->setRound(false);
  subdivide->setLevels(5);
  auto deform = shape.add<PhMeshDeformComponent3d>();
  deform->setKind(PhMeshDeformKind::Bend);
  deform->setAngle(180.0f);
  // Half a circle of 2 m: its ends 4 / pi apart.
  auto made = shape.drawn();
  const float across = 4.0f / 3.14159265f;
  PhAABB bounds = made->localBounds();
  EXPECT_NEAR((bounds.max - bounds.min)[2], across + 0.2f, 0.01f)
      << "about Y, it bends towards Z";
  EXPECT_NEAR(bounds.max.y() + 1.0f, across / 2.0f + 0.1f, 0.01f);
  deform->setDirection(90.0f);
  bounds = shape.drawn()->localBounds();
  EXPECT_NEAR((bounds.max - bounds.min)[0], across + 0.2f, 0.01f);
  // Only in the middle: straight before and after.
  deform->setDirection(0.0f);
  deform->setAngle(90.0f);
  deform->setFrom(0.45f);
  deform->setTo(0.55f);
  bounds = shape.drawn()->localBounds();
  const float circle = 0.2f / (3.14159265f / 2.0f);
  EXPECT_NEAR(bounds.max.z(), circle + 0.9f, 0.02f);

  deform->setKind(PhMeshDeformKind::Twist);
  deform->setFrom(0.0f);
  deform->setTo(1.0f);
  made = shape.drawn();
  for (const auto &vertex : made->vertices()) {
    // By the height, 45 degrees at the middle: the corners come to the axes.
    if (std::abs(vertex.position.y()) < 1e-4f &&
        std::hypot(vertex.position.x(), vertex.position.z()) > 0.141f) {
      EXPECT_NEAR(std::min(std::abs(vertex.position.x()),
                           std::abs(vertex.position.z())),
                  0.0f, 1e-3f);
    }
  }
  EXPECT_FALSE(deform->turns() == false);
}

TEST(PhMeshModifiers, DisplaceReadsNoiseThatGoesOn) {
  Shape shape(PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 32, 16));
  auto displace = shape.add<PhMeshDisplaceComponent3d>();
  displace->setAmount(0.1f);
  const auto still = shape.drawn();
  EXPECT_FALSE(displace->hasLiveContent());
  EXPECT_EQ(shape.drawn(), still);
  float least = 1.0f, most = 0.0f;
  for (const auto &vertex : still->vertices()) {
    least = std::min(least, vertex.position.length());
    most = std::max(most, vertex.position.length());
  }
  EXPECT_GT(least, 0.399f);
  EXPECT_LT(most, 0.601f);
  EXPECT_GT(most - least, 0.05f);

  displace->setSpeed(1.0f);
  EXPECT_TRUE(displace->hasLiveContent());
  const auto one = shape.drawn();
  EXPECT_NE(shape.drawn(), one);
  displace->setAmount(0.0f);
  EXPECT_FALSE(displace->hasLiveContent());
  EXPECT_EQ(shape.drawn(), shape.mesh->mesh());
}

TEST(PhMeshModifiers, DisplaceReadsAPicture) {
  Shape shape(PhPrimitiveMesh3d::makePlaneGeometry(2, 2));
  auto subdivide = shape.add<PhMeshSubdivideComponent3d>();
  subdivide->setRound(false);
  subdivide->setLevels(3);
  auto displace = shape.add<PhMeshDisplaceComponent3d>();
  displace->setSource(PhMeshDisplaceSource::Picture);
  displace->setMiddle(0.0f);
  displace->setAmount(0.5f);
  EXPECT_NEAR(shape.drawn()->localBounds().max.y(), 0.0f, 1e-6f);
  EXPECT_EQ(displace->status().severity, PhSeverity::Info);

  // Dark, but for the half on the right.
  auto image = std::make_shared<PhImage>(8, 8, PhPixelFormat::RGBA8);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      image->setPixel(x, y,
                      x < 4 ? PhColor(0.0f, 0.0f, 0.0f, 1.0f)
                            : PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  displace->setPicture(PhRef<PhTextureResource>(texture));
  const auto made = shape.drawn();
  for (const auto &vertex : made->vertices()) {
    if (vertex.texCoord.x() < 0.4f) {
      EXPECT_NEAR(vertex.position.y(), 0.0f, 1e-5f);
    } else if (vertex.texCoord.x() > 0.6f) {
      EXPECT_NEAR(vertex.position.y(), 0.5f, 1e-5f);
    }
  }
  EXPECT_EQ(shape.drawn(), made);
  // Another picture in the same texture.
  texture->setImage(
      PhImage::createSolid(4, 4, PhColor(1.0f, 1.0f, 1.0f, 1.0f)));
  EXPECT_NEAR(shape.drawn()->localBounds().min.y(), 0.5f, 1e-5f);
}

// Blend shapes first, whatever the order they were added in.
TEST(PhMeshModifiers, WorkOnWhatTheBlendShapesMoved) {
  auto box = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  PhMesh3d::MorphTarget up;
  up.name = "Up";
  up.positions.assign(box->vertexCount(), PhVector3f(0, 1, 0));
  box->setMorphTargets({up});
  Shape shape(box);
  auto subdivide = shape.add<PhMeshSubdivideComponent3d>();
  subdivide->setRound(false);
  auto morphs = shape.add<PhMorphTargetsComponent3d>();
  EXPECT_NEAR(shape.drawn()->localBounds().max.y(), 0.5f, 1e-5f);
  morphs->setWeight("Up", 0.5);
  EXPECT_NEAR(shape.drawn()->localBounds().max.y(), 1.0f, 1e-5f);
  EXPECT_EQ(trianglesIn(shape.drawn()), 12u * 16);
}

TEST(PhMeshModifiers, MetaballsAreTheNodesUnderIt) {
  PhScene3d scene;
  PhNode3d *node = scene.rootNode()->createChild("Balls");
  node->createNodeComponent("MetaballsComponent3d");
  auto *balls = node->getComponent<PhMetaballsComponent3d>();
  auto *mesh = node->getComponent<PhMeshComponent3d>();
  ASSERT_TRUE(balls);
  ASSERT_TRUE(mesh) << "it brings what draws it";
  EXPECT_TRUE(node->getComponent<PhMeshRendererComponent3d>());
  double now = 0.0;
  const auto drawn = [&] {
    scene.advanceContent(now += 0.1);
    return mesh->drawnMesh() ? mesh->drawnMesh()->mesh() : nullptr;
  };
  EXPECT_FALSE(drawn() && drawn()->isValid());
  EXPECT_EQ(balls->status().severity, PhSeverity::Info);

  PhNode3d *one = node->createChild("One");
  one->transform().setPosition({1.0f, 0.0f, 0.0f});
  const auto first = drawn();
  ASSERT_TRUE(first && first->isValid());
  EXPECT_NEAR(first->localBounds().max.x(), 1.5f, 0.01f);
  EXPECT_EQ(drawn(), first);
  one->transform().setScale({2.0f, 1.0f, 1.0f});
  EXPECT_NEAR(drawn()->localBounds().max.x(), 2.0f, 0.02f);
  PhNode3d *two = node->createChild("Two");
  two->transform().setPosition({-1.0f, 0.0f, 0.0f});
  EXPECT_NEAR(drawn()->localBounds().min.x(), -1.5f, 0.05f);
  two->setActive(false);
  EXPECT_GT(drawn()->localBounds().min.x(), -0.1f);

  // And others go on from there.
  auto decimate = std::make_shared<PhMeshDecimateComponent3d>();
  const uint32_t full = trianglesIn(drawn());
  node->addComponent(decimate);
  EXPECT_LT(trianglesIn(drawn()), full * 6 / 10);
  one->setActive(false);
  EXPECT_FALSE(drawn() && drawn()->isValid()) << "none left";
}

TEST(PhMeshModifiers, LinesAreMovedAndNotDivided) {
  auto lines = std::make_shared<PhMesh3d>();
  lines->setTopology(PhMesh3d::Topology::Lines);
  const PhMesh3d::Vertex vertices[] = {
      {PhVector3f(1, 0, 0), {}, PhColor(1.0f, 1.0f, 1.0f, 1.0f), {}},
      {PhVector3f(1, 1, 0), {}, PhColor(1.0f, 1.0f, 1.0f, 1.0f), {}}};
  lines->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices), sizeof vertices),
      2);
  const uint32_t indices[] = {0, 1};
  lines->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices), sizeof indices),
      2);
  Shape shape(lines);
  auto subdivide = shape.add<PhMeshSubdivideComponent3d>();
  EXPECT_EQ(shape.drawn(), lines);
  EXPECT_EQ(subdivide->status().severity, PhSeverity::Warning);
  auto deform = shape.add<PhMeshDeformComponent3d>();
  const auto made = shape.drawn();
  EXPECT_EQ(made->topology(), PhMesh3d::Topology::Lines);
  EXPECT_NEAR(std::abs(made->vertices()[1].position.z()), 1.0f, 1e-5f);
  EXPECT_NEAR(made->vertices()[0].position.x(), 1.0f, 1e-5f);
}

TEST(PhMeshModifiers, ACutLeavesAPartOrNothing) {
  Shape shape;
  auto cut = shape.add<PhMeshCutComponent3d>();
  EXPECT_NEAR(shape.drawn()->localBounds().max.y(), 0.0f, 1e-5f);
  EXPECT_EQ(cut->status().severity, PhSeverity::Ok);
  cut->setTo(1.0f);
  EXPECT_EQ(shape.drawn(), shape.mesh->mesh()) << "all of it";
  // Nothing is nothing, and not all of it again.
  cut->setTo(0.0f);
  EXPECT_FALSE(shape.drawn()->isValid());
  auto smooth = shape.add<PhMeshSmoothComponent3d>();
  EXPECT_FALSE(shape.drawn()->isValid());
  EXPECT_EQ(smooth->status().severity, PhSeverity::Info);
  cut->setTo(0.75f);
  EXPECT_TRUE(shape.drawn()->isValid());
  cut->setDirection({0.0f, 0.0f, 0.0f});
  shape.drawn();
  EXPECT_EQ(cut->status().severity, PhSeverity::Warning);
}

TEST(PhMeshModifiers, JoinTakesTheMeshesUnderIt) {
  Shape shape;
  auto join = shape.add<PhMeshJoinComponent3d>();
  EXPECT_EQ(shape.drawn(), shape.mesh->mesh()) << "nothing under it";
  PhNode3d *child = shape.node->createChild("Part");
  child->transform().setPosition({2.0f, 0.0f, 0.0f});
  auto part = std::make_shared<PhMeshComponent3d>();
  part->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1))));
  child->addComponent(part);
  const auto both = shape.drawn();
  EXPECT_EQ(trianglesIn(both), 24u);
  EXPECT_NEAR(both->localBounds().max.x(), 2.5f, 1e-5f);
  EXPECT_EQ(part->drawnMesh(), nullptr) << "drawn once";
  EXPECT_EQ(part->renderMesh(), nullptr);
  EXPECT_EQ(shape.drawn(), both) << "nothing changed, nothing done";

  // What a modifier of its own makes of it, in the same step.
  auto deform = std::make_shared<PhMeshDeformComponent3d>();
  deform->setKind(PhMeshDeformKind::Taper);
  deform->setWidth(3.0f);
  child->addComponent(deform);
  EXPECT_NEAR(shape.drawn()->localBounds().max.x(), 3.5f, 1e-5f);
  child->transform().setPosition({3.0f, 0.0f, 0.0f});
  EXPECT_NEAR(shape.drawn()->localBounds().max.x(), 4.5f, 1e-5f);

  EXPECT_EQ(shape.drawn()->subMeshes().back().materialSlotIndex, 0u);
  join->setOwnSlots(true);
  EXPECT_EQ(shape.drawn()->subMeshes().back().materialSlotIndex, 1u);
  // Its own mesh is another.
  shape.mesh->setMesh(PhPrimitiveMesh3d::makeBoxGeometry(1, 9, 1));
  EXPECT_NEAR(shape.drawn()->localBounds().max.y(), 4.5f, 1e-5f);

  join->setEnabled(false);
  EXPECT_EQ(trianglesIn(shape.drawn()), 12u);
  EXPECT_NE(part->drawnMesh(), nullptr);
}

TEST(PhMeshModifiers, AFormulaMakesAMesh) {
  PhScene3d scene;
  PhNode3d *node = scene.rootNode()->createChild("Surface");
  node->createNodeComponent("FormulaSurfaceComponent3d");
  auto *formula = node->getComponent<PhFormulaSurfaceComponent3d>();
  auto *mesh = node->getComponent<PhMeshComponent3d>();
  ASSERT_TRUE(formula);
  ASSERT_TRUE(mesh);
  double now = 0.0;
  const auto drawn = [&] {
    scene.advanceContent(now += 0.1);
    return mesh->drawnMesh() ? mesh->drawnMesh()->mesh() : nullptr;
  };
  formula->setA(0.5f);
  auto made = drawn();
  ASSERT_TRUE(made && made->isValid()) << formula->status().message;
  EXPECT_NEAR(made->localBounds().max.x(), 0.5f, 0.02f);
  EXPECT_FALSE(formula->hasLiveContent());
  EXPECT_EQ(drawn(), made);
  formula->setA(0.8f);
  EXPECT_NEAR(drawn()->localBounds().max.x(), 0.8f, 0.02f);

  formula->setFormula("time - sqrt(x**2 + y**2 + z**2)");
  EXPECT_TRUE(formula->hasLiveContent());
  const float before = drawn()->localBounds().max.x();
  EXPECT_NEAR(drawn()->localBounds().max.x(), before + 0.1f, 0.02f);

  for (const char *wrong :
       {"x +", "speed * x", "@Cube.position.x + x", "vec3(x, y, z)"}) {
    formula->setFormula(wrong);
    EXPECT_FALSE(drawn() && drawn()->isValid()) << wrong;
    EXPECT_EQ(formula->status().severity, PhSeverity::Error) << wrong;
    EXPECT_FALSE(formula->status().message.empty());
  }
  formula->setFormula("-1");
  EXPECT_FALSE(drawn() && drawn()->isValid());
  EXPECT_EQ(formula->status().severity, PhSeverity::Warning);
}

TEST(PhMeshModifiers, RemeshCloseAndLayOutSayWhatTheyDid) {
  Shape shape;
  auto cut = shape.add<PhMeshCutComponent3d>();
  cut->setCloses(false);
  auto close = shape.add<PhMeshCloseHolesComponent3d>();
  auto remesh = shape.add<PhMeshRemeshComponent3d>();
  auto layout = shape.add<PhMeshLayoutComponent3d>();
  const auto made = shape.drawn();
  EXPECT_NEAR(made->localBounds().max.y(), 0.0f, 0.02f);
  EXPECT_NE(close->status().message.find("1 of 1"), std::string::npos);
  EXPECT_EQ(remesh->status().severity, PhSeverity::Ok);
  for (const auto &vertex : made->vertices()) {
    EXPECT_GE(vertex.texCoord.x(), -1e-4f);
    EXPECT_LE(vertex.texCoord.x(), 1.0001f);
  }
  EXPECT_FALSE(layout->hasAxis());
  close->setEnabled(false);
  remesh->setCell(0.001f);
  shape.drawn();
  EXPECT_EQ(remesh->status().severity, PhSeverity::Warning);
}
