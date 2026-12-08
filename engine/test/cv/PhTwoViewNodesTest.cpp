#include <calibration/PhTwoView.hpp>
#include <core/PhImage.hpp>
#include <core/PhTensor.hpp>
#include <math/PhCameraIntrinsics.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/cv/PhCameraFromPointsNode.hpp>
#include <scene/graph/nodes/cv/PhEpipolarLinesNode.hpp>
#include <scene/graph/nodes/cv/PhFundamentalMatrixNode.hpp>

#include <cmath>
#include <iostream>
#include <random>
#include <vector>

#include <Eigen/Dense>
#include <gtest/gtest.h>

// Two views of places known to the test: where each place is, and both
// cameras, are written down first, and what the nodes find has to come back to
// them.
namespace {

PhCameraIntrinsics lens() {
  PhCameraIntrinsics k;
  k.width = 1280;
  k.height = 720;
  k.fx = 1000.0f;
  k.fy = 1004.0f;
  k.cx = 650.0f;
  k.cy = 352.0f;
  return k;
}

// Places in a box in front of both cameras, the second camera 40 cm to the
// right and turned in.
struct Scene {
  std::vector<Eigen::Vector3f> places;
  Eigen::Matrix4f second = Eigen::Matrix4f::Identity(); // first -> second

  explicit Scene(int count, unsigned seed = 4) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> across(-1.0f, 1.0f);
    std::uniform_real_distribution<float> deep(2.5f, 4.5f);
    for (int i = 0; i < count; ++i)
      places.emplace_back(across(random), 0.6f * across(random), deep(random));
    second.topLeftCorner<3, 3>() =
        Eigen::AngleAxisf(-0.12f, Eigen::Vector3f::UnitY()).toRotationMatrix();
    second.topRightCorner<3, 1>() = Eigen::Vector3f(-0.4f, 0.02f, 0.05f);
  }

  static Eigen::Vector2f seen(const Eigen::Vector3f &p) {
    const PhVector2f pixel = lens().project(PhVector3f(p.x(), p.y(), p.z()));
    return {pixel.x(), pixel.y()};
  }

  // Rows of x, y, x, y: the first `wrong` of them a place in one picture and
  // some other place in the other.
  std::shared_ptr<PhTensor> matches(int wrong, float grain = 0.3f) const {
    std::mt19937 random(9);
    std::normal_distribution<float> noise(0.0f, grain);
    std::vector<float> rows;
    for (size_t i = 0; i < places.size(); ++i) {
      const Eigen::Vector3f other = static_cast<int>(i) < wrong
                                        ? places[(i * 7 + 3) % places.size()]
                                        : places[i];
      const Eigen::Vector3f there = (second * other.homogeneous()).head<3>();
      const Eigen::Vector2f a = seen(places[i]);
      const Eigen::Vector2f b = seen(there);
      rows.insert(rows.end(), {a.x() + noise(random), a.y() + noise(random),
                               b.x() + noise(random), b.y() + noise(random)});
    }
    return PhTensor::fromFloats({static_cast<int64_t>(places.size()), 4},
                                rows.data());
  }

  // The fundamental matrix the scene has: K^-T [t]x R K^-1.
  Eigen::Matrix3f truth() const {
    const PhCameraIntrinsics k = lens();
    Eigen::Matrix3f K;
    K << k.fx, 0, k.cx, 0, k.fy, k.cy, 0, 0, 1;
    const Eigen::Vector3f t = second.topRightCorner<3, 1>();
    Eigen::Matrix3f cross;
    cross << 0, -t.z(), t.y(), t.z(), 0, -t.x(), -t.y(), t.x(), 0;
    return K.inverse().transpose() * cross * second.topLeftCorner<3, 3>() *
           K.inverse();
  }
};

// Pixels from the line F says a pair should lie on, in the second picture.
float offLine(const Eigen::Matrix3f &F, const float *row) {
  const Eigen::Vector3f line = F * Eigen::Vector3f(row[0], row[1], 1.0f);
  return std::abs(line.dot(Eigen::Vector3f(row[2], row[3], 1.0f))) /
         std::hypot(line.x(), line.y());
}

Eigen::Matrix3f matrixOf(const PhTensor &tensor) {
  Eigen::Matrix3f m;
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      m(r, c) = tensor.floatData()[3 * r + c];
  return m;
}

} // namespace

TEST(PhRansacAttempts, IsWhatTheFormulaSays) {
  // log(0.001) / log(1 - 0.5^8)
  EXPECT_EQ(phRansacAttempts(0.5, 8), 1765);
  EXPECT_EQ(phRansacAttempts(1.0, 8), 1);
  EXPECT_LT(phRansacAttempts(0.9, 8), 20);
  EXPECT_GT(phRansacAttempts(0.3, 8), 100000);
  EXPECT_EQ(phRansacAttempts(0.0, 8), 1 << 24);
  // So few agree that 1 - share^8 is 1 in doubles: still very many, not one.
  EXPECT_EQ(phRansacAttempts(0.004, 8), 1 << 24);
}

// From pairs, a third of them wrong: F, and only the right ones kept.
TEST(PhFundamentalMatrixNode, KeepsThePairsThatAgreeAndTheirGeometry) {
  const Scene scene(240);
  const int wrong = 80;
  PhFundamentalMatrixNode node;
  node.setAttempts(5000);
  node.findInput("matches")->setValue(PhVariant(scene.matches(wrong)));
  node.process();
  ASSERT_EQ(node.findOutput("error")->value().toString(), "");
  const auto F = node.findOutput("fundamental")->value().getAs<PhTensor>();
  const auto inliers = node.findOutput("inliers")->value().getAs<PhTensor>();
  ASSERT_NE(F, nullptr);
  ASSERT_NE(inliers, nullptr);
  const double kept = node.findOutput("count")->value().toDouble();
  std::cout << "kept " << kept << " of " << scene.places.size() << ", rms "
            << node.findOutput("rms")->value().toDouble() << " px\n";
  // A wrong pair can land near its line by chance, and which sample wins
  // depends on rounding: arm64's Eigen keeps a few more than x64's.
  EXPECT_GE(kept, 240 - wrong - 4);
  EXPECT_LE(kept, 240 - wrong + 8);
  EXPECT_LT(node.findOutput("rms")->value().toDouble(), 0.6);
  EXPECT_FALSE(node.findOutput("flat")->value().toBool());

  // Each right pair is on the line the true geometry gives it: the matrix
  // found is the scene's, up to scale.
  const Eigen::Matrix3f truth = scene.truth();
  const auto right = scene.matches(0, 0.0f);
  double worst = 0.0;
  for (int64_t i = 0; i < right->dim(0); ++i)
    worst = std::max<double>(worst,
                             offLine(matrixOf(*F), right->floatData() + 4 * i));
  EXPECT_LT(worst, 1.5);
  for (int64_t i = 0; i < right->dim(0); ++i)
    EXPECT_LT(offLine(truth, right->floatData() + 4 * i), 1e-2f);
}

TEST(PhFundamentalMatrixNode, SaysWhatItIsGiven) {
  PhFundamentalMatrixNode node;
  node.findInput("matches")->setValue(
      PhVariant(PhTensor::zeros({5, 3}, PhTensorDType::Float32)));
  node.process();
  EXPECT_NE(node.findOutput("error")->value().toString(), "");
  EXPECT_FALSE(node.findOutput("fundamental")->value().getAs<PhTensor>());
}

// The lines drawn: the right pairs' dots lie on their lines, wrong ones do not.
TEST(PhEpipolarLinesNode, TheRightPairsAreOnTheirLines) {
  const Scene scene(120);
  PhFundamentalMatrixNode fit;
  fit.findInput("matches")->setValue(PhVariant(scene.matches(0)));
  fit.process();
  const auto F = fit.findOutput("fundamental")->value().getAs<PhTensor>();
  ASSERT_NE(F, nullptr);

  auto picture = std::make_shared<PhImage>(1280, 720, PhPixelFormat::RGBA8);
  picture->fill(0, 0, 0, 255);
  for (const auto side : {PhEpipolarSide::First, PhEpipolarSide::Second}) {
    PhEpipolarLinesNode lines;
    lines.setSide(side);
    lines.findInput("image")->setValue(PhVariant(picture));
    lines.findInput("fundamental")->setValue(PhVariant(F));
    lines.findInput("matches")->setValue(PhVariant(scene.matches(0)));
    lines.process();
    const auto drawn = lines.findOutput("image")->value().getAs<PhImage>();
    ASSERT_NE(drawn, nullptr);
    EXPECT_NE(drawn.get(), picture.get());
    size_t lit = 0;
    for (size_t i = 0; i < 1280u * 720u; ++i)
      lit += drawn->data()[i * 4] > 0;
    EXPECT_GT(lit, 1000u);
    EXPECT_LT(lines.findOutput("distance")->value().toDouble(), 0.8);

    lines.findInput("matches")->setValue(PhVariant(scene.matches(120)));
    lines.process();
    EXPECT_GT(lines.findOutput("distance")->value().toDouble(), 5.0);
  }
}

// A camera found from where places land: its lens, its pose and where it is.
TEST(PhCameraFromPointsNode, FindsTheLensAndWhereTheCameraIs) {
  const Scene scene(60);
  const PhCameraIntrinsics k = lens();
  Eigen::Matrix4f pose = Eigen::Matrix4f::Identity(); // places -> camera
  pose.topLeftCorner<3, 3>() =
      Eigen::AngleAxisf(0.3f, Eigen::Vector3f(0.2f, 1.0f, 0.1f).normalized())
          .toRotationMatrix();
  pose.topRightCorner<3, 1>() = Eigen::Vector3f(0.3f, -0.2f, 0.5f);
  std::vector<float> objects, pixels;
  std::mt19937 random(2);
  std::normal_distribution<float> noise(0.0f, 0.2f);
  for (size_t i = 0; i < scene.places.size(); ++i) {
    const Eigen::Vector3f p = scene.places[i];
    const Eigen::Vector3f c = (pose * p.homogeneous()).head<3>();
    Eigen::Vector2f seen = Scene::seen(c);
    // A few far off, for the strays to be told.
    if (i % 12 == 5)
      seen += Eigen::Vector2f(40.0f, -25.0f);
    objects.insert(objects.end(), {p.x(), p.y(), p.z()});
    pixels.insert(pixels.end(),
                  {seen.x() + noise(random), seen.y() + noise(random)});
  }
  const auto n = static_cast<int64_t>(scene.places.size());
  PhCameraFromPointsNode node;
  node.setWidth(k.width);
  node.setHeight(k.height);
  node.setAllowStrays(true);
  node.findInput("objectPoints")
      ->setValue(PhVariant(PhTensor::fromFloats({n, 3}, objects.data())));
  node.findInput("imagePoints")
      ->setValue(PhVariant(PhTensor::fromFloats({n, 2}, pixels.data())));
  node.process();
  ASSERT_EQ(node.findOutput("error")->value().toString(), "");
  const auto K = node.findOutput("intrinsics")->value().getAs<PhTensor>();
  ASSERT_NE(K, nullptr);
  EXPECT_NEAR(K->floatData()[0], k.fx, k.fx * 0.01f);
  EXPECT_NEAR(K->floatData()[4], k.fy, k.fy * 0.01f);
  EXPECT_NEAR(K->floatData()[2], k.cx, 5.0f);
  EXPECT_NEAR(K->floatData()[5], k.cy, 5.0f);
  const auto centre = node.findOutput("centre")->value().getAs<PhVector3f>();
  ASSERT_NE(centre, nullptr);
  const Eigen::Vector3f truth =
      -(pose.topLeftCorner<3, 3>().transpose() * pose.topRightCorner<3, 1>());
  std::cout << "centre off by "
            << (Eigen::Vector3f(centre->x(), centre->y(), centre->z()) - truth)
                       .norm() *
                   1000.0f
            << " mm, rms " << node.findOutput("rms")->value().toDouble()
            << " px\n";
  EXPECT_LT(
      (Eigen::Vector3f(centre->x(), centre->y(), centre->z()) - truth).norm(),
      0.01f);
  EXPECT_LT(node.findOutput("rms")->value().toDouble(), 0.6);

  // All of them taken as right, the strays pull it off.
  node.setAllowStrays(false);
  node.process();
  EXPECT_GT(node.findOutput("rms")->value().toDouble(), 2.0);
}

TEST(PhCameraFromPointsNode, SaysWhenThePlacesAreFlat) {
  std::vector<float> objects, pixels;
  for (int i = 0; i < 20; ++i) {
    const float x = 0.1f * (i % 5);
    const float y = 0.1f * (i / 5);
    objects.insert(objects.end(), {x, y, 0.0f});
    const PhVector2f seen =
        lens().project(PhVector3f(x - 0.2f, y - 0.2f, 2.0f));
    pixels.insert(pixels.end(), {seen.x(), seen.y()});
  }
  PhCameraFromPointsNode node;
  node.findInput("objectPoints")
      ->setValue(PhVariant(PhTensor::fromFloats({20, 3}, objects.data())));
  node.findInput("imagePoints")
      ->setValue(PhVariant(PhTensor::fromFloats({20, 2}, pixels.data())));
  node.process();
  EXPECT_NE(node.findOutput("error")->value().toString(), "");
}
