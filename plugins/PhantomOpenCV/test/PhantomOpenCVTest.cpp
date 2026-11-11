#include "PhCvCannyNode.hpp"
#include "PhCvDepthMaskNode.hpp"
#include "PhCvGaussianBlurNode.hpp"
#include "PhCvImage.hpp"
#include "PhCvSensor.hpp"
#include "PhCvThresholdNode.hpp"
#include <PhGraphPort.hpp>
#include <PhImage.hpp>
#include <array>
#include <gtest/gtest.h>
#include <memory>
#include <opencv2/calib.hpp>
#include <opencv2/geometry.hpp>
#include <vector>

namespace {

// Run a single-input/single-output image node and return its output image.
std::shared_ptr<PhImage> runNode(PhGraphNode &node,
                                 std::shared_ptr<PhImage> input) {
  node.getInputs()[0]->setValue(PhVariant(std::move(input)));
  node.process();
  return node.getOutputs()[0]->value().getAs<PhImage>();
}

} // namespace

TEST(PhCvAdapterTest, RoundTripRgba) {
  auto img = std::make_shared<PhImage>(5, 3, PhPixelFormat::RGBA8);
  img->fill(10, 20, 30, 40);
  img->setPixel(2, 1, PhColor(1.0f, 0.0f, 0.0f, 1.0f));

  cv::Mat mat = PhCv::toMat(*img);
  ASSERT_FALSE(mat.empty());
  EXPECT_EQ(mat.cols, 5);
  EXPECT_EQ(mat.rows, 3);
  EXPECT_EQ(mat.channels(), 4);

  auto back = PhCv::toImage(mat);
  ASSERT_TRUE(back && back->isValid());
  EXPECT_EQ(back->width(), 5);
  EXPECT_EQ(back->height(), 3);
  EXPECT_EQ(back->format(), PhPixelFormat::RGBA8);
  const PhColor px = back->getPixel(2, 1);
  EXPECT_NEAR(px.r, 1.0f, 0.01f);
}

TEST(PhCvAdapterTest, FloatFormatRejected) {
  PhImage img(4, 4, PhPixelFormat::RGBA32F);
  EXPECT_TRUE(PhCv::toMat(img).empty());
}

TEST(PhCvNodeTest, GaussianBlurPreservesShape) {
  auto img = std::make_shared<PhImage>(16, 12, PhPixelFormat::RGBA8);
  img->fill(0, 0, 0, 255);
  img->setPixel(8, 6, PhColor(1.0f, 1.0f, 1.0f, 1.0f));

  PhCvGaussianBlurNode node;
  node.setKernelSize(5);
  auto out = runNode(node, img);

  ASSERT_TRUE(out && out->isValid());
  EXPECT_EQ(out->width(), 16);
  EXPECT_EQ(out->height(), 12);
  EXPECT_EQ(out->format(), PhPixelFormat::RGBA8);
  // The white dot's energy spreads to neighbours.
  EXPECT_GT(out->getPixel(7, 6).r, 0.0f);
}

TEST(PhCvNodeTest, GaussianBlurForcesOddKernel) {
  auto img = std::make_shared<PhImage>(8, 8, PhPixelFormat::RGBA8);
  img->fill(50, 50, 50, 255);

  PhCvGaussianBlurNode node;
  node.setKernelSize(4); // even -> node bumps to 5, must not throw
  auto out = runNode(node, img);
  ASSERT_TRUE(out && out->isValid());
}

TEST(PhCvNodeTest, CannyOutputsSingleChannelEdges) {
  // Left half black, right half white -> a vertical edge.
  auto img = std::make_shared<PhImage>(20, 10, PhPixelFormat::RGBA8);
  for (int y = 0; y < 10; ++y)
    for (int x = 0; x < 20; ++x)
      img->setPixel(x, y,
                    x < 10 ? PhColor(0.0f, 0.0f, 0.0f, 1.0f)
                           : PhColor(1.0f, 1.0f, 1.0f, 1.0f));

  PhCvCannyNode node;
  auto out = runNode(node, img);

  ASSERT_TRUE(out && out->isValid());
  EXPECT_EQ(out->format(), PhPixelFormat::R8);
  EXPECT_EQ(out->width(), 20);

  // Some edge pixel should be lit.
  bool anyEdge = false;
  for (int y = 0; y < 10 && !anyEdge; ++y)
    for (int x = 0; x < 20; ++x)
      if (out->getPixel(x, y).r > 0.5f) {
        anyEdge = true;
        break;
      }
  EXPECT_TRUE(anyEdge);
}

TEST(PhCvNodeTest, ThresholdBinarizes) {
  auto img = std::make_shared<PhImage>(4, 1, PhPixelFormat::RGBA8);
  img->setPixel(0, 0, PhColor(0.1f, 0.1f, 0.1f, 1.0f));
  img->setPixel(1, 0, PhColor(0.2f, 0.2f, 0.2f, 1.0f));
  img->setPixel(2, 0, PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  img->setPixel(3, 0, PhColor(0.9f, 0.9f, 0.9f, 1.0f));

  PhCvThresholdNode node;
  node.setThreshold(128.0);
  node.setMaxValue(255.0);
  auto out = runNode(node, img);

  ASSERT_TRUE(out && out->isValid());
  EXPECT_EQ(out->format(), PhPixelFormat::R8);
  EXPECT_LT(out->getPixel(0, 0).r, 0.5f); // below threshold -> 0
  EXPECT_GT(out->getPixel(3, 0).r, 0.5f); // above threshold -> max
}

TEST(PhCvNodeTest, NullInputYieldsNoOutput) {
  PhCvGaussianBlurNode node;
  node.process();
  EXPECT_EQ(node.getOutputs()[0]->value().getAs<PhImage>(), nullptr);
}

TEST(PhCvSensorTest, DepthRoundTripsInMetres) {
  PhImage depth(3, 2, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth.data());
  for (int i = 0; i < 6; ++i)
    values[i] = 0.5f * i;

  cv::Mat mat = PhCv::depthToMat(depth);
  ASSERT_EQ(mat.type(), CV_32FC1);
  EXPECT_FLOAT_EQ(mat.at<float>(1, 2), 2.5f);

  auto back = PhCv::depthFromMat(mat);
  ASSERT_TRUE(back);
  EXPECT_EQ(back->format(), PhPixelFormat::R32F);
  EXPECT_FLOAT_EQ(reinterpret_cast<const float *>(back->data())[5], 2.5f);

  // Millimetre files come in as 16-bit and leave as metres.
  cv::Mat millimetres(1, 1, CV_16UC1, cv::Scalar(1234));
  auto fromFile = PhCv::depthFromMat(millimetres, 0.001);
  ASSERT_TRUE(fromFile);
  EXPECT_NEAR(reinterpret_cast<const float *>(fromFile->data())[0], 1.234f,
              1e-6f);

  // The 8-bit adapter keeps refusing it: its nodes cannot take metres.
  EXPECT_TRUE(PhCv::toMat(depth).empty());
}

TEST(PhCvSensorTest, IntrinsicsBecomeTheCameraMatrix) {
  PhCameraIntrinsics k;
  k.fx = 600.0f;
  k.fy = 610.0f;
  k.cx = 320.0f;
  k.cy = 240.0f;
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {0.1f, -0.2f, 0.0f, 0.0f, 0.05f};

  const cv::Matx33d K = PhCv::cameraMatrix(k);
  EXPECT_DOUBLE_EQ(K(0, 0), 600.0);
  EXPECT_DOUBLE_EQ(K(1, 1), 610.0);
  EXPECT_DOUBLE_EQ(K(0, 2), 320.0);
  EXPECT_DOUBLE_EQ(K(2, 2), 1.0);
  const cv::Mat d = PhCv::distortionCoeffs(k);
  ASSERT_EQ(d.total(), 5u);
  EXPECT_NEAR(d.at<double>(4), 0.05, 1e-6);

  k.coeffs = {0.1f, -0.2f, 0.0f, 0.0f, 0.05f, 0.3f, 0.0f, 0.0f};
  const cv::Mat rational = PhCv::distortionCoeffs(k);
  ASSERT_EQ(rational.total(), 8u);
  EXPECT_NEAR(rational.at<double>(5), 0.3, 1e-6);

  k.distortion = PhLensDistortion::None;
  EXPECT_TRUE(PhCv::distortionCoeffs(k).empty());
}

// The engine's camera model has to be OpenCV's, number for number: coefficients
// from a cv::calibrateCamera and a pixel from cv::projectPoints mean the same
// thing on both sides.
namespace {

PhCameraIntrinsics lensOf(PhLensDistortion model, std::array<float, 8> coeffs) {
  PhCameraIntrinsics k;
  k.width = 1920;
  k.height = 1080;
  k.fx = 1510.0f;
  k.fy = 1495.0f;
  k.cx = 972.5f;
  k.cy = 528.25f;
  k.distortion = model;
  k.coeffs = coeffs;
  return k;
}

std::vector<cv::Point3d> samplePoints() {
  std::vector<cv::Point3d> points;
  for (double x = -1.0; x <= 1.0; x += 0.25)
    for (double y = -0.6; y <= 0.6; y += 0.2)
      points.emplace_back(x, y, 2.0 + 0.5 * x * y);
  return points;
}

} // namespace

TEST(PhCvSensorTest, ProjectingMatchesOpenCv) {
  const PhCameraIntrinsics lenses[] = {
      lensOf(PhLensDistortion::None, {}),
      lensOf(PhLensDistortion::BrownConrady,
             {-0.28f, 0.09f, 0.0012f, -0.0021f, -0.012f}),
      lensOf(PhLensDistortion::BrownConrady,
             {0.42f, -0.11f, 0.0005f, 0.0007f, 0.02f, 0.31f, -0.05f, 0.01f}),
  };
  const auto points = samplePoints();
  for (const PhCameraIntrinsics &k : lenses) {
    std::vector<cv::Point2d> expected;
    cv::projectPoints(points, cv::Vec3d(), cv::Vec3d(), PhCv::cameraMatrix(k),
                      PhCv::distortionCoeffs(k), expected);
    for (size_t i = 0; i < points.size(); ++i) {
      const PhVector2f uv = k.project(PhVector3f(
          float(points[i].x), float(points[i].y), float(points[i].z)));
      EXPECT_NEAR(uv.x(), expected[i].x, 2e-3);
      EXPECT_NEAR(uv.y(), expected[i].y, 2e-3);
    }
  }
}

TEST(PhCvSensorTest, FisheyeProjectingMatchesOpenCv) {
  const PhCameraIntrinsics k = lensOf(PhLensDistortion::KannalaBrandt4,
                                      {0.03f, -0.01f, 0.004f, -0.001f});
  const auto points = samplePoints();
  std::vector<cv::Point2d> expected;
  cv::fisheye::projectPoints(points, expected, cv::Vec3d(), cv::Vec3d(),
                             PhCv::cameraMatrix(k), PhCv::distortionCoeffs(k));
  for (size_t i = 0; i < points.size(); ++i) {
    const PhVector2f uv = k.project(
        PhVector3f(float(points[i].x), float(points[i].y), float(points[i].z)));
    EXPECT_NEAR(uv.x(), expected[i].x, 2e-3);
    EXPECT_NEAR(uv.y(), expected[i].y, 2e-3);
  }
}

TEST(PhCvSensorTest, UndistortingMatchesOpenCv) {
  const PhCameraIntrinsics k =
      lensOf(PhLensDistortion::BrownConrady,
             {-0.28f, 0.09f, 0.0012f, -0.0021f, -0.012f});
  std::vector<cv::Point2d> pixels, normalized;
  for (double u = 100.0; u < 1900.0; u += 300.0)
    for (double v = 100.0; v < 1000.0; v += 200.0)
      pixels.emplace_back(u, v);
  cv::undistortPoints(
      pixels, normalized, PhCv::cameraMatrix(k), PhCv::distortionCoeffs(k),
      cv::noArray(), cv::noArray(),
      cv::TermCriteria(cv::TermCriteria::COUNT + cv::TermCriteria::EPS, 100,
                       1e-12));
  for (size_t i = 0; i < pixels.size(); ++i) {
    const PhVector3f p =
        k.deproject(float(pixels[i].x), float(pixels[i].y), 1.0f);
    EXPECT_NEAR(p.x(), normalized[i].x, 1e-5);
    EXPECT_NEAR(p.y(), normalized[i].y, 1e-5);
  }
}

TEST(PhCvNodeTest, DepthMaskKeepsTheBandAndDropsNoReading) {
  auto depth = std::make_shared<PhImage>(4, 1, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth->data());
  values[0] = 0.0f; // no reading
  values[1] = 0.2f; // too near
  values[2] = 0.6f; // in
  values[3] = 3.0f; // too far

  PhCvDepthMaskNode node;
  node.setCleanup(false); // one-pixel features would be opened away
  node.setMinDepth(0.0f);
  node.setMaxDepth(1.0f);
  auto out = runNode(node, depth);
  ASSERT_TRUE(out && out->isValid());
  EXPECT_EQ(out->format(), PhPixelFormat::R8);
  EXPECT_EQ(out->data()[0], 0);
  EXPECT_EQ(out->data()[1], 255);
  EXPECT_EQ(out->data()[2], 255);
  EXPECT_EQ(out->data()[3], 0);

  node.setMinDepth(0.5f);
  out = runNode(node, depth);
  EXPECT_EQ(out->data()[1], 0);
  EXPECT_EQ(out->data()[2], 255);
}
