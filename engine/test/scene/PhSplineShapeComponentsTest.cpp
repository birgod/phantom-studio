// Meshes made of a spline in a scene: filled and given a thickness, or turned
// round an axis.

#include <core/PhMesh3d.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhSplineComponent3d.hpp>
#include <scene/3d/components/PhSplineShapeComponents3d.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

namespace {

class PhSplineShapeComponentsTest : public ::testing::Test {
protected:
  // A node with a spline of these corners under it.
  PhNode3d *spline(PhNode3d *parent, const std::vector<PhVector3f> &points,
                   bool closed) {
    PhNode3d *made = parent->createChild("Spline");
    auto line = std::make_shared<PhSplineComponent3d>();
    line->setClosed(closed);
    made->addComponent(line);
    for (const PhVector3f &at : points) {
      PhNode3d *point = made->createChild("Point");
      point->transform().setPosition(at);
      auto corner = std::make_shared<PhSplinePointComponent3d>();
      corner->setCorner(true);
      point->addComponent(corner);
    }
    return made;
  }
  PhNode3d *square(PhNode3d *parent, float half, float x = 0.0f) {
    return spline(parent,
                  {{x - half, -half, 0.0f},
                   {x + half, -half, 0.3f},
                   {x + half, half, 0.0f},
                   {x - half, half, -0.2f}},
                  true);
  }
  std::shared_ptr<PhMesh3d> drawn(const PhNode3d *of) {
    scene.advanceContent(now += 0.1);
    const auto *mesh = of->getComponent<PhMeshComponent3d>();
    const auto *made = mesh ? mesh->drawnMesh() : nullptr;
    return made && made->mesh() && made->mesh()->isValid() ? made->mesh()
                                                           : nullptr;
  }
  static double volume(const std::shared_ptr<PhMesh3d> &mesh) {
    if (!mesh)
      return 0.0;
    const auto *v =
        reinterpret_cast<const PhMesh3d::Vertex *>(mesh->vertexData().data());
    const auto *i =
        reinterpret_cast<const uint32_t *>(mesh->indexData().data());
    double sum = 0.0;
    for (uint32_t k = 0; k < mesh->indexCount(); k += 3)
      sum += v[i[k]].position.dot(
                 v[i[k + 1]].position.cross(v[i[k + 2]].position)) /
             6.0;
    return sum;
  }

  PhScene3d scene;
  double now = 0.0;
};

} // namespace

TEST_F(PhSplineShapeComponentsTest, ASplineIsFilledAndGivenAThickness) {
  PhNode3d *node = square(scene.rootNode(), 1.0f);
  node->createNodeComponent("ExtrudeComponent3d");
  auto *extrude = node->getComponent<PhExtrudeComponent3d>();
  ASSERT_TRUE(extrude);
  EXPECT_TRUE(node->getComponent<PhMeshRendererComponent3d>())
      << "it brings what draws it";
  extrude->setDepth(0.5f);
  const auto first = drawn(node);
  ASSERT_TRUE(first);
  EXPECT_NEAR(volume(first), 2.0, 1e-3) << "flat, however deep its points lie";
  EXPECT_EQ(extrude->status().severity, PhSeverity::Ok);
  // Not made again because the node goes somewhere.
  node->transform().setPosition({7, 0, 0});
  EXPECT_EQ(drawn(node), first);
  // As its points go.
  node->getChild(0)->transform().setPosition({-3, -1, 0});
  EXPECT_NEAR(volume(drawn(node)), 3.0, 1e-3);
}

TEST_F(PhSplineShapeComponentsTest, SplinesUnderItAreHolesOrFurtherParts) {
  PhNode3d *node = square(scene.rootNode(), 1.0f);
  node->createNodeComponent("ExtrudeComponent3d");
  node->getComponent<PhExtrudeComponent3d>()->setDepth(1.0f);
  PhNode3d *hole = square(node, 0.5f);
  EXPECT_NEAR(volume(drawn(node)), 3.0, 1e-3);
  hole->transform().setScale({0.5f, 0.5f, 0.5f});
  EXPECT_NEAR(volume(drawn(node)), 3.75, 1e-3);
  hole->transform().setPosition({3, 0, 0});
  EXPECT_NEAR(volume(drawn(node)), 4.25, 1e-3);
  hole->setActive(false);
  EXPECT_NEAR(volume(drawn(node)), 4.0, 1e-3);
}

TEST_F(PhSplineShapeComponentsTest, WithAWidthItIsTheLineThatIsThere) {
  PhNode3d *node = spline(scene.rootNode(), {{0, 0, 0}, {4, 0, 0}}, false);
  node->createNodeComponent("ExtrudeComponent3d");
  auto *extrude = node->getComponent<PhExtrudeComponent3d>();
  extrude->setDepth(1.0f);
  EXPECT_FALSE(drawn(node));
  EXPECT_EQ(extrude->status().severity, PhSeverity::Info);
  extrude->setLineWidth(1.0f);
  EXPECT_NEAR(volume(drawn(node)), 4.0 + std::numbers::pi / 4.0, 0.02);
}

TEST_F(PhSplineShapeComponentsTest, TheSidesHaveTheSecondMaterial) {
  PhNode3d *node = square(scene.rootNode(), 1.0f);
  node->createNodeComponent("ExtrudeComponent3d");
  auto *renderer = node->getComponent<PhMeshRendererComponent3d>();
  renderer->setMaterialAt(0, std::make_shared<PhPbrMaterial3dResource>());
  EXPECT_EQ(drawn(node)->subMeshes().size(), 1u);
  renderer->setMaterialAt(1, std::make_shared<PhPbrMaterial3dResource>());
  ASSERT_EQ(drawn(node)->subMeshes().size(), 2u);
  EXPECT_EQ(drawn(node)->subMeshes()[1].materialSlotIndex, 1u);
}

TEST_F(PhSplineShapeComponentsTest, AnothersSplineIsTurnedRoundItsOwnAxis) {
  PhNode3d *line = spline(scene.rootNode(), {{1, 0, 0}, {1, 2, 0}}, false);
  PhNode3d *node = scene.rootNode()->createChild("Lathe");
  node->createNodeComponent("LatheComponent3d");
  auto *lathe = node->getComponent<PhLatheComponent3d>();
  ASSERT_TRUE(lathe);
  EXPECT_FALSE(drawn(node));
  const std::string before = lathe->status().message;
  PhNode3d *empty = scene.rootNode()->createChild("Empty");
  lathe->setSpline(PhRef<PhNode3d>(empty));
  EXPECT_FALSE(drawn(node));
  EXPECT_NE(lathe->status().message, before) << "that one has none";

  lathe->setSpline(PhRef<PhNode3d>(line));
  lathe->setSides(256);
  EXPECT_NEAR(volume(drawn(node)), 2.0 * std::numbers::pi, 1e-2);
  EXPECT_EQ(lathe->status().severity, PhSeverity::Ok);
  // Further from this one's axis.
  line->transform().setPosition({1, 0, 0});
  EXPECT_NEAR(volume(drawn(node)), 8.0 * std::numbers::pi, 1e-2);
  lathe->setTurn(90.0f);
  EXPECT_NEAR(volume(drawn(node)), 2.0 * std::numbers::pi, 1e-2);
  lathe->setTurn(0.0f);
  EXPECT_FALSE(drawn(node));
  EXPECT_EQ(lathe->status().severity, PhSeverity::Info);
}

TEST_F(PhSplineShapeComponentsTest, AreSavedAsTheyAreSet) {
  PhExtrudeComponent3d extrude, extrude2;
  extrude.setDepth(0.7f);
  extrude.setLineWidth(0.1f);
  extrude.setBevel(0.05f);
  extrude.setBevelSteps(7);
  PhReflectionArchive::load(
      &extrude2, extrude2.typeInfo(),
      PhReflectionArchive::save(&extrude, extrude.typeInfo()));
  EXPECT_FLOAT_EQ(extrude2.depth(), 0.7f);
  EXPECT_FLOAT_EQ(extrude2.lineWidth(), 0.1f);
  EXPECT_FLOAT_EQ(extrude2.bevel(), 0.05f);
  EXPECT_EQ(extrude2.bevelSteps(), 7);

  PhLatheComponent3d lathe, lathe2;
  lathe.setTurn(120.0f);
  lathe.setStart(30.0f);
  lathe.setSides(12);
  lathe.setStep(0.2f);
  lathe.setSolid(false);
  PhReflectionArchive::load(
      &lathe2, lathe2.typeInfo(),
      PhReflectionArchive::save(&lathe, lathe.typeInfo()));
  EXPECT_FLOAT_EQ(lathe2.turn(), 120.0f);
  EXPECT_FLOAT_EQ(lathe2.start(), 30.0f);
  EXPECT_EQ(lathe2.sides(), 12);
  EXPECT_FLOAT_EQ(lathe2.step(), 0.2f);
  EXPECT_FALSE(lathe2.isSolid());
}
