#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/geometry/PhGeometryLineNodes.hpp>
#include <graph/nodes/geometry/PhGeometryNodes.hpp>
#include <render/PhFur.hpp>
#include <render/PhShadingMode.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSkin3dResource.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhFurComponent3d.hpp>
#include <scene/3d/components/PhGeometryGraphComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMotionBlurComponent3d.hpp>
#include <scene/3d/components/PhSkinComponent3d.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// Where the GPU puts the strands of a fur, read back.
namespace {

class PhFurTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhFurTest::_engineReady = false;

// One that grows on a mesh, without a scene.
struct Patch {
  std::shared_ptr<PhMesh3dResource> mesh;
  PhFurRoots::Groom groom;
  PhFur::Style style;
  PhFur::Swing swing;
  PhMatrix4f matrix = PhMatrix4f::Identity();
  PhFur fur;
  double now = 0.0;

  explicit Patch(std::shared_ptr<PhMesh3d> shape)
      : mesh(std::make_shared<PhMesh3dResource>(std::move(shape))) {
    groom.count = 300;
    groom.guides = 200;
    style.length = 0.2f;
    style.lengthSpread = 0.0f;
  }
  void grow(const PhFurRoots::Lines &lines = {}) {
    fur.setRoots(PhFurRoots::grow(*mesh->mesh(), groom, lines));
  }
  void go(double passed) {
    const auto view = mesh->view();
    PhFur::Skin skin;
    skin.vertices = view.vertexBuffer();
    skin.layout = view.vertexLayout();
    skin.version = mesh->version();
    skin.matrix = matrix;
    now += passed;
    ASSERT_TRUE(fur.update(skin, style, swing, {}, {}, now, passed));
  }
  void play(double seconds) {
    for (int i = 0; i < int(std::lround(seconds * 60.0)); ++i)
      go(1.0 / 60.0);
  }
  // The points of each strand.
  std::vector<std::vector<Eigen::Vector3f>> strands() const {
    const auto points = fur.readPoints();
    const size_t each = fur.pointCount();
    std::vector<std::vector<Eigen::Vector3f>> all(points.size() / each);
    for (size_t i = 0; i < all.size(); ++i)
      for (size_t k = 0; k < each; ++k)
        all[i].push_back(points[i * each + k].toEigen().head<3>());
    return all;
  }
};

float lengthOf(const std::vector<Eigen::Vector3f> &strand) {
  float length = 0.0f;
  for (size_t i = 1; i < strand.size(); ++i)
    length += (strand[i] - strand[i - 1]).norm();
  return length;
}

// Of the tips from the roots, in the middle.
Eigen::Vector3f tipsOf(const Patch &patch) {
  Eigen::Vector3f sum = Eigen::Vector3f::Zero();
  const auto all = patch.strands();
  for (const auto &strand : all)
    sum += strand.back() - strand.front();
  return sum / float(std::max<size_t>(all.size(), 1));
}

TEST_F(PhFurTest, StandsAsItIsCombedAndIsAsLongAsItSays) {
  Patch patch(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  patch.groom.comb = PhVector3f(1.0f, 0.0f, 0.0f);
  patch.groom.combSpread = 0.0f;
  patch.style.points = 16;
  patch.grow();
  patch.go(0.0);
  const auto all = patch.strands();
  ASSERT_EQ(all.size(), 300u);
  for (const auto &strand : all) {
    EXPECT_NEAR(strand.front().y(), 0.0f, 1e-4f);
    EXPECT_NEAR(lengthOf(strand), 0.2f, 0.004f);
    EXPECT_GT(strand.back().y(), 0.05f);
    EXPECT_GT(strand.back().x(), strand.front().x() + 0.05f);
    EXPECT_NEAR(strand.back().z(), strand.front().z(), 1e-3f);
  }
}

TEST_F(PhFurTest, LengthsAreMetresWhateverTheScale) {
  Patch patch(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  patch.matrix = PhMatrix4f(Eigen::Affine3f(Eigen::Scaling(5.0f)).matrix());
  patch.grow();
  patch.go(0.0);
  float far = 0.0f;
  for (const auto &strand : patch.strands()) {
    EXPECT_NEAR(lengthOf(strand), 0.2f, 0.01f);
    far = std::max(far, std::abs(strand.front().x()));
  }
  EXPECT_GT(far, 2.0f);
}

TEST_F(PhFurTest, StaysOnAMeshThatBends) {
  Patch patch(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  patch.grow();
  patch.go(0.0);
  const auto before = patch.strands();
  // The same triangles, stood up on one side.
  auto bent = std::make_shared<PhMesh3d>(*patch.mesh->mesh());
  std::vector<PhMesh3d::Vertex> vertices(bent->vertices().begin(),
                                         bent->vertices().end());
  const Eigen::AngleAxisf turn(1.2f, Eigen::Vector3f::UnitZ());
  for (auto &vertex : vertices) {
    vertex.position =
        PhVector3f(Eigen::Vector3f(turn * vertex.position.toEigen()));
    vertex.normal = PhVector3f(Eigen::Vector3f(turn * vertex.normal.toEigen()));
  }
  bent->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      uint32_t(vertices.size()));
  patch.mesh->setMesh(bent);
  patch.go(0.0);
  const auto after = patch.strands();
  ASSERT_EQ(before.size(), after.size());
  for (size_t i = 0; i < before.size(); ++i)
    for (size_t k = 0; k < before[i].size(); ++k)
      EXPECT_LT((turn * before[i][k] - after[i][k]).norm(), 2e-3f);
}

TEST_F(PhFurTest, LiesStillUntilItIsMovedAndSettlesAgain) {
  Patch patch(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  patch.swing.isOn = true;
  patch.grow();
  patch.play(0.5);
  const Eigen::Vector3f still = tipsOf(patch);
  patch.play(0.5);
  EXPECT_LT((tipsOf(patch) - still).norm(), 1e-3f);
  // Pulled aside, the tips stay behind, and are where they were later on.
  Eigen::Affine3f place = Eigen::Affine3f::Identity();
  float behind = 0.0f;
  for (int i = 0; i < 6; ++i) {
    place.translate(Eigen::Vector3f(0.05f, 0.0f, 0.0f));
    patch.matrix = PhMatrix4f(place.matrix());
    patch.go(1.0 / 60.0);
    behind = std::max(behind, still.x() - tipsOf(patch).x());
  }
  EXPECT_GT(behind, 0.02f);
  for (const auto &strand : patch.strands())
    EXPECT_NEAR(lengthOf(strand), 0.2f, 0.01f);
  patch.play(3.0);
  EXPECT_LT((tipsOf(patch) - still).norm(), 2e-3f);
}

TEST_F(PhFurTest, HangsAnotherWayWhenItIsTurnedOver) {
  Patch patch(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  patch.groom.lean = 0.0f;
  patch.groom.bend = 0.0f;
  patch.swing.isOn = true;
  patch.swing.stiffness = 1.5f;
  patch.swing.tipStiffness = 0.5f;
  patch.grow();
  patch.play(0.2);
  EXPECT_GT(tipsOf(patch).y(), 0.19f);
  for (int i = 1; i <= 60; ++i) {
    patch.matrix =
        PhMatrix4f(Eigen::Affine3f(Eigen::AngleAxisf(float(i) / 60.0f * 1.5708f,
                                                     Eigen::Vector3f::UnitZ()))
                       .matrix());
    patch.go(1.0 / 60.0);
  }
  patch.play(3.0);
  // Out of a wall, and down.
  EXPECT_LT(tipsOf(patch).y(), -0.05f);
}

TEST_F(PhFurTest, WindLaysItOver) {
  Patch patch(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  patch.swing.isOn = true;
  patch.grow();
  patch.play(0.2);
  const Eigen::Vector3f still = tipsOf(patch);
  PhParticleSystem::Force wind;
  wind.id = 1;
  wind.force.kind = PhParticleForceKind::Wind;
  wind.force.strength = 8.0f;
  wind.force.grip = 10.0f;
  wind.axis = PhVector3f(0.0f, 0.0f, 1.0f);
  wind.halfSize = PhVector3f(10.0f, 10.0f, 10.0f);
  patch.swing.forces = {wind};
  patch.play(1.0);
  EXPECT_GT(tipsOf(patch).z(), still.z() + 0.02f);
}

TEST_F(PhFurTest, GoesRoundWhatTouchesIt) {
  Patch patch(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  patch.groom.count = 2000;
  patch.groom.guides = 2000;
  patch.groom.lean = 0.0f;
  patch.swing.isOn = true;
  patch.grow();
  patch.play(0.1);
  PhParticleSystem::Collider ball;
  ball.id = 7;
  ball.shape = PhParticleSystem::Collider::Shape::Capsule;
  ball.size = PhVector3f(0.2f, 0.0f, 0.2f);
  const auto into = [&](const auto &strand) {
    const Eigen::Vector3f middle = ball.matrix.toEigen().col(3).head<3>();
    float in = 0.0f;
    for (const auto &point : strand)
      in = std::max(in, 0.2f - (point - middle).norm());
    return in;
  };
  for (int i = 0; i <= 60; ++i) {
    const Eigen::Vector3f at(0.0f, 0.5f - 0.25f * float(i) / 60.0f, 0.0f);
    ball.matrix =
        PhMatrix4f(Eigen::Affine3f(Eigen::Translation3f(at)).matrix());
    patch.swing.colliders = {ball};
    patch.go(1.0 / 60.0);
  }
  patch.play(0.3);
  size_t within = 0;
  const auto all = patch.strands();
  for (const auto &strand : all)
    within += into(strand) > 0.03f;
  EXPECT_LT(within, all.size() / 50);
}

TEST_F(PhFurTest, IsPutDownAnewWhereItJumpsTo) {
  Patch patch(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  patch.swing.isOn = true;
  patch.grow();
  patch.play(0.2);
  const Eigen::Vector3f still = tipsOf(patch);
  patch.matrix = PhMatrix4f(
      Eigen::Affine3f(Eigen::Translation3f(50.0f, 0.0f, 0.0f)).matrix());
  patch.go(1.0 / 60.0);
  EXPECT_LT((tipsOf(patch) - still).norm(), 1e-3f);
}

TEST_F(PhFurTest, ClumpsComeTogetherAtTheTip) {
  Patch patch(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  patch.groom.count = 2000;
  patch.groom.clumpSize = 0.1f;
  patch.groom.combSpread = 0.0f;
  const auto apart = [&](bool atTip) {
    const auto all = patch.strands();
    const auto &roots = patch.fur.roots()->strands();
    float sum = 0.0f;
    for (size_t i = 0; i < all.size(); ++i) {
      const auto &own = all[i], &middle = all[roots[i].clump];
      sum += atTip ? (own.back() - middle.back()).norm()
                   : (own.front() - middle.front()).norm();
    }
    return sum / float(all.size());
  };
  patch.grow();
  patch.go(0.0);
  EXPECT_NEAR(apart(true), apart(false), 0.005f);
  patch.style.clump = 1.0f;
  patch.go(0.0);
  EXPECT_LT(apart(true), 0.1f * apart(false));
}

TEST_F(PhFurTest, HangsDownOverTheBody) {
  Patch patch(PhPrimitiveMesh3d::makeSphereGeometry(0.1f, 32, 16));
  patch.style.length = patch.groom.length = 0.4f;
  patch.style.lengthSpread = 0.5f;
  patch.style.points = 24;
  patch.groom.hang = 0.8f;
  patch.grow();
  patch.go(0.0);
  for (const auto &strand : patch.strands()) {
    EXPECT_LT(strand.back().y(), strand.front().y());
    for (const auto &point : strand)
      EXPECT_GT(point.norm(), 0.085f);
  }
}

TEST_F(PhFurTest, GrowsAlongLinesAndAsLongAsThey) {
  Patch patch(PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f));
  patch.style.points = 32;
  PhFurRoots::Lines lines;
  for (int x = -2; x <= 2; ++x)
    for (int z = -2; z <= 2; ++z)
      lines.push_back({{0.4f * float(x), 0.0f, 0.4f * float(z)},
                       {0.4f * float(x), 0.2f, 0.4f * float(z)},
                       {0.4f * float(x), 0.2f, 0.4f * float(z) + 0.2f}});
  patch.grow(lines);
  patch.go(0.0);
  const Eigen::Vector3f tip = tipsOf(patch);
  EXPECT_NEAR(tip.y(), 0.2f, 0.02f);
  EXPECT_NEAR(tip.z(), 0.2f, 0.03f);
  EXPECT_NEAR(tip.x(), 0.0f, 0.02f);
}

TEST_F(PhFurTest, HasMovedOnlyWhereItDid) {
  Patch patch(PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
  patch.grow();
  patch.go(0.0);
  EXPECT_FALSE(patch.fur.hasMoved(patch.now, patch.now));
  const uint64_t version = patch.fur.version();
  patch.go(0.1);
  EXPECT_EQ(patch.fur.version(), version);
  const double before = patch.now;
  patch.matrix = PhMatrix4f(
      Eigen::Affine3f(Eigen::Translation3f(0.1f, 0.0f, 0.0f)).matrix());
  patch.go(0.1);
  EXPECT_NE(patch.fur.version(), version);
  EXPECT_TRUE(patch.fur.hasMoved(patch.now, before));
  EXPECT_FALSE(patch.fur.hasMoved(patch.now, before - 0.1));
}

// ── In a scene ───────────────────────────────────────────────────────────────

struct Scene {
  PhScene3d scene;
  PhNode3d *node = scene.createNode("Ball");
  std::shared_ptr<PhMesh3dResource> mesh = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 32, 16));
  std::shared_ptr<PhFurComponent3d> fur = std::make_shared<PhFurComponent3d>();

  Scene() {
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(mesh));
    node->addComponent(shape);
    fur->change(&PhFurRoots::Groom::count, 500u, "strands");
    node->addComponent(fur);
  }
};

TEST_F(PhFurTest, GrowsBesideAMeshInAScene) {
  Scene s;
  s.scene.updateContent();
  EXPECT_EQ(s.fur->fur().strandCount(), 500u) << s.fur->status().message;
  // Five hundred do not hide it.
  EXPECT_EQ(s.fur->status().severity, PhSeverity::Info);
  s.fur->change(&PhFurRoots::Groom::count, 100000u, "strands");
  s.scene.updateContent();
  EXPECT_EQ(s.fur->status().severity, PhSeverity::Ok);
  const PhAABB bounds = s.fur->drawnBounds();
  ASSERT_TRUE(bounds.isValid());
  EXPECT_GT(bounds.max.x(), 0.5f);
  for (const PhVector4f &point : s.fur->fur().readPoints())
    for (int i = 0; i < 3; ++i) {
      EXPECT_GE(point[i], bounds.min[i]);
      EXPECT_LE(point[i], bounds.max[i]);
    }
}

TEST_F(PhFurTest, SwingsOnlyWhileTheScenePlays) {
  Scene s;
  s.fur->change(&PhFur::Style::length, 0.2f, "length");
  s.fur->change(&PhFur::Swing::tipStiffness, 2.0f, "tipStiffness");
  s.scene.updateContent();
  const auto rest = s.fur->fur().readPoints();
  s.scene.start();
  for (int i = 0; i < 10; ++i) {
    s.node->transform().setPosition({0.05f * float(i), 0.0f, 0.0f});
    s.scene.step(1.0 / 60.0);
    s.scene.updateContent();
  }
  const auto swung = s.fur->fur().readPoints();
  s.scene.stop();
  s.node->transform().setPosition({0.0f, 0.0f, 0.0f});
  s.scene.updateContent();
  const auto again = s.fur->fur().readPoints();
  ASSERT_EQ(rest.size(), again.size());
  ASSERT_EQ(rest.size(), swung.size());
  float lag = 0.0f, off = 0.0f;
  for (size_t i = 0; i < rest.size(); ++i) {
    lag = std::max(lag, (swung[i].toEigen().head<3>() -
                         Eigen::Vector3f(0.45f, 0.0f, 0.0f) -
                         rest[i].toEigen().head<3>())
                            .norm());
    off = std::max(off, (again[i].toEigen() - rest[i].toEigen()).norm());
  }
  EXPECT_GT(lag, 0.02f);
  EXPECT_LT(off, 1e-4f);
}

TEST_F(PhFurTest, SaysWhyNothingGrows) {
  PhScene3d scene;
  auto fur = std::make_shared<PhFurComponent3d>();
  scene.createNode("Empty")->addComponent(fur);
  scene.updateContent();
  EXPECT_EQ(fur->fur().strandCount(), 0u);
  EXPECT_EQ(fur->status().severity, PhSeverity::Info);
  Scene s;
  s.fur->change(&PhFurRoots::Groom::materialSlot, 5, "materialSlot");
  s.scene.updateContent();
  EXPECT_EQ(s.fur->status().severity, PhSeverity::Warning);
}

// On the GPU, where the CPU never sees how the mesh is bent: and at once,
// though the skin is listed after the fur.
TEST_F(PhFurTest, GoesWithTheBonesOfABody) {
  Scene s;
  s.mesh->mesh()->setInfluences(
      std::vector<PhMesh3d::Influence>(s.mesh->vertexCount()));
  auto *skeleton = s.scene.rootNode()->createChild("Skeleton");
  auto *bone = skeleton->createChild("Bone");
  auto joints = std::make_shared<PhSkin3dResource>();
  joints->setJoints({{"Bone", PhMatrix4f::Identity()}});
  auto skin = std::make_shared<PhSkinComponent3d>();
  skin->setSkin(PhRef<PhSkin3dResource>(joints));
  skin->setSkeleton(PhRef<PhNode3d>(skeleton));
  s.node->addComponent(skin);
  s.scene.updateContent();
  const auto before = s.fur->fur().readPoints();
  ASSERT_FALSE(before.empty());
  bone->transform().setPosition({2.0f, 1.0f, 0.0f});
  s.scene.updateContent();
  const auto after = s.fur->fur().readPoints();
  ASSERT_EQ(before.size(), after.size());
  for (size_t i = 0; i < before.size(); ++i) {
    EXPECT_NEAR(after[i].x() - before[i].x(), 2.0f, 2e-3f);
    EXPECT_NEAR(after[i].y() - before[i].y(), 1.0f, 2e-3f);
  }
}

TEST_F(PhFurTest, FollowsTheLinesOfAnotherNode) {
  Scene s;
  // One line, as a Geometry Graph shows it, in a node that is turned.
  std::vector<PhMesh3d::Vertex> vertices(3);
  vertices[0].position = PhVector3f(0.5f, 0.0f, 0.0f);
  vertices[1].position = PhVector3f(0.7f, 0.0f, 0.0f);
  vertices[2].position = PhVector3f(0.9f, 0.0f, 0.0f);
  const uint32_t indices[] = {0, 1, 1, 2};
  auto lines = std::make_shared<PhMesh3d>();
  lines->setTopology(PhMesh3d::Topology::Lines);
  lines->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(PhMesh3d::Vertex)),
      3);
  lines->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices), sizeof(indices)),
      4);
  auto *node = s.scene.createNode("Lines");
  node->transform().setRotation(
      PhQuaternionf(PhVector3f(0.0f, 0.0f, 1.0f), 1.5707963f));
  auto shape = std::make_shared<PhMeshComponent3d>();
  shape->setMesh(PhRef<PhMesh3dResource>(
      std::make_shared<PhMesh3dResource>(std::move(lines))));
  node->addComponent(shape);
  s.fur->setGuides(PhRef<PhNode3d>(node));
  s.fur->change(&PhFurRoots::Groom::reach, 0.1f, "guideReach");
  s.fur->change(&PhFurRoots::Groom::count, 50000u, "strands");
  s.fur->change(&PhFur::Style::lengthSpread, 0.0f, "lengthSpread");
  s.scene.updateContent();
  const auto points = s.fur->fur().readPoints();
  const size_t each = s.fur->fur().pointCount();
  ASSERT_GT(points.size(), 100 * each);
  // At the top of the ball, upwards, and as long as the line.
  for (size_t i = 0; i < points.size(); i += each) {
    EXPECT_GT(points[i].y(), 0.45f);
    EXPECT_NEAR(
        (points[i + each - 1].toEigen() - points[i].toEigen()).head<3>().norm(),
        0.4f, 0.01f);
  }
}

// Shown by a node that is listed after the fur, which still has them at once.
TEST_F(PhFurTest, FollowsTheLinesOfAGeometryGraph) {
  Scene s;
  auto *node = s.scene.createNode("Lines");
  node->addComponent(std::make_shared<PhMeshComponent3d>());
  auto asset = std::make_shared<PhGeometryGraphResource>();
  auto shown = std::make_shared<PhGeometryGraphComponent3d>();
  shown->setGraph(PhRef<PhGeometryGraphResource>(asset));
  node->addComponent(shown);
  const auto show = [&](const std::string &points) {
    PhGraph graph;
    graph.setFamily(PhGeometryGraphResource::kFamily);
    auto curve = std::make_shared<PhGeometryCurveNode>();
    auto output = std::make_shared<PhGeometryOutputNode>();
    curve->setPoints(points);
    curve->setRound(false);
    graph.addNode(curve);
    graph.addNode(output);
    ASSERT_TRUE(graph.connect(curve->findOutput("geometry"),
                              output->findInput("geometry")));
    asset->setModel(PhGraphArchive::saveGraph(graph));
  };
  s.fur->setGuides(PhRef<PhNode3d>(node));
  s.fur->change(&PhFurRoots::Groom::reach, 0.1f, "guideReach");
  s.fur->change(&PhFurRoots::Groom::count, 50000u, "strands");
  s.fur->change(&PhFur::Style::lengthSpread, 0.0f, "lengthSpread");
  for (const float length : {0.4f, 0.8f}) {
    show("0 0.5 0\n0 " + std::to_string(0.5f + length) + " 0");
    // The nodes are worked out on a thread of their own.
    for (int i = 0; i < 200; ++i) {
      s.scene.updateContent();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const auto points = s.fur->fur().readPoints();
    const size_t each = s.fur->fur().pointCount();
    ASSERT_GT(points.size(), 100 * each) << shown->status().message;
    for (size_t i = 0; i < points.size(); i += each)
      EXPECT_NEAR((points[i + each - 1].toEigen() - points[i].toEigen())
                      .head<3>()
                      .norm(),
                  length, 0.01f);
  }
}

// ── Pictures ─────────────────────────────────────────────────────────────────

constexpr int kSize = 128;

// A ball with white fur, lit from the camera, before nothing.
struct Stage : Scene {
  PhCameraComponent3d *camera = nullptr;
  std::shared_ptr<PhRenderTextureResource> target =
      std::make_shared<PhRenderTextureResource>();
  PhNode3d *light = nullptr;

  Stage() {
    fur->change(&PhFurRoots::Groom::count, 60000u, "strands");
    fur->change(&PhFur::Style::length, 0.1f, "length");
    fur->setWidth(0.002f);
    fur->change(&PhFurMaterial3d::Look::rootColor,
                PhColor(0.9f, 0.9f, 0.9f, 1.0f), "rootColor");
    fur->change(&PhFurMaterial3d::Look::tipColor,
                PhColor(0.9f, 0.9f, 0.9f, 1.0f), "tipColor");
    light = scene.createNode("Light");
    light->transform().setPosition({0.0f, 0.0f, -5.0f});
    light->transform().lookAt(PhVector3f::Zero());
    auto sun = std::make_shared<PhLightComponent3d>();
    sun->setIntensity(3.0f);
    sun->setCastShadows(true);
    light->addComponent(sun);
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    target->setSize(kSize, kSize);
    target->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    target->postProcessChain().setToneMapping(PhToneMapping::None);
    auto eye = std::make_shared<PhCameraComponent3d>();
    camera = eye.get();
    auto *at = scene.createNode("Camera");
    at->addComponent(eye);
    at->transform().setPosition({0.0f, 0.0f, -3.0f});
    at->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({kSize, kSize});
    camera->setPerspective(40.0f, 0.1f, 100.0f);
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
    scene.setRuntimeCamera(camera);
    scene.load();
  }
  PhImage at(double time) {
    scene.advanceContent(time);
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    EXPECT_TRUE(renderer.render(scene));
    const auto image = target->acquireImage();
    if (!image || !image->isValid())
      return {};
    PhImage copy(kSize, kSize, PhPixelFormat::RGBA8);
    std::memcpy(copy.data(), image->data(), size_t(kSize) * kSize * 4);
    return copy;
  }
};

// How bright it is on the whole, and how many pixels are at all.
std::pair<float, int> lightOf(const PhImage &image) {
  float sum = 0.0f;
  int lit = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      const PhColor color = image.getPixel(x, y);
      for (const float part : {color.r, color.g, color.b})
        sum += std::pow(part, 2.2f) / 3.0f; // as light adds up
      lit += color.r + color.g + color.b > 0.1f;
    }
  return {sum / (kSize * kSize), lit};
}

TEST_F(PhFurTest, IsSeenAndLit) {
  Stage stage;
  // The ball itself, which no light gets through.
  auto skin = std::make_shared<PhMeshRendererComponent3d>();
  auto black = std::make_shared<PhPbrMaterial3dResource>();
  black->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  skin->setMaterialAt(0, black);
  stage.node->addComponent(skin);
  const PhImage front = stage.at(1.0);
  if (!front.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const auto [bright, lit] = lightOf(front);
  // As large as a ball of 0.55 m is there, or more.
  EXPECT_GT(lit, 2700);
  EXPECT_GT(bright, 0.05f);
  // From behind it only its edge is.
  stage.light->transform().setPosition({0.0f, 0.0f, 5.0f});
  stage.light->transform().lookAt(PhVector3f::Zero());
  const auto [behind, edge] = lightOf(stage.at(1.0));
  EXPECT_LT(behind, 0.5f * bright);
  EXPECT_GT(edge, 50);
  const PhImage again = stage.at(1.0);
  EXPECT_LT(again.getPixel(kSize / 2, kSize / 2).r, 0.1f);
}

// A thick one is about as light as a plain surface of its color, whatever that
// is: darker for the shadows in it, and more so where less light gets on.
TEST_F(PhFurTest, IsOfTheColorItIsGiven) {
  Stage stage;
  auto skin = std::make_shared<PhMeshRendererComponent3d>();
  auto plain = std::make_shared<PhPbrMaterial3dResource>();
  skin->setMaterialAt(0, plain);
  stage.node->addComponent(skin);
  stage.fur->change(&PhFurRoots::Groom::count, 400000u, "strands");
  const auto middle = [&] {
    const PhImage image = stage.at(1.0);
    float sum = 0.0f;
    for (int y = -8; y < 8 && image.isValid(); ++y)
      for (int x = -8; x < 8; ++x)
        sum += std::pow(image.getPixel(kSize / 2 + x, kSize / 2 + y).r, 2.2f);
    return sum / 256.0f;
  };
  for (const float shade : {0.9f, 0.7f, 0.45f}) {
    const PhColor color(shade, shade, shade, 1.0f);
    plain->setBaseColor(color);
    stage.fur->change(&PhFurMaterial3d::Look::rootColor, color, "rootColor");
    stage.fur->change(&PhFurMaterial3d::Look::tipColor, color, "tipColor");
    stage.fur->setEnabled(false);
    const float bare = middle();
    stage.fur->setEnabled(true);
    const float furred = middle();
    if (bare <= 0.0f)
      GTEST_SKIP() << "offscreen render unavailable";
    EXPECT_GT(furred, 0.35f * bare) << shade;
    EXPECT_LT(furred, 1.2f * bare) << shade;
  }
}

// Where only shapes are to be seen it is there as well, and as grey as they.
TEST_F(PhFurTest, IsGreyWhereOnlyShapesAreSeen) {
  Stage stage;
  const PhColor red(0.9f, 0.1f, 0.1f, 1.0f);
  stage.fur->change(&PhFurMaterial3d::Look::rootColor, red, "rootColor");
  stage.fur->change(&PhFurMaterial3d::Look::tipColor, red, "tipColor");
  stage.scene.advanceContent(1.0);
  const auto seen = [&](PhShadingMode mode) {
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    renderer.setShadingMode(mode);
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    PhColor sum(0.0f, 0.0f, 0.0f, 0.0f);
    if (!renderer.render(stage.scene) || !renderer.image())
      return sum;
    for (int y = -8; y < 8; ++y)
      for (int x = -8; x < 8; ++x) {
        const PhColor at =
            renderer.image()->getPixel(kSize / 2 + x, kSize / 2 + y);
        sum.r += at.r / 256.0f;
        sum.g += at.g / 256.0f;
        sum.b += at.b / 256.0f;
        sum.a += 1.0f / 256.0f;
      }
    return sum;
  };
  const PhColor simple = seen(PhShadingMode::Simple);
  if (simple.a == 0.0f)
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(simple.r, simple.g + 0.1f);
  const PhColor plain = seen(PhShadingMode::Solid);
  EXPECT_GT(plain.g, 0.1f);
  EXPECT_NEAR(plain.r, plain.g, 0.02f);
  EXPECT_NEAR(plain.b, plain.g, 0.02f);
}

TEST_F(PhFurTest, LooksTheSameWithSeveralSamplesAPixel) {
  Stage stage;
  const PhImage one = stage.at(1.0);
  if (!one.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  stage.camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::MSAA4x);
  const PhImage several = stage.at(1.0);
  ASSERT_TRUE(several.isValid());
  EXPECT_NEAR(lightOf(several).first / lightOf(one).first, 1.0f, 0.1f);
}

TEST_F(PhFurTest, LooksAboutTheSameFromFarOff) {
  // Of fewer strands, each wider, and of fewer points.
  Stage stage;
  const PhImage near = stage.at(1.0);
  if (!near.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  stage.camera->node()->transform().setPosition({0.0f, 0.0f, -12.0f});
  const PhImage far = stage.at(1.0);
  const float share = lightOf(far).first / lightOf(near).first;
  EXPECT_NEAR(share, 1.0f / 16.0f, 0.02f);
}

TEST_F(PhFurTest, CastsAShadow) {
  Stage stage;
  // Behind it, with nothing but the fur in the way.
  auto *wall = stage.scene.createNode("Wall");
  auto shape = std::make_shared<PhMeshComponent3d>();
  shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(4.0f, 4.0f, 0.1f))));
  wall->addComponent(shape);
  auto shown = std::make_shared<PhMeshRendererComponent3d>();
  auto white = std::make_shared<PhPbrMaterial3dResource>();
  shown->setMaterialAt(0, white);
  wall->addComponent(shown);
  wall->transform().setPosition({0.0f, 0.0f, 1.0f});
  stage.light->transform().setPosition({-3.0f, 0.0f, -5.0f});
  stage.light->transform().lookAt(PhVector3f::Zero());
  const PhImage with = stage.at(1.0);
  if (!with.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  stage.fur->setCastShadows(false);
  const PhImage without = stage.at(1.0);
  EXPECT_LT(lightOf(with).first, 0.97f * lightOf(without).first);
}

TEST_F(PhFurTest, IsBlurredAsFarAsItMoves) {
  Stage stage;
  auto blur = std::make_shared<PhMotionBlurComponent3d>();
  blur->setShutterAngle(360.0f);
  blur->setMaxBlur(0.3f);
  stage.scene.createNode("Blur")->addComponent(blur);
  const PhImage still = stage.at(1.0);
  if (!still.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const auto widthOf = [](const PhImage &image) {
    int count = 0;
    for (int x = 0; x < kSize; ++x)
      count += image.getPixel(x, kSize / 2).r > 0.02f;
    return count;
  };
  stage.node->transform().setPosition({-0.4f, 0.0f, 0.0f});
  stage.at(2.0);
  stage.node->transform().setPosition({0.0f, 0.0f, 0.0f});
  // 0.4 m are 23 pixels there.
  const PhImage moved = stage.at(2.0 + 1.0 / 60.0);
  EXPECT_GT(widthOf(moved), widthOf(still) + 12);
}

} // namespace
