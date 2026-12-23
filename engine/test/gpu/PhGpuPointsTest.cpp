#include <PhEngine.hpp>
#include <core/PhByteArray.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPointCloud.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <device/depthcamera/PhDepthCamera.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/points/PhPointsOperatorNodes.hpp>
#include <graph/nodes/points/PhPointsOutputNodes.hpp>
#include <graph/nodes/points/PhPointsSourceNodes.hpp>
#include <math/PhQuaternion.hpp>
#include <render/PhMeshCopies.hpp>
#include <render/PhPointOps.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Points that never leave the GPU, read back here to see what became of them.
namespace {

using Points = std::shared_ptr<PhGpuPoints>;
using Cloud = std::vector<PhPointCloud::Point>;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

class PhGpuPointsTest : public ::testing::Test {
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

bool PhGpuPointsTest::_engineReady = false;

PhPointCloud cloudOf(const Cloud &points) {
  PhPointCloud cloud;
  cloud.setPoints(points);
  return cloud;
}
Points sent(const Cloud &points) {
  return PhGpuPoints::fromCloud(cloudOf(points));
}

// All over a box two metres wide, each of another colour and intensity.
Cloud scattered(uint32_t count) {
  Cloud points(count);
  uint32_t state = 1;
  const auto next = [&] {
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(state >> 8) / 16777216.0f;
  };
  for (auto &point : points) {
    point.position = PhVector3f(next() * 2.0f - 1.0f, next() * 2.0f - 1.0f,
                                next() * 2.0f - 1.0f);
    point.color = PhColor(next(), next(), next(), 1.0f);
    point.intensity = next();
  }
  return points;
}

PhVector3f positionOf(const PhGpuPoint &p) {
  return {p.position[0], p.position[1], p.position[2]};
}
PhVector3f turned(const PhGpuPoint &p, const PhVector3f &v) {
  return PhQuaternionf(p.rotation[3], p.rotation[0], p.rotation[1],
                       p.rotation[2]) *
         v;
}
bool near(const PhVector3f &a, const PhVector3f &b, float by = 1e-4f) {
  return (a - b).norm() <= by;
}
bool within(const PhAABB &box, const PhVector3f &p, float by = 1e-4f) {
  if (!box.isValid())
    return false;
  for (int axis = 0; axis < 3; ++axis)
    if (p[axis] < box.min[axis] - by || p[axis] > box.max[axis] + by)
      return false;
  return true;
}
size_t shown(const std::vector<PhGpuPoint> &points) {
  return static_cast<size_t>(
      std::ranges::count_if(points, &PhGpuPoint::isShown));
}

PhMatrix4f matrixOf(const PhVector3f &move, const PhVector3f &degrees,
                    const PhVector3f &scale) {
  const Eigen::Affine3f by =
      Eigen::Translation3f(move.toEigen()) *
      PhQuaternionf::fromEulerYXZ(PhVector3f(degrees * (3.14159265f / 180.0f)))
          .toEigen() *
      Eigen::Scaling(scale.toEigen());
  return PhMatrix4f(by.matrix());
}

} // namespace

TEST_F(PhGpuPointsTest, ACloudComesThroughAsItIs) {
  const Cloud cloud = scattered(1000);
  const Points points = sent(cloud);
  ASSERT_TRUE(points);
  ASSERT_EQ(points->count(), 1000u);
  const auto read = points->read();
  ASSERT_EQ(read.size(), 1000u);
  for (size_t i = 0; i < read.size(); ++i) {
    const PhGpuPoint &p = read[i];
    ASSERT_TRUE(near(positionOf(p), cloud[i].position, 0.0f)) << i;
    ASSERT_NEAR(p.color[0], cloud[i].color.r, 0.003f) << i;
    ASSERT_NEAR(p.color[2], cloud[i].color.b, 0.003f) << i;
    ASSERT_EQ(p.intensity, cloud[i].intensity) << i;
    ASSERT_EQ(p.size, 1.0f) << i;
    ASSERT_EQ(p.rotation[3], 1.0f) << i;
    ASSERT_TRUE(within(points->bounds(), positionOf(p))) << i;
  }
}

TEST_F(PhGpuPointsTest, APointThatIsNowhereIsNotShown) {
  const float infinite = std::numeric_limits<float>::infinity();
  const auto read = sent({{{1.0f, 2.0f, 3.0f}},
                          {{kNaN, 0.0f, 0.0f}},
                          {{0.0f, 0.0f, -infinite}},
                          {{4.0f, 5.0f, 6.0f}}})
                        ->read();
  ASSERT_EQ(read.size(), 4u);
  EXPECT_TRUE(read[0].isShown());
  EXPECT_FALSE(read[1].isShown());
  EXPECT_FALSE(read[2].isShown());
  EXPECT_TRUE(read[3].isShown());
  EXPECT_FALSE(PhGpuPoints::fromCloud(PhPointCloud()));
  // Nor one that has become so, or whose colour is none.
  const Points one = sent({{{1.0f, 2.0f, 3.0f}}});
  EXPECT_EQ(
      shown(PhPointOps::transform(*one, matrixOf({kNaN, 0, 0}, {}, {1, 1, 1}))
                ->read()),
      0u);
  EXPECT_EQ(shown(PhPointOps::transform(
                      *one, matrixOf({0, -infinite, 0}, {}, {1, 1, 1}))
                      ->read()),
            0u);
  PhPointColoring none;
  none.color = PhColor(kNaN, 0.0f, 0.0f, 1.0f);
  EXPECT_EQ(shown(PhPointOps::color(*one, none)->read()), 0u);
}

TEST_F(PhGpuPointsTest, ACloudOfAnotherLayoutIsReadToo) {
  // Doubles, and nothing else.
  const double positions[] = {1.0, 2.0, 3.0, -4.0, 5.0, 6.0};
  PhPointCloud cloud;
  cloud.setPointData(PhByteArray(reinterpret_cast<const uint8_t *>(positions),
                                 sizeof(positions)),
                     2, 24,
                     {{"position", PhPointCloudAttributeFormat::Float64x3, 0}});
  const Points points = PhGpuPoints::fromCloud(cloud);
  ASSERT_TRUE(points);
  const auto read = points->read();
  ASSERT_EQ(read.size(), 2u);
  EXPECT_TRUE(near(positionOf(read[1]), {-4.0f, 5.0f, 6.0f}));
  EXPECT_EQ(read[1].color[1], 1.0f);
}

TEST_F(PhGpuPointsTest, TheyAreMovedAndTurnedButNotSizedByAMatrix) {
  const Cloud cloud = scattered(200);
  const Points points = sent(cloud);
  const PhMatrix4f by =
      matrixOf({1.0f, 2.0f, 3.0f}, {20.0f, 130.0f, -40.0f}, {2.0f, 2.0f, 2.0f});
  const Points moved = PhPointOps::transform(*points, by, 0.5f);
  ASSERT_TRUE(moved);
  const auto read = moved->read();
  const Eigen::Affine3f expected(by.toEigen());
  const PhVector3f up(Eigen::Vector3f(expected.linear().col(1).normalized()));
  for (size_t i = 0; i < read.size(); ++i) {
    ASSERT_TRUE(near(
        positionOf(read[i]),
        PhVector3f(Eigen::Vector3f(expected * cloud[i].position.toEigen()))));
    ASSERT_TRUE(near(turned(read[i], {0.0f, 1.0f, 0.0f}), up));
    ASSERT_EQ(read[i].size, 0.5f);
    ASSERT_TRUE(within(moved->bounds(), positionOf(read[i])));
  }
  EXPECT_EQ(moved->largest(), 0.5f);
  // And those they were made of are as they were.
  EXPECT_TRUE(near(positionOf(points->read()[7]), cloud[7].position, 0.0f));
  // One turn after another.
  const Points twice = PhPointOps::transform(
      *PhPointOps::transform(*points, matrixOf({}, {0, 90, 0}, {1, 1, 1})),
      matrixOf({}, {90, 0, 0}, {1, 1, 1}));
  const Eigen::Affine3f both((matrixOf({}, {90, 0, 0}, {1, 1, 1}).toEigen() *
                              matrixOf({}, {0, 90, 0}, {1, 1, 1}).toEigen())
                                 .eval());
  EXPECT_TRUE(near(turned(twice->read()[0], {0.3f, 0.5f, 0.8f}),
                   PhVector3f(Eigen::Vector3f(
                       both.linear() * Eigen::Vector3f(0.3f, 0.5f, 0.8f)))));
}

TEST_F(PhGpuPointsTest, FlattenedPointsAreStillShown) {
  const auto read = PhPointOps::transform(*sent(scattered(50)),
                                          matrixOf({}, {}, {1.0f, 0.0f, 1.0f}))
                        ->read();
  EXPECT_EQ(shown(read), 50u);
  for (const auto &p : read)
    EXPECT_EQ(p.position[1], 0.0f);
}

TEST_F(PhGpuPointsTest, NoiseMovesNearOnesAlikeAndNoFartherThanItSays) {
  // Pairs a millimetre apart.
  Cloud cloud = scattered(4000);
  for (size_t i = 0; i < cloud.size(); i += 2)
    cloud[i + 1].position = cloud[i].position + PhVector3f(0.001f, 0.0f, 0.0f);
  const Points points = sent(cloud);
  for (const auto target :
       {PhPointNoiseTarget::Position, PhPointNoiseTarget::Swirl}) {
    PhPointNoise noise;
    noise.target = target;
    noise.amount = PhVector3f(0.3f, 0.0f, 0.1f);
    noise.octaves = 3;
    const Points moved = PhPointOps::noise(*points, noise);
    const auto read = moved->read();
    double sum = 0.0, all = 0.0;
    for (size_t i = 0; i < read.size(); ++i) {
      const PhVector3f by = positionOf(read[i]) - cloud[i].position;
      ASSERT_LE(std::abs(by.x()), 0.3001f);
      ASSERT_LE(std::abs(by.y()), 1e-6f);
      ASSERT_LE(std::abs(by.z()), 0.1001f);
      ASSERT_TRUE(within(moved->bounds(), positionOf(read[i])));
      sum += by.x();
      all += std::abs(by.x());
      if (i % 2) {
        ASSERT_TRUE(
            near(by, positionOf(read[i - 1]) - cloud[i - 1].position, 0.02f));
      }
    }
    // To and fro alike, and not hardly at all.
    EXPECT_LT(std::abs(sum / 4000.0), 0.03);
    EXPECT_GT(all / 4000.0, 0.03);
    // The same again, but not with another seed or a while later.
    EXPECT_TRUE(near(positionOf(PhPointOps::noise(*points, noise)->read()[9]),
                     positionOf(read[9]), 0.0f));
    PhPointNoise other = noise;
    other.seed = 1;
    const auto seeded = PhPointOps::noise(*points, other)->read();
    other = noise;
    other.phase = 0.7f;
    const auto later = PhPointOps::noise(*points, other)->read();
    double changed = 0.0, went = 0.0;
    for (size_t i = 0; i < read.size(); ++i) {
      changed += (positionOf(seeded[i]) - positionOf(read[i])).norm();
      went += (positionOf(later[i]) - positionOf(read[i])).norm();
    }
    EXPECT_GT(changed / 4000.0, 0.03);
    EXPECT_GT(went / 4000.0, 0.03);
  }
}

TEST_F(PhGpuPointsTest, NoiseOfTheSizeLeavesThemWhereTheyAre) {
  const Cloud cloud = scattered(2000);
  PhPointNoise noise;
  noise.target = PhPointNoiseTarget::Size;
  noise.amount = PhVector3f(0.5f, 0.0f, 0.0f);
  const Points sized = PhPointOps::noise(*sent(cloud), noise);
  float low = 10.0f, high = 0.0f;
  const auto read = sized->read();
  for (size_t i = 0; i < read.size(); ++i) {
    ASSERT_TRUE(near(positionOf(read[i]), cloud[i].position, 0.0f));
    low = std::min(low, read[i].size);
    high = std::max(high, read[i].size);
  }
  EXPECT_GE(low, 0.5f);
  EXPECT_LT(low, 0.8f);
  EXPECT_LE(high, 1.5f);
  EXPECT_GT(high, 1.2f);
  EXPECT_LE(high, sized->largest());
}

TEST_F(PhGpuPointsTest, AFilterShowsThoseItSaysAndInvertedTheOthers) {
  const Cloud cloud = scattered(5000);
  const Points points = sent(cloud);
  const auto check = [&](PhPointFilter filter, auto stays) {
    size_t wrong = 0, kept = 0;
    const Points some = PhPointOps::filter(*points, filter);
    const auto read = some->read();
    ASSERT_EQ(read.size(), cloud.size());
    for (size_t i = 0; i < read.size(); ++i) {
      wrong += read[i].isShown() != stays(cloud[i]);
      kept += read[i].isShown();
      if (read[i].isShown()) {
        ASSERT_TRUE(within(some->bounds(), positionOf(read[i])));
      }
    }
    // A colour is only as exact as 8 bits.
    EXPECT_LE(wrong, filter.by == PhPointFilterBy::Color ? 30u : 0u);
    EXPECT_GT(kept, 100u);
    EXPECT_LT(kept, 4900u);
    filter.invert = true;
    EXPECT_EQ(shown(PhPointOps::filter(*points, filter)->read()), 5000 - kept);
  };
  PhPointFilter filter;
  filter.center = PhVector3f(0.25f, 0.0f, -0.5f);
  filter.size = PhVector3f(1.0f, 1.5f, 0.75f);
  check(filter, [&](const PhPointCloud::Point &p) {
    const PhVector3f d = p.position - filter.center;
    return std::abs(d.x()) <= 0.5f && std::abs(d.y()) <= 0.75f &&
           std::abs(d.z()) <= 0.375f;
  });
  filter.by = PhPointFilterBy::Sphere;
  filter.radius = 0.8f;
  check(filter, [&](const PhPointCloud::Point &p) {
    return (p.position - filter.center).norm() <= 0.8f;
  });
  filter.by = PhPointFilterBy::Color;
  filter.color = PhColor(0.9f, 0.2f, 0.1f, 1.0f);
  filter.tolerance = 0.3f;
  check(filter, [&](const PhPointCloud::Point &p) {
    return std::hypot(p.color.r - 0.9f, p.color.g - 0.2f, p.color.b - 0.1f) <=
           0.3f * std::sqrt(3.0f);
  });
  filter.by = PhPointFilterBy::Intensity;
  filter.range = PhVector2f(0.7f, 0.2f);
  check(filter, [&](const PhPointCloud::Point &p) {
    return p.intensity >= 0.2f && p.intensity <= 0.7f;
  });
}

TEST_F(PhGpuPointsTest, AShareIsThatManyAndAlwaysTheSameOnes) {
  const Points points = sent(scattered(20000));
  PhPointFilter filter;
  filter.by = PhPointFilterBy::Share;
  filter.share = 0.25f;
  const auto some = PhPointOps::filter(*points, filter)->read();
  EXPECT_NEAR(shown(some), 5000, 250);
  const auto again = PhPointOps::filter(*points, filter)->read();
  filter.seed = 5;
  const auto others = PhPointOps::filter(*points, filter)->read();
  size_t differ = 0, otherwise = 0;
  for (size_t i = 0; i < some.size(); ++i) {
    differ += some[i].isShown() != again[i].isShown();
    otherwise += some[i].isShown() != others[i].isShown();
  }
  EXPECT_EQ(differ, 0u);
  EXPECT_GT(otherwise, 5000u);
  filter.share = 0.0f;
  EXPECT_EQ(shown(PhPointOps::filter(*points, filter)->read()), 0u);
  filter.share = 1.0f;
  EXPECT_EQ(shown(PhPointOps::filter(*points, filter)->read()), 20000u);
}

TEST_F(PhGpuPointsTest, WhatOneFilterTookAwayTheNextDoesNotBringBack) {
  const Points points = sent({{{-1.0f, 0.0f, 0.0f}}, {{1.0f, 0.0f, 0.0f}}});
  PhPointFilter filter;
  filter.center = PhVector3f(1.0f, 0.0f, 0.0f);
  const Points right = PhPointOps::filter(*points, filter);
  filter.invert = true;
  EXPECT_EQ(shown(PhPointOps::filter(*right, filter)->read()), 0u);
  // Nor any other.
  EXPECT_EQ(shown(PhPointOps::noise(*right, {})->read()), 1u);
  EXPECT_EQ(shown(PhPointOps::color(*right, {})->read()), 1u);
  EXPECT_EQ(
      shown(PhPointOps::transform(*right, matrixOf({5, 5, 5}, {}, {1, 1, 1}))
                ->read()),
      1u);
}

TEST_F(PhGpuPointsTest, ColoursGoFromOneToTheOther) {
  const Points points = sent({{{0.0f, -1.0f, 0.0f}, PhColor::White, 0.0f},
                              {{3.0f, 0.0f, 4.0f}, PhColor::White, 0.5f},
                              {{0.0f, 9.0f, 0.0f}, PhColor::White, 2.0f}});
  PhPointColoring by;
  by.color = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
  by.colorTo = PhColor(0.0f, 0.0f, 1.0f, 1.0f);
  const auto blue = [&](PhPointColorBy how, PhVector2f range) {
    by.by = how;
    by.range = range;
    const auto read = PhPointOps::color(*points, by)->read();
    return PhVector3f(read[0].color[2], read[1].color[2], read[2].color[2]);
  };
  EXPECT_TRUE(near(blue(PhPointColorBy::Constant, {0, 1}), {0, 0, 0}));
  EXPECT_TRUE(near(blue(PhPointColorBy::Y, {-1, 3}), {0, 0.25f, 1}));
  // The other way about, and all at once.
  EXPECT_TRUE(near(blue(PhPointColorBy::Y, {3, -1}), {1, 0.75f, 0}));
  EXPECT_TRUE(near(blue(PhPointColorBy::Y, {0, 0}), {0, 1, 1}));
  EXPECT_TRUE(near(blue(PhPointColorBy::Intensity, {0, 1}), {0, 0.5f, 1}));
  EXPECT_TRUE(
      near(blue(PhPointColorBy::Distance, {0, 10}), {0.1f, 0.5f, 0.9f}));
  by.amount = 0.5f;
  by.by = PhPointColorBy::Constant;
  EXPECT_NEAR(PhPointOps::color(*points, by)->read()[0].color[1], 0.5f, 1e-5f);
  by.amount = 1.0f;
  by.multiply = true;
  by.color = PhColor(0.5f, 0.5f, 0.5f, 1.0f);
  const auto tinted = PhPointOps::color(*PhPointOps::color(*points, by), by);
  EXPECT_NEAR(tinted->read()[0].color[1], 0.25f, 1e-5f);
}

TEST_F(PhGpuPointsTest, MergedTheyFollowOneAnother) {
  const Cloud first = scattered(100), second = scattered(777);
  PhPointFilter none;
  none.by = PhPointFilterBy::Share;
  none.share = 0.0f;
  const Points a = sent(first), b = sent(second);
  const std::vector<Points> all = {a, nullptr, PhPointOps::filter(*a, none), b};
  const Points together = PhPointOps::merge(all);
  ASSERT_TRUE(together);
  const auto read = together->read();
  ASSERT_EQ(read.size(), 977u);
  EXPECT_EQ(shown(read), 877u);
  EXPECT_TRUE(near(positionOf(read[99]), first[99].position, 0.0f));
  EXPECT_FALSE(read[100].isShown());
  EXPECT_TRUE(near(positionOf(read[200]), second[0].position, 0.0f));
  EXPECT_TRUE(near(positionOf(read[976]), second[776].position, 0.0f));
  for (const auto &p : read)
    ASSERT_TRUE(within(together->bounds(), positionOf(p)));
  EXPECT_FALSE(PhPointOps::merge({}));
}

TEST_F(PhGpuPointsTest, ThoseHeldStayWhateverIsMadeAfter) {
  const Cloud cloud = scattered(3000);
  const Points points = sent(cloud);
  const Points held =
      PhPointOps::transform(*points, matrixOf({10, 0, 0}, {}, {1, 1, 1}));
  // Let go of at once, so its room is another's the next time.
  for (int i = 0; i < 20; ++i) {
    const Points passing = PhPointOps::transform(
        *points, matrixOf({float(i), 5, 0}, {}, {1, 1, 1}));
    ASSERT_TRUE(near(positionOf(passing->read()[42]),
                     cloud[42].position + PhVector3f(float(i), 5, 0), 1e-5f));
  }
  const auto read = held->read();
  for (size_t i = 0; i < read.size(); ++i)
    ASSERT_TRUE(near(positionOf(read[i]),
                     cloud[i].position + PhVector3f(10, 0, 0), 1e-5f));
}

TEST_F(PhGpuPointsTest, OnAMeshTheyStandAlongItsNormals) {
  PhGraphScene graph;
  auto *node = static_cast<PhPointsFromMeshNode *>(
      graph.graph().addNode(std::make_shared<PhPointsFromMeshNode>()));
  const auto shape = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(2.0f, 64, 32));
  node->setMesh(PhRef<PhMesh3dResource>(shape));
  node->setCount(6000);
  graph.start();
  graph.update(1.0 / 60.0);
  const auto made = [&] {
    return node->findOutput("points")->value().getAs<PhGpuPoints>();
  };
  const Points points = made();
  ASSERT_TRUE(points) << node->status().message;
  const auto read = points->read();
  ASSERT_EQ(read.size(), 6000u);
  PhVector3f sum(0, 0, 0);
  for (const auto &p : read) {
    const PhVector3f at = positionOf(p);
    ASSERT_NEAR(at.norm(), 2.0f, 0.02f);
    ASSERT_TRUE(near(turned(p, {0, 1, 0}), at * (1.0f / at.norm()), 0.06f));
    ASSERT_TRUE(within(points->bounds(), at));
    sum = sum + at;
  }
  // As many on every side.
  EXPECT_LT((sum * (1.0f / 6000.0f)).norm(), 0.08f);
  // The same while nothing changes; others with another seed.
  graph.update(1.0 / 60.0);
  EXPECT_EQ(made(), points);
  node->setSeed(3);
  graph.update(1.0 / 60.0);
  EXPECT_NE(made(), points);
  EXPECT_FALSE(near(positionOf(made()->read()[0]), positionOf(read[0]), 1e-3f));

  node->setPlacing(PhPointsOnMesh::Vertices);
  graph.update(1.0 / 60.0);
  const auto vertices = shape->mesh()->vertices();
  const auto each = made()->read();
  ASSERT_EQ(each.size(), vertices.size());
  for (size_t i = 0; i < each.size(); ++i)
    ASSERT_TRUE(near(positionOf(each[i]), vertices[i].position, 0.0f));

  node->setMesh({});
  graph.update(1.0 / 60.0);
  EXPECT_FALSE(made());
  graph.stop();
}

TEST_F(PhGpuPointsTest, ADepthImageIsThePointsTheCpuMakesOfIt) {
  // Another size than its lens was measured on, holes, and readings too near
  // and too far.
  const int w = 61, h = 47;
  auto depth = std::make_shared<PhImage>(w, h, PhPixelFormat::R32F);
  auto color = std::make_shared<PhImage>(w, h, PhPixelFormat::BGR8);
  auto *values = reinterpret_cast<float *>(depth->data());
  for (int i = 0; i < w * h; ++i) {
    values[i] = i % 7 == 0    ? 0.0f
                : i % 11 == 0 ? kNaN
                              : 0.2f + 0.001f * float(i % 5000);
    color->data()[i * 3] = uint8_t(i);
    color->data()[i * 3 + 1] = uint8_t(i / 3);
    color->data()[i * 3 + 2] = uint8_t(255 - i % 256);
  }
  PhDepthFrame frame;
  frame.depth = depth;
  frame.color = color;
  frame.minRange = 0.3f;
  frame.intrinsics.width = 122;
  frame.intrinsics.height = 94;
  frame.intrinsics.fx = frame.intrinsics.fy = 100.0f;
  frame.intrinsics.cx = 60.0f;
  frame.intrinsics.cy = 45.0f;
  PhDepthToPoints maker;
  const auto check = [&](const PhDepthOps::PointCloudParams &params) {
    const PhPointCloud expected = PhDepthOps::depthToPointCloud(frame, params);
    const Points points = maker.make(frame, params);
    ASSERT_TRUE(points);
    std::vector<PhGpuPoint> read = points->read();
    std::erase_if(read, [](const PhGpuPoint &p) { return !p.isShown(); });
    ASSERT_EQ(read.size(), expected.pointCount());
    ASSERT_GT(read.size(), 50u);
    for (uint32_t i = 0; i < read.size(); ++i) {
      PhVector3f position;
      PhColor own;
      float intensity = 0.0f;
      expected.readPosition(i, position);
      expected.readColor(i, own);
      expected.readIntensity(i, intensity);
      ASSERT_TRUE(near(positionOf(read[i]), position, 1e-5f)) << i;
      ASSERT_NEAR(read[i].color[0], own.r, 1e-5f) << i;
      ASSERT_NEAR(read[i].color[1], own.g, 1e-5f) << i;
      ASSERT_NEAR(read[i].color[2], own.b, 1e-5f) << i;
      ASSERT_EQ(read[i].intensity, intensity) << i;
      ASSERT_TRUE(within(points->bounds(), position)) << i;
    }
  };
  check({.stride = 1});
  check({.stride = 3});
  check({.stride = 2, .minDepth = 0.5f, .maxDepth = 1.5f});
  check({.stride = 1, .axes = PhSensorAxes::Optical});
  frame.intrinsics.distortion = PhLensDistortion::BrownConrady;
  frame.intrinsics.coeffs = {-0.2f, 0.05f, 0.001f, 0.002f};
  check({.stride = 1});
  frame.color.reset();
  check({.stride = 1});
}

TEST_F(PhGpuPointsTest, ASurveyCountsWhatIsShown) {
  PhPointSurvey survey;
  EXPECT_FALSE(survey.isPending());
  const auto ask = [&](const PhGpuPoints &points) {
    EXPECT_TRUE(survey.ask(points));
    EXPECT_FALSE(survey.ask(points));
    std::optional<PhPointSurvey::Result> result;
    for (int i = 0; i < 2000 && !(result = survey.take()); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_TRUE(result);
    EXPECT_FALSE(survey.isPending());
    return result.value_or(PhPointSurvey::Result());
  };
  // One group, more than one, and more than one group of those.
  for (const uint32_t count : {1u, 255u, 257u, 70000u, 300u}) {
    const Cloud cloud = scattered(count);
    const auto result = ask(*sent(cloud));
    PhAABB box;
    Eigen::Vector3d sum(0, 0, 0);
    for (const auto &p : cloud) {
      box.expand(p.position);
      sum += p.position.toEigen().cast<double>();
    }
    EXPECT_EQ(result.count, count);
    EXPECT_EQ(result.largest, 1.0f);
    EXPECT_TRUE(near(result.min, box.min, 0.0f)) << count;
    EXPECT_TRUE(near(result.max, box.max, 0.0f)) << count;
    EXPECT_TRUE(
        near(result.center,
             PhVector3f(Eigen::Vector3f((sum / double(count)).cast<float>())),
             1e-4f))
        << count;
  }
  PhPointFilter filter;
  filter.by = PhPointFilterBy::Share;
  filter.share = 0.0f;
  EXPECT_EQ(ask(*PhPointOps::filter(*sent(scattered(600)), filter)).count, 0u);
}

TEST_F(PhGpuPointsTest, CopiesStandOnThemAsEachIsTurnedAndSized) {
  const Points points =
      sent({{{1.0f, 0.0f, 0.0f}}, {{2.0f, 0.0f, 0.0f}}, {{9.0f, 0.0f, 0.0f}}});
  PhPointFilter filter;
  filter.center = PhVector3f(9.0f, 0.0f, 0.0f);
  filter.invert = true;
  const Points on =
      PhPointOps::transform(*PhPointOps::filter(*points, filter),
                            matrixOf({0, 0, 0}, {0, 0, 90}, {1, 1, 1}), 2.0f);
  // Each as it is in its place.
  PhMeshCopy still;
  still.rows[0] = still.rows[5] = still.rows[10] = 1.0f;
  std::ranges::fill(still.color, 1.0f);
  PhMeshCopies copies;
  copies.setCopies(std::vector<PhMeshCopy>(3, still));
  PhMeshCopies::Source source;
  source.kind = PhMeshCopies::Source::Kind::Points;
  source.points = on->buffer().get();
  source.layout = PhPointLayout::Full;
  source.count = on->count();
  source.version = 1;
  ASSERT_TRUE(copies.place(PhMatrix4f::Identity(), 3, source));
  const auto read = copies.read();
  ASSERT_EQ(read.size(), 3u);
  const auto column = [&](int copy, int axis) {
    return PhVector3f(read[copy].rows[axis], read[copy].rows[4 + axis],
                      read[copy].rows[8 + axis]);
  };
  // A quarter turn about Z takes X to Y and Y to -X.
  EXPECT_TRUE(near(column(0, 0), {0, 2, 0}));
  EXPECT_TRUE(near(column(0, 1), {-2, 0, 0}));
  EXPECT_TRUE(near(column(0, 2), {0, 0, 2}));
  EXPECT_TRUE(near(column(1, 3), {0, 2, 0}));
  // The one that is not shown has none.
  EXPECT_TRUE(near(column(2, 0), {0, 0, 0}, 0.0f));
}

TEST_F(PhGpuPointsTest, ParticlesAreBornOnlyOnThoseShown) {
  Cloud cloud;
  for (int i = 0; i < 1000; ++i)
    cloud.push_back({{float(i), 0.0f, 0.0f},
                     PhColor(0.0f, float(i % 2), 0.0f, 1.0f),
                     0.0f});
  PhPointFilter filter;
  filter.center = PhVector3f(150.0f, 0.0f, 0.0f);
  filter.size = PhVector3f(300.0f, 1.0f, 1.0f);
  // Turned, they set off that way.
  const Points some =
      PhPointOps::transform(*PhPointOps::filter(*sent(cloud), filter),
                            matrixOf({}, {90, 0, 0}, {1, 1, 1}));
  PhParticleSettings settings;
  settings.rate = 0.0f;
  settings.burst = 4000;
  settings.lifetime = PhVector2f(100.0f, 100.0f);
  settings.speed = PhVector2f(1.0f, 1.0f);
  settings.spread = 0.0f;
  settings.gravity = PhVector3f(0, 0, 0);
  PhParticleSystem system;
  system.setSettings(std::make_shared<const PhParticleSettings>(settings));
  system.moveTo(0.05, {});
  PhParticleSystem::Source source;
  source.kind = PhParticleSystem::Source::Kind::Points;
  source.points = some->buffer().get();
  source.layout = PhPointLayout::Full;
  source.count = some->count();
  do
    ASSERT_TRUE(system.prepare(source));
  while (system.isBehind());
  const PhVector3f way = turned(some->read()[0], {0, 1, 0});
  size_t alive = 0;
  for (const auto &p : system.read()) {
    if (p.age >= p.life)
      continue;
    ++alive;
    ASSERT_LE(p.position[0], 300.5f);
    ASSERT_TRUE(
        near({p.velocity[0], p.velocity[1], p.velocity[2]}, way, 1e-3f));
  }
  EXPECT_GE(alive, 3990u);
}

namespace {

// A cloud drawn by a camera in front of it.
PhImage drawn(const std::shared_ptr<PhPointCloudResource> &resource,
              PhPointShape shape, PhPointSizeUnit unit, float size) {
  constexpr int kSize = 160;
  PhScene3d scene;
  scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto *eye = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
  eye->transform().setPosition({0.0f, 0.5f, -4.0f});
  eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
  auto camera = std::make_shared<PhCameraComponent3d>();
  eye->addComponent(camera);
  camera->setResolution({kSize, kSize});
  camera->setPerspective(50.0f, 0.1f, 100.0f);
  scene.setRuntimeCamera(camera.get());
  auto *shown = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Cloud"));
  auto look = std::make_shared<PhPointCloudRendererComponent3d>();
  look->setPointCloud(PhRef<PhPointCloudResource>(resource));
  look->setPointShape(shape);
  look->setSizeUnit(unit);
  look->setPointSize(size);
  shown->addComponent(look);
  scene.load();
  scene.advanceContent(1.0 / 60.0);
  PhScene3dRenderer renderer;
  renderer.setSize(kSize, kSize);
  renderer.setClearColor(scene.clearColor());
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(scene) || !renderer.image())
    return {};
  const PhImage &made = *renderer.image();
  PhImage image(made.width(), made.height(), PhPixelFormat::RGBA8);
  std::memcpy(image.data(), made.data(),
              size_t(made.width()) * made.height() * 4);
  return image;
}

int differing(const PhImage &a, const PhImage &b) {
  if (!a.isValid() || !b.isValid())
    return -1;
  int count = 0;
  for (int i = 0; i < a.width() * a.height(); ++i) {
    int worst = 0;
    for (int channel = 0; channel < 3; ++channel)
      worst = std::max(worst, std::abs(int(a.data()[i * 4 + channel]) -
                                       int(b.data()[i * 4 + channel])));
    count += worst > 2;
  }
  return count;
}
int lit(const PhImage &image) {
  int count = 0;
  for (int i = 0; i < image.width() * image.height(); ++i)
    count += image.data()[i * 4] + image.data()[i * 4 + 1] +
                 image.data()[i * 4 + 2] >
             0;
  return count;
}

} // namespace

TEST_F(PhGpuPointsTest, TheyAreDrawnAsTheCloudWouldBe) {
  const Cloud cloud = scattered(400);
  Cloud half;
  for (const auto &p : cloud)
    if (p.position.x() >= 0.0f)
      half.push_back(p);
  auto all = std::make_shared<PhPointCloudResource>();
  all->setPointCloud(cloudOf(cloud));
  auto right = std::make_shared<PhPointCloudResource>();
  right->setPointCloud(cloudOf(half));
  auto onGpu = std::make_shared<PhPointCloudResource>();
  auto rightOnGpu = std::make_shared<PhPointCloudResource>();
  onGpu->setGpuPoints(sent(cloud));
  PhPointFilter filter;
  filter.center = PhVector3f(5.0f, 0.0f, 0.0f);
  filter.size = PhVector3f(10.0f, 10.0f, 10.0f);
  rightOnGpu->setGpuPoints(PhPointOps::filter(*sent(cloud), filter));
  EXPECT_EQ(onGpu->pointCount(), 400u);
  EXPECT_EQ(onGpu->pointCloud()->pointCount(), 0u);
  struct Look {
    PhPointShape shape;
    PhPointSizeUnit unit;
    float size;
  };
  for (const Look &look :
       {Look{PhPointShape::Round, PhPointSizeUnit::Pixels, 5.0f},
        Look{PhPointShape::Square, PhPointSizeUnit::Metres, 0.1f},
        Look{PhPointShape::Cube, PhPointSizeUnit::Metres, 0.1f}}) {
    const auto of = [&](const std::shared_ptr<PhPointCloudResource> &one,
                        float size) {
      return drawn(one, look.shape, look.unit, size);
    };
    const PhImage expected = of(all, look.size);
    EXPECT_GT(lit(expected), 1000);
    EXPECT_EQ(differing(expected, of(onGpu, look.size)), 0);
    const PhImage some = of(right, look.size);
    EXPECT_GT(differing(expected, some), 500);
    EXPECT_EQ(differing(some, of(rightOnGpu, look.size)), 0);
    // Half as large of their own as all of them half as large.
    auto small = std::make_shared<PhPointCloudResource>();
    small->setGpuPoints(
        PhPointOps::transform(*sent(cloud), PhMatrix4f::Identity(), 0.5f));
    EXPECT_EQ(differing(of(all, look.size * 0.5f), of(small, look.size)), 0);
  }
}

TEST_F(PhGpuPointsTest, AnAssetGoesFromTheOneToTheOther) {
  PhPointCloudResource asset;
  asset.setPointCloud(cloudOf(scattered(10)));
  EXPECT_EQ(asset.takeDraw().layout, PhPointLayout::Packed);
  const uint64_t before = asset.version();
  asset.setGpuPoints(sent(scattered(20)));
  EXPECT_NE(asset.version(), before);
  EXPECT_EQ(asset.takeDraw().layout, PhPointLayout::Full);
  EXPECT_EQ(asset.takeDraw().count, 20u);
  EXPECT_TRUE(asset.localBounds().isValid());
  // Nobody but the GPU has them: no empty file in their place.
  EXPECT_FALSE(asset.saveSource("/nonexistent/points.ply"));
  asset.setPointCloud(cloudOf(scattered(30)));
  EXPECT_EQ(asset.takeDraw().layout, PhPointLayout::Packed);
  EXPECT_EQ(asset.takeDraw().count, 30u);
  asset.setGpuPoints(nullptr);
  EXPECT_EQ(asset.pointCount(), 0u);
}

namespace {

// Has a cloud on its output, as a sensor's node does.
class CloudNode : public PhGraphNode {
public:
  CloudNode() {
    addOutput("pointCloud", "pointCloud");
    setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  }
  void give(const Cloud &points) {
    findOutput("pointCloud")
        ->setValue(PhVariant(std::make_shared<PhPointCloud>(cloudOf(points))));
  }
};

class PhPointsGraphTest : public PhGpuPointsTest {
protected:
  template <typename T> T *add() {
    return static_cast<T *>(graph.graph().addNode(std::make_shared<T>()));
  }
  void wire(PhGraphNode *from, const char *output, PhGraphNode *to,
            const char *input) {
    ASSERT_NE(graph.graph().connectByPortNames(from, output, to, input),
              nullptr);
  }
  void step(int times = 1) {
    for (int i = 0; i < times; ++i)
      graph.update(1.0 / 60.0);
  }
  static Points of(const PhGraphNode *node) {
    return node->findOutput("points")->value().getAs<PhGpuPoints>();
  }

  PhGraphScene graph;
};

} // namespace

TEST_F(PhPointsGraphTest, ACloudGoesThroughAChainIntoAnAsset) {
  auto *source = add<CloudNode>();
  auto *move = add<PhTransformPointsNode>();
  auto *filter = add<PhFilterPointsNode>();
  auto *out = add<PhPointsToResourceNode>();
  wire(source, "pointCloud", move, "points");
  wire(move, "points", filter, "points");
  wire(filter, "points", out, "points");
  // But not back: that would have to wait for the GPU.
  EXPECT_EQ(
      graph.graph().connectByPortNames(move, "points", source, "pointCloud"),
      nullptr);
  auto asset = std::make_shared<PhPointCloudResource>();
  out->setPointCloud(PhRef<PhPointCloudResource>(asset));
  move->setTranslation({10.0f, 0.0f, 0.0f});
  filter->setCenter({11.0f, 0.0f, 0.0f});
  graph.start();
  step();
  EXPECT_FALSE(of(move));
  EXPECT_EQ(move->status().severity, PhSeverity::Info);
  EXPECT_EQ(asset->pointCount(), 0u);

  source->give({{{0.0f, 0.0f, 0.0f}}, {{1.0f, 0.0f, 0.0f}}});
  step();
  ASSERT_TRUE(of(filter));
  EXPECT_EQ(move->status().severity, PhSeverity::Ok);
  EXPECT_EQ(asset->pointCount(), 2u);
  EXPECT_EQ(asset->takeDraw().buffer, of(filter)->buffer());
  auto read = of(filter)->read();
  EXPECT_FALSE(read[0].isShown());
  EXPECT_TRUE(read[1].isShown());
  // Held still, nothing is made anew, once they have said they are ready.
  step();
  const Points held = of(filter);
  const uint64_t version = asset->version();
  step(3);
  EXPECT_EQ(of(filter), held);
  EXPECT_EQ(asset->version(), version);
  // A setting changed, and all after it is.
  move->setTranslation({11.0f, 0.0f, 0.0f});
  step();
  read = of(filter)->read();
  EXPECT_TRUE(read[0].isShown());
  EXPECT_FALSE(read[1].isShown());
  EXPECT_NE(asset->version(), version);
  // Nor is another cloud gone through twice for having another count.
  step(2);
  source->give(scattered(50));
  step();
  const Points once = of(filter);
  EXPECT_EQ(asset->pointCount(), 50u);
  step(2);
  EXPECT_EQ(of(filter), once);
  graph.stop();
}

TEST_F(PhPointsGraphTest, NoiseGoesOnWhileItPlaysAndTheSameWayAgain) {
  auto *source = add<CloudNode>();
  auto *noise = add<PhNoisePointsNode>();
  wire(source, "pointCloud", noise, "points");
  noise->setAmount({1.0f, 1.0f, 1.0f});
  noise->setSpeed(1.0f);
  source->give(scattered(10));
  graph.start();
  step(30);
  const auto first = of(noise)->read();
  step();
  const Points next = of(noise);
  EXPECT_FALSE(near(positionOf(next->read()[3]), positionOf(first[3]), 1e-5f));
  graph.stop();
  graph.start();
  step(30);
  EXPECT_TRUE(
      near(positionOf(of(noise)->read()[3]), positionOf(first[3]), 1e-4f));
  // Standing still it costs nothing.
  noise->setSpeed(0.0f);
  step(2);
  const Points still = of(noise);
  step(5);
  EXPECT_EQ(of(noise), still);
  graph.stop();
}

TEST_F(PhPointsGraphTest, MergeHasAsManyPinsAsItIsToldAndKeepsTheirWires) {
  auto *one = add<CloudNode>();
  auto *two = add<CloudNode>();
  auto *merge = add<PhMergePointsNode>();
  merge->setPinCount(3);
  wire(one, "pointCloud", merge, "in1");
  wire(two, "pointCloud", merge, "in3");
  one->give(scattered(5));
  graph.start();
  step();
  ASSERT_TRUE(of(merge));
  EXPECT_EQ(of(merge)->count(), 5u);
  two->give(scattered(7));
  step();
  EXPECT_EQ(of(merge)->count(), 12u);
  const std::string id = merge->findInput("in3")->id();
  merge->setPinCount(2);
  EXPECT_EQ(merge->findInput("in3"), nullptr);
  merge->setPinCount(3);
  ASSERT_NE(merge->findInput("in3"), nullptr);
  EXPECT_EQ(merge->findInput("in3")->id(), id);
  merge->setPinCount(100);
  EXPECT_EQ(merge->pinCount(), PhMergePointsNode::MostPins);
  graph.stop();
}

TEST_F(PhPointsGraphTest, AnAnswerAboutThemComesInItsOwnTime) {
  auto *source = add<CloudNode>();
  auto *survey = add<PhAnalyzePointsNode>();
  wire(source, "pointCloud", survey, "points");
  graph.start();
  const auto count = [&] {
    return survey->findOutput("count")->value().toReal();
  };
  const auto until = [&](double wanted) {
    for (int i = 0; i < 2000 && count() != wanted; ++i) {
      step();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return count() == wanted;
  };
  source->give({{{1.0f, 2.0f, 3.0f}}, {{3.0f, 2.0f, 1.0f}}});
  EXPECT_TRUE(until(2.0));
  const auto center = survey->findOutput("center")->value().getAs<PhVector3f>();
  ASSERT_TRUE(center);
  EXPECT_TRUE(near(*center, {2.0f, 2.0f, 2.0f}));
  EXPECT_FALSE(survey->needsGraphTick());
  // Many at once: the last is what it ends at.
  for (int i = 1; i < 20; ++i) {
    source->give(scattered(uint32_t(i) * 10));
    step();
  }
  EXPECT_TRUE(until(190.0));
  step(3);
  EXPECT_EQ(count(), 190.0);
  graph.stop();
}
