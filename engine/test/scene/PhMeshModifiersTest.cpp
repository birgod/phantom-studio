#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/control/PhTableResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshModifierComponents3d.hpp>
#include <scene/3d/components/PhMeshRebuildComponents3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMeshTableComponents3d.hpp>
#include <scene/3d/components/PhMeshWeightComponent3d.hpp>
#include <scene/3d/components/PhMorphTargetsComponent3d.hpp>

#include <algorithm>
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

TEST(PhMeshModifiers, NormalsAreDrawnAnewAfterTheShape) {
  Shape shape;
  auto deform = shape.add<PhMeshDeformComponent3d>();
  deform->setKind(PhMeshDeformKind::Taper);
  deform->setWidth(0.0f);
  auto normals = shape.add<PhMeshNormalsComponent3d>();
  // A box that comes to a point: four sides that lean, and the bottom.
  auto made = shape.drawn();
  EXPECT_EQ(normals->status().severity, PhSeverity::Ok);
  const float lean = 0.5f / std::sqrt(1.25f);
  int leaning = 0;
  for (const auto &vertex : made->vertices())
    leaning += std::abs(vertex.normal.y() - lean) < 1e-3f;
  EXPECT_GE(leaning, 12);
  // Turned in, the sides look down.
  normals->setFacing(PhMeshFacing::Inward);
  made = shape.drawn();
  EXPECT_TRUE(std::ranges::any_of(made->vertices(), [&](const auto &vertex) {
    return std::abs(vertex.normal.y() + lean) < 1e-3f;
  }));
  EXPECT_NE(normals->status().message.find("turned"), std::string::npos);
  normals->setCrease(500.0f);
  EXPECT_FLOAT_EQ(normals->crease(), 180.0f);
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

TEST(PhMeshModifiers, ABooleanCutsOutWhatIsUnderIt) {
  Shape shape;
  auto boolean = shape.add<PhMeshBooleanComponent3d>();
  EXPECT_EQ(shape.drawn(), shape.mesh->mesh()) << "nothing under it";
  EXPECT_EQ(boolean->status().severity, PhSeverity::Info);
  PhNode3d *child = shape.node->createChild("Cutter");
  child->transform().setPosition({0.5f, 0.0f, 0.0f});
  auto part = std::make_shared<PhMeshComponent3d>();
  const auto cutter = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(1, 2, 2));
  part->setMesh(PhRef<PhMesh3dResource>(cutter));
  child->addComponent(part);
  auto made = shape.drawn();
  EXPECT_NEAR(made->localBounds().max.x(), 0.0f, 1e-5f);
  EXPECT_EQ(boolean->status().severity, PhSeverity::Ok);
  EXPECT_EQ(part->drawnMesh(), nullptr);
  EXPECT_EQ(shape.drawn(), made) << "nothing changed, nothing done";
  child->transform().setPosition({0.75f, 0.0f, 0.0f});
  EXPECT_NEAR(shape.drawn()->localBounds().max.x(), 0.25f, 1e-5f);

  boolean->setOperation(PhMeshBooleanOperation::Intersect);
  made = shape.drawn();
  EXPECT_NEAR(made->localBounds().min.x(), 0.25f, 1e-5f);
  EXPECT_NEAR(made->localBounds().max.y(), 0.5f, 1e-5f);
  EXPECT_EQ(made->subMeshes().size(), 1u);
  boolean->setOwnSlots(true);
  EXPECT_EQ(shape.drawn()->subMeshes().back().materialSlotIndex, 1u);
  boolean->setOperation(PhMeshBooleanOperation::Union);
  EXPECT_NEAR(shape.drawn()->localBounds().max.y(), 1.0f, 1e-5f);

  boolean->setShowsParts(true);
  EXPECT_NE(part->drawnMesh(), nullptr);

  // All of it, and then none.
  boolean->setOperation(PhMeshBooleanOperation::Subtract);
  child->transform().setPosition({0.0f, 0.0f, 0.0f});
  EXPECT_FALSE(shape.drawn()->isValid());
  EXPECT_EQ(boolean->status().severity, PhSeverity::Ok);
  child->setActive(false);
  EXPECT_EQ(shape.drawn(), shape.mesh->mesh());
}

TEST(PhMeshModifiers, ABooleanSaysWhatHasNoInside) {
  Shape shape;
  auto boolean = shape.add<PhMeshBooleanComponent3d>();
  PhNode3d *child = shape.node->createChild("Sheet");
  auto part = std::make_shared<PhMeshComponent3d>();
  part->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(1, 1))));
  child->addComponent(part);
  EXPECT_EQ(trianglesIn(shape.drawn()), 12u);
  EXPECT_EQ(boolean->status().severity, PhSeverity::Warning);
  EXPECT_NE(boolean->status().message.find("Sheet"), std::string::npos);
  // Nothing to take it out of: what there is stays.
  const auto sheet = PhPrimitiveMesh3d::makePlaneGeometry(1, 1);
  shape.mesh->setMesh(sheet);
  EXPECT_EQ(shape.drawn(), sheet);
  EXPECT_NE(boolean->status().message.find("nothing is done"),
            std::string::npos);
  // With no mesh of its own the first under it is what is cut.
  shape.component->setMesh({});
  part->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1))));
  PhNode3d *second = shape.node->createChild("Cutter");
  second->transform().setPosition({0.0f, 1.0f, 0.0f});
  auto cutter = std::make_shared<PhMeshComponent3d>();
  cutter->setMesh(part->mesh());
  second->addComponent(cutter);
  second->transform().setPosition({0.0f, 0.75f, 0.0f});
  EXPECT_NEAR(shape.drawn()->localBounds().max.y(), 0.25f, 1e-5f);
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

TEST(PhMeshModifiers, ATableIsAMesh) {
  Shape shape(nullptr);
  auto from = shape.add<PhTableMeshComponent3d>();
  shape.drawn();
  EXPECT_EQ(from->status().severity, PhSeverity::Info);
  auto points = std::make_shared<PhTableResource>();
  points->setTable("x, y, z, r\n0,0,0,1\n1,0,0,0\n0,0,1,0\n1,0,1,0\n");
  from->setPoints(PhRef<PhTableResource>(points));
  from->setAcross(2);
  auto made = shape.drawn();
  ASSERT_TRUE(made && made->isValid());
  EXPECT_EQ(trianglesIn(made), 2u);
  EXPECT_NEAR(made->vertices()[0].normal.y(), 1.0f, 1e-5f);
  EXPECT_FLOAT_EQ(made->vertices()[0].color.r, 1.0f);
  EXPECT_FLOAT_EQ(made->vertices()[1].color.r, 0.0f);
  EXPECT_FLOAT_EQ(made->vertices()[1].color.g, 1.0f) << "no such column";
  EXPECT_EQ(shape.drawn(), made) << "nothing changed, nothing done";

  // Whoever writes to it, it is there in the next frame.
  points->setValue(3, "x", 5.0);
  EXPECT_FLOAT_EQ(shape.drawn()->localBounds().max.x(), 5.0f);

  // Faces from another table, of three corners and of four.
  auto faces = std::make_shared<PhTableResource>();
  faces->setTable("a, b, c, d\n0,2,3,1\n0,2,3,\n0,2,9,\n,,,\n");
  from->setFaces(PhRef<PhTableResource>(faces));
  EXPECT_EQ(trianglesIn(shape.drawn()), 3u);
  EXPECT_EQ(from->status().severity, PhSeverity::Warning);
  from->setFaces({});
  from->setJoin(PhTableMeshJoin::Triangles);
  EXPECT_EQ(trianglesIn(shape.drawn()), 1u);
  EXPECT_EQ(from->status().severity, PhSeverity::Ok);
  from->setJoin(PhTableMeshJoin::Line);
  EXPECT_EQ(shape.drawn()->indexCount(), 6u);

  // One after it works on what it made.
  from->setJoin(PhTableMeshJoin::Grid);
  auto subdivide = shape.add<PhMeshSubdivideComponent3d>();
  subdivide->setRound(false);
  subdivide->setLevels(1);
  EXPECT_EQ(trianglesIn(shape.drawn()), 8u);

  points->setTable("name\none\n");
  points->reset();
  EXPECT_FALSE(shape.drawn()->isValid());
  EXPECT_EQ(from->status().severity, PhSeverity::Error);
}

TEST(PhMeshModifiers, AMeshIsWrittenToATable) {
  Shape shape;
  auto deform = shape.add<PhMeshDeformComponent3d>();
  deform->setKind(PhMeshDeformKind::Taper);
  deform->setWidth(2.0f);
  auto to = shape.add<PhMeshToTableComponent3d>();
  auto points = std::make_shared<PhTableResource>();
  auto faces = std::make_shared<PhTableResource>();
  const std::string saved = points->table();
  to->setPoints(PhRef<PhTableResource>(points));
  to->setFaces(PhRef<PhTableResource>(faces));
  const auto drawn = shape.drawn();
  EXPECT_EQ(trianglesIn(drawn), 12u);
  EXPECT_EQ(points->rowCount(), 8);
  EXPECT_EQ(faces->rowCount(), 12);
  EXPECT_EQ(points->columns().size(), 12u);
  EXPECT_EQ(points->table(), saved) << "what it starts with is as it was";
  const auto widest = [&] {
    const auto x = points->numbers("x");
    return *std::max_element(x.begin(), x.end());
  };
  EXPECT_NEAR(widest(), 1.0, 1e-5);

  // Written when the mesh is another, and not in between.
  uint64_t changes = points->changes();
  shape.drawn();
  EXPECT_EQ(points->changes(), changes);
  points->setValue(0, "x", 9.0);
  shape.drawn();
  EXPECT_DOUBLE_EQ(points->value(0, "x").toReal(), 9.0) << "a graph moved it";
  deform->setWidth(3.0f);
  shape.drawn();
  EXPECT_NEAR(widest(), 1.5, 1e-5);
  points->reset();
  shape.drawn();
  EXPECT_EQ(points->rowCount(), 8);
  to->setDetails(false);
  to->setOnePerPlace(false);
  shape.drawn();
  EXPECT_EQ(points->columns().size(), 3u);
  EXPECT_EQ(points->rowCount(), 24);

  // Another node draws it, and this one may not: it would never be done.
  Shape other(nullptr);
  auto from = other.add<PhTableMeshComponent3d>();
  from->setPoints(PhRef<PhTableResource>(points));
  from->setFaces(PhRef<PhTableResource>(faces));
  const auto copy = other.drawn();
  EXPECT_EQ(trianglesIn(copy), 12u);
  EXPECT_NEAR(copy->localBounds().max.x(), 1.5f, 1e-5f);
  auto back = other.add<PhMeshToTableComponent3d>();
  back->setPoints(PhRef<PhTableResource>(points));
  changes = points->changes();
  other.drawn();
  other.drawn();
  EXPECT_EQ(back->status().severity, PhSeverity::Error);
  EXPECT_EQ(points->changes(), changes);
  to->setFaces(PhRef<PhTableResource>(points));
  shape.drawn();
  EXPECT_EQ(to->status().severity, PhSeverity::Error);
}

// How far up each point of a flat sheet is, by where it was before.
static float heightAt(const std::shared_ptr<PhMesh3d> &mesh, float x, float z) {
  float height = 0.0f, nearest = 1e9f;
  for (const auto &vertex : mesh->vertices()) {
    const float far =
        std::hypot(vertex.position.x() - x, vertex.position.z() - z);
    if (far < nearest) {
      nearest = far;
      height = vertex.position.y();
    }
  }
  return height;
}

// A sheet of 2 by 2 m, lifted by 1 m wherever nothing holds it back.
struct Sheet : Shape {
  std::shared_ptr<PhMeshWeightComponent3d> weight;
  std::shared_ptr<PhMeshDisplaceComponent3d> lift;
  std::shared_ptr<PhImageTextureResource> white =
      std::make_shared<PhImageTextureResource>();

  Sheet() : Shape(grid()) {
    PhImage image(1, 1, PhPixelFormat::RGBA8);
    std::fill_n(image.data(), 4, uint8_t(255));
    white->setImage(std::make_shared<PhImage>(std::move(image)));
    weight = add<PhMeshWeightComponent3d>();
    lift = add<PhMeshDisplaceComponent3d>();
    lift->setSource(PhMeshDisplaceSource::Picture);
    lift->setPicture(PhRef<PhTextureResource>(white));
    lift->setMiddle(0.0f);
    lift->setAmount(1.0f);
  }
  static std::shared_ptr<PhMesh3d> grid() {
    constexpr int kCells = 20;
    std::vector<PhMesh3d::Vertex> vertices;
    std::vector<uint32_t> indices;
    for (int j = 0; j <= kCells; ++j)
      for (int i = 0; i <= kCells; ++i) {
        const float u = float(i) / kCells, v = float(j) / kCells;
        vertices.push_back({{u * 2.0f - 1.0f, 0.0f, v * 2.0f - 1.0f},
                            {0.0f, 1.0f, 0.0f},
                            {1.0f, 1.0f, 1.0f, 1.0f},
                            {u, v}});
        if (i == kCells || j == kCells)
          continue;
        const uint32_t at = uint32_t(j * (kCells + 1) + i);
        for (const uint32_t corner : {at, at + kCells + 1, at + 1, at + 1,
                                      at + kCells + 1, at + kCells + 2})
          indices.push_back(corner);
      }
    auto mesh = std::make_shared<PhMesh3d>();
    mesh->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                    vertices.size() * sizeof(vertices[0])),
        uint32_t(vertices.size()));
    mesh->setIndexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                    indices.size() * sizeof(indices[0])),
        uint32_t(indices.size()));
    return mesh;
  }
};

TEST(PhMeshModifiers, AWeightSaysHowMuchOfTheRestThereIs) {
  Sheet sheet;
  sheet.weight->setEnabled(false);
  EXPECT_NEAR(heightAt(sheet.drawn(), 0.5f, 0.5f), 1.0f, 1e-4f);
  sheet.weight->setEnabled(true);
  // Along X from -1 to 1, softly at both ends.
  sheet.weight->change(&PhFalloff::direction, PhFalloffAxis::X, "direction");
  sheet.weight->setLength(2.0f);
  auto made = sheet.drawn();
  EXPECT_NEAR(heightAt(made, -1.0f, 0.0f), 0.0f, 1e-4f);
  EXPECT_NEAR(heightAt(made, 0.0f, 0.0f), 0.5f, 1e-4f);
  EXPECT_NEAR(heightAt(made, 0.5f, 0.0f), 0.84375f, 1e-4f);
  EXPECT_NEAR(heightAt(made, 1.0f, 0.0f), 1.0f, 1e-4f);
  // It is lit as the slope it is.
  for (const auto &vertex : made->vertices())
    if (std::abs(vertex.position.x()) < 1e-4f &&
        std::abs(vertex.position.z()) < 0.5f) {
      const PhVector3f slope(-0.75f, 1.0f, 0.0f);
      EXPECT_GT(vertex.normal.toEigen().dot(slope.toEigen().normalized()),
                0.999f);
    }
  EXPECT_EQ(sheet.drawn(), made) << "nothing changed, nothing done";

  sheet.weight->setInverted(true);
  EXPECT_NEAR(heightAt(sheet.drawn(), 0.5f, 0.0f), 0.15625f, 1e-4f);
  sheet.weight->setStrength(0.5f);
  EXPECT_NEAR(heightAt(sheet.drawn(), 0.5f, 0.0f), 0.578125f, 1e-4f);
  sheet.weight->setStrength(0.0f);
  EXPECT_NEAR(heightAt(sheet.drawn(), 0.5f, 0.0f), 1.0f, 1e-4f);
}

TEST(PhMeshModifiers, AWeightsAreaGoesWithItsNode) {
  Sheet sheet;
  auto *area = sheet.scene.rootNode()->createChild("Area");
  sheet.node->transform().setPosition({5.0f, 0.0f, 0.0f});
  area->transform().setPosition({5.5f, 0.0f, 0.0f});
  area->transform().setScale({2.0f, 1.0f, 1.0f});
  sheet.weight->setWhere(PhRef<PhNode3d>(area));
  sheet.weight->change(&PhFalloff::area, PhFalloffArea::Sphere, "area");
  sheet.weight->change(&PhFalloff::falloff, 0.0f, "falloff");
  sheet.weight->setRadius(0.25f);
  auto made = sheet.drawn();
  EXPECT_NEAR(heightAt(made, 0.5f, 0.0f), 1.0f, 1e-4f);
  EXPECT_NEAR(heightAt(made, 0.1f, 0.0f), 1.0f, 1e-4f);
  EXPECT_NEAR(heightAt(made, -0.1f, 0.0f), 0.0f, 1e-4f);
  EXPECT_NEAR(heightAt(made, 0.5f, 0.3f), 0.0f, 1e-4f);
  area->transform().setPosition({4.5f, 0.0f, 0.0f});
  made = sheet.drawn();
  EXPECT_NEAR(heightAt(made, 0.5f, 0.0f), 0.0f, 1e-4f);
  EXPECT_NEAR(heightAt(made, -0.5f, 0.0f), 1.0f, 1e-4f);
}

TEST(PhMeshModifiers, WeightsGoTogetherAndByPicturesAndNoise) {
  Sheet sheet;
  // Black on the left and white on the right.
  PhImage image(2, 1, PhPixelFormat::RGBA8);
  for (int i = 0; i < 8; ++i)
    image.data()[i] = i < 3 ? 0 : 255;
  auto picture = std::make_shared<PhImageTextureResource>();
  picture->setImage(std::make_shared<PhImage>(std::move(image)));
  sheet.weight->setSource(PhMeshWeightSource::Picture);
  EXPECT_NEAR(heightAt(sheet.drawn(), -0.9f, 0.0f), 1.0f, 1e-4f)
      << "without a picture it holds nothing back";
  EXPECT_EQ(sheet.weight->status().severity, PhSeverity::Info);
  sheet.weight->setPicture(PhRef<PhTextureResource>(picture));
  auto made = sheet.drawn();
  EXPECT_NEAR(heightAt(made, -0.9f, 0.0f), 0.0f, 1e-3f);
  EXPECT_NEAR(heightAt(made, 0.0f, 0.0f), 0.5f, 1e-3f);
  EXPECT_NEAR(heightAt(made, 0.9f, 0.0f), 1.0f, 1e-3f);

  // A second after the first, both before what they weigh.
  sheet.lift->setEnabled(false);
  auto second = sheet.add<PhMeshWeightComponent3d>();
  second->change(&PhFalloff::area, PhFalloffArea::Everywhere, "area");
  auto lift = sheet.add<PhMeshDisplaceComponent3d>();
  lift->setSource(PhMeshDisplaceSource::Picture);
  lift->setPicture(PhRef<PhTextureResource>(sheet.white));
  lift->setMiddle(0.0f);
  lift->setAmount(1.0f);
  second->setStrength(0.25f);
  second->setMix(PhMeshWeightMix::Add);
  made = sheet.drawn();
  EXPECT_NEAR(heightAt(made, -0.9f, 0.0f), 0.25f, 1e-3f);
  EXPECT_NEAR(heightAt(made, 0.0f, 0.0f), 0.75f, 1e-3f);
  EXPECT_NEAR(heightAt(made, 0.9f, 0.0f), 1.0f, 1e-3f);
  second->setMix(PhMeshWeightMix::Subtract);
  made = sheet.drawn();
  EXPECT_NEAR(heightAt(made, -0.9f, 0.0f), 0.0f, 1e-3f);
  EXPECT_NEAR(heightAt(made, 0.0f, 0.0f), 0.25f, 1e-3f);
  second->setMix(PhMeshWeightMix::Multiply);
  second->setInverted(true);
  second->setStrength(1.0f);
  EXPECT_NEAR(heightAt(sheet.drawn(), 0.9f, 0.0f), 0.0f, 1e-3f);

  // Noise: here more, there less, and all or none where it is told so.
  second->setEnabled(false);
  sheet.weight->setSource(PhMeshWeightSource::Noise);
  sheet.weight->setContrast(1.0f);
  made = sheet.drawn();
  int all = 0, none = 0;
  for (const auto &vertex : made->vertices()) {
    all += vertex.position.y() > 0.999f;
    none += vertex.position.y() < 0.001f;
  }
  EXPECT_GT(all, 40);
  EXPECT_GT(none, 40);
  EXPECT_GT(all + none, int(made->vertexCount()) * 9 / 10);
}

TEST(PhMeshModifiers, WhereThereAreOtherTrianglesTheyAreWeighedAnew) {
  Sheet sheet;
  sheet.weight->change(&PhFalloff::direction, PhFalloffAxis::X, "direction");
  sheet.weight->setLength(2.0f);
  sheet.lift->setEnabled(false);
  auto subdivide = sheet.add<PhMeshSubdivideComponent3d>();
  subdivide->setRound(false);
  subdivide->setLevels(1);
  auto lift = sheet.add<PhMeshDisplaceComponent3d>();
  lift->setSource(PhMeshDisplaceSource::Picture);
  lift->setPicture(PhRef<PhTextureResource>(sheet.white));
  lift->setMiddle(0.0f);
  auto twice = sheet.add<PhMeshDisplaceComponent3d>();
  for (auto &each : {lift, twice}) {
    each->setSource(PhMeshDisplaceSource::Picture);
    each->setPicture(PhRef<PhTextureResource>(sheet.white));
    each->setMiddle(0.0f);
    each->setAmount(0.001f);
  }
  const auto made = sheet.drawn();
  EXPECT_EQ(trianglesIn(made), 800u * 4);
  EXPECT_NEAR(heightAt(made, 0.05f, 0.0f), 0.002f * 0.537438f, 2e-6f);
  EXPECT_NEAR(heightAt(made, -1.0f, 0.0f), 0.0f, 1e-7f);
  EXPECT_EQ(sheet.drawn(), made) << "nothing changed, nothing done";

  // A solid stays whole where its corners are several points in one place.
  Shape box;
  auto weight = box.add<PhMeshWeightComponent3d>();
  weight->setSource(PhMeshWeightSource::Picture);
  PhImage image(2, 2, PhPixelFormat::RGBA8);
  for (int i = 0; i < 16; ++i)
    image.data()[i] = uint8_t(i * 37 % 256);
  auto picture = std::make_shared<PhImageTextureResource>();
  picture->setImage(std::make_shared<PhImage>(std::move(image)));
  weight->setPicture(PhRef<PhTextureResource>(picture));
  box.add<PhMeshDeformComponent3d>()->setAngle(70.0f);
  const auto twisted = box.drawn();
  const auto before = box.mesh->mesh()->vertices();
  const auto after = twisted->vertices();
  ASSERT_EQ(after.size(), before.size());
  for (size_t a = 0; a < after.size(); ++a)
    for (size_t b = 0; b < a; ++b)
      if ((before[a].position - before[b].position).norm() < 1e-6f)
        EXPECT_LT((after[a].position - after[b].position).norm(), 1e-6f);
}

TEST(PhMeshModifiers, EdgesAreTakenOffAsMuchAsTheyAreWeighed) {
  Shape box;
  auto weight = box.add<PhMeshWeightComponent3d>();
  weight->setSource(PhMeshWeightSource::Picture);
  weight->setEnabled(false);
  auto bevel = box.add<PhMeshBevelComponent3d>();
  bevel->setWidth(0.1f);
  bevel->setSteps(1);
  bevel->setEdgeSlot(1);
  // How many vertices are still at a corner of the box.
  const auto corners = [](const std::shared_ptr<PhMesh3d> &mesh) {
    return std::ranges::count_if(mesh->vertices(), [](const auto &vertex) {
      const PhVector3f &p = vertex.position;
      return std::min({std::abs(p.x()), std::abs(p.y()), std::abs(p.z())}) >
             0.499f;
    });
  };
  const auto whole = box.drawn();
  EXPECT_EQ(bevel->status().severity, PhSeverity::Ok);
  ASSERT_EQ(whole->subMeshes().size(), 2u);
  EXPECT_EQ(whole->subMeshes()[1].materialSlotIndex, 1u);
  EXPECT_EQ(corners(whole), 0);
  EXPECT_EQ(box.drawn(), whole) << "nothing changed, nothing done";

  // Black: none of it.
  PhImage image(1, 1, PhPixelFormat::RGBA8);
  std::fill_n(image.data(), 4, uint8_t(0));
  image.data()[3] = 255;
  auto black = std::make_shared<PhImageTextureResource>();
  black->setImage(std::make_shared<PhImage>(std::move(image)));
  weight->setPicture(PhRef<PhTextureResource>(black));
  weight->setEnabled(true);
  EXPECT_EQ(corners(box.drawn()), 24);

  weight->setEnabled(false);
  bevel->setOver(100.0f);
  EXPECT_EQ(box.drawn(), box.mesh->mesh());
}

TEST(PhMeshModifiers, FacesGoOutAsFarAsTheyAreWeighed) {
  Sheet sheet;
  sheet.weight->change(&PhFalloff::direction, PhFalloffAxis::X, "direction");
  sheet.weight->setLength(2.0f);
  sheet.lift->setEnabled(false);
  auto extrude = sheet.add<PhMeshExtrudeComponent3d>();
  extrude->setFaces(PhMeshFaces::Triangles);
  extrude->setDistance(1.0f);
  extrude->setSideSlot(1);
  const auto made = sheet.drawn();
  EXPECT_EQ(extrude->status().severity, PhSeverity::Ok);
  ASSERT_EQ(made->subMeshes().size(), 2u);
  EXPECT_EQ(made->subMeshes()[1].materialSlotIndex, 1u);
  // Highest where all of it counts, and none where nothing does.
  const auto highestAt = [&](float x) {
    float highest = -1.0f;
    for (const auto &vertex : made->vertices())
      if (std::abs(vertex.position.x() - x) < 0.051f)
        highest = std::max(highest, vertex.position.y());
    return highest;
  };
  EXPECT_LT(highestAt(-1.0f), 0.05f);
  EXPECT_NEAR(highestAt(0.0f), 0.5f, 0.1f);
  EXPECT_GT(highestAt(1.0f), 0.95f);
  EXPECT_EQ(sheet.drawn(), made) << "nothing changed, nothing done";

  // What comes after it is weighed by the new points.
  auto mirror = sheet.add<PhMeshMirrorComponent3d>();
  mirror->setAxis(PhMeshDeformAxis::Y);
  mirror->setAt(1.0f);
  mirror->setCut(false);
  const auto both = sheet.drawn();
  EXPECT_EQ(trianglesIn(both), trianglesIn(made) * 2);
  EXPECT_NEAR(both->localBounds().max.y(), 2.0f, 1e-3f);
  mirror->setCut(true);
  mirror->setAt(5.0f);
  sheet.drawn();
  EXPECT_EQ(mirror->status().severity, PhSeverity::Warning);
}
