#include <core/PhImage.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/cv/PhTrackObjectsNode.hpp>
#include <graph/nodes/drawing/PhDrawingNodes.hpp>
#include <math/PhVector.hpp>
#include <ml/PhTensor.hpp>
#include <render/PhDrawing.hpp>
#include "PhCvBlobsNode.hpp"
#include "PhCvCannyNode.hpp"
#include "PhCvColorMaskNode.hpp"
#include "PhCvDepthMaskNode.hpp"
#include "PhCvGaussianBlurNode.hpp"
#include "PhCvImage.hpp"
#include "PhCvSensor.hpp"
#include "PhCvThresholdNode.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <opencv2/calib.hpp>
#include <opencv2/geometry.hpp>

namespace {

// Run a single-input/single-output image node and return its output image.
std::shared_ptr<PhImage> runNode(PhGraphNode &node,
                                 std::shared_ptr<PhImage> input) {
  node.inputs()[0]->setValue(PhVariant(std::move(input)));
  node.process();
  return node.outputs()[0]->value().getAs<PhImage>();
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
  EXPECT_EQ(node.outputs()[0]->value().getAs<PhImage>(), nullptr);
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

// ── Blobs ──────────────────────────────────────────────────────────────────

namespace {

// A dark picture with bright discs: (x, y, radius) each.
std::shared_ptr<PhImage> discs(const std::vector<std::array<float, 3>> &where,
                               int width = 320, int height = 240) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::R8);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      uint8_t value = 20;
      for (const auto &d : where)
        if (std::hypot(x + 0.5f - d[0], y + 0.5f - d[1]) <= d[2])
          value = 230;
      image->data()[static_cast<size_t>(y) * width + x] = value;
    }
  return image;
}

} // namespace

TEST(PhCvBlobsNode, FindsEachPatchLargestFirst) {
  PhCvBlobsNode node;
  node.setMinArea(20.0f);
  // Three discs and a speck too small to be anything.
  node.findInput("image")->setValue(PhVariant(discs({{60.0f, 60.0f, 12.0f},
                                                     {200.0f, 80.0f, 25.0f},
                                                     {120.0f, 180.0f, 18.0f},
                                                     {300.0f, 20.0f, 1.5f}})));
  node.process();
  const auto rows = node.findOutput("blobs")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows);
  ASSERT_EQ(rows->dim(0), 3);
  ASSERT_EQ(rows->dim(1), 8);
  const float *r = rows->floatData();
  // The largest: x, y, width, height round it, the centre of mass at its
  // middle, the area a disc's, the circle round it its radius.
  EXPECT_NEAR(r[0], 175.0f, 1.5f);
  EXPECT_NEAR(r[1], 55.0f, 1.5f);
  EXPECT_NEAR(r[2], 50.0f, 2.0f);
  EXPECT_NEAR(r[3], 50.0f, 2.0f);
  EXPECT_NEAR(r[4], 200.0f, 0.6f);
  EXPECT_NEAR(r[5], 80.0f, 0.6f);
  EXPECT_NEAR(r[6], 3.14159f * 25.0f * 25.0f, 80.0f);
  EXPECT_NEAR(r[7], 25.0f, 1.5f);
  EXPECT_NEAR(r[8 + 4], 120.0f, 0.6f) << "then the middle one";
  EXPECT_NEAR(r[16 + 4], 60.0f, 0.6f);
  EXPECT_DOUBLE_EQ(node.findOutput("count")->value().toReal(), 3.0);
  EXPECT_TRUE(node.findOutput("image")->value().getAs<PhImage>());
  EXPECT_TRUE(node.findOutput("binary")->value().getAs<PhImage>());
  const auto centre = node.findOutput("center")->value().getAs<PhVector2f>();
  ASSERT_TRUE(centre) << "the largest's on its own";
  EXPECT_NEAR(centre->x(), 200.0f, 0.6f);
  EXPECT_NEAR(centre->y(), 80.0f, 0.6f);
  EXPECT_NEAR(node.findOutput("radius")->value().toReal(), 25.0f, 1.5f);
}

TEST(PhCvBlobsNode, TheMaskSaysWhereToLookAndDarkCanBeFound) {
  PhCvBlobsNode node;
  node.findInput("image")->setValue(
      PhVariant(discs({{60.0f, 60.0f, 12.0f}, {200.0f, 80.0f, 25.0f}})));
  // Only the left half.
  auto mask = std::make_shared<PhImage>(160, 120, PhPixelFormat::R8);
  for (int y = 0; y < 120; ++y)
    for (int x = 0; x < 160; ++x)
      mask->data()[static_cast<size_t>(y) * 160 + x] = x < 80 ? 255 : 0;
  node.findInput("mask")->setValue(PhVariant(mask));
  node.process();
  auto rows = node.findOutput("blobs")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows);
  ASSERT_EQ(rows->dim(0), 1);
  EXPECT_NEAR(rows->floatData()[4], 60.0f, 0.6f);

  // Dark on light, with the light's own threshold.
  node.findInput("mask")->setValue(PhVariant());
  auto light = discs({{100.0f, 100.0f, 30.0f}});
  for (size_t i = 0; i < static_cast<size_t>(light->width()) * light->height();
       ++i)
    light->data()[i] = static_cast<uint8_t>(250 - light->data()[i]);
  node.findInput("image")->setValue(PhVariant(light));
  node.setInvert(true);
  node.setAutomatic(true);
  node.process();
  rows = node.findOutput("blobs")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows);
  ASSERT_EQ(rows->dim(0), 1);
  EXPECT_NEAR(rows->floatData()[4], 100.0f, 0.6f);
}

TEST(PhCvBlobsNode, GivesTheOutlineOfEach) {
  // A bright square and, smaller, a triangle's worth of steps.
  auto picture = discs({});
  for (int y = 40; y < 100; ++y)
    for (int x = 50; x < 130; ++x)
      picture->data()[static_cast<size_t>(y) * 320 + x] = 230;
  for (int y = 0; y < 40; ++y)
    for (int x = 0; x <= y; ++x)
      picture->data()[static_cast<size_t>(y + 150) * 320 + x + 200] = 230;
  PhCvBlobsNode node;
  node.findInput("image")->setValue(PhVariant(picture));
  node.process();
  auto corners = node.findOutput("outlines")->value().getAs<PhTensor>();
  ASSERT_TRUE(corners);
  ASSERT_EQ(corners->dim(1), 2);
  ASSERT_EQ(corners->dim(0), 7) << "four of the square, three of the triangle";
  const auto of = node.findOutput("outlineBlobs")->value().getAs<PhTensor>();
  ASSERT_TRUE(of);
  ASSERT_EQ(of->dim(0), 7);
  const float *c = corners->floatData();
  for (int i = 0; i < 4; ++i) {
    EXPECT_EQ(of->floatData()[i], 0.0f)
        << "the larger is the first row of blobs";
    EXPECT_TRUE(c[i * 2] == 50.0f || c[i * 2] == 129.0f);
    EXPECT_TRUE(c[i * 2 + 1] == 40.0f || c[i * 2 + 1] == 99.0f);
  }
  for (int i = 4; i < 7; ++i)
    EXPECT_EQ(of->floatData()[i], 1.0f);

  // Which is what draws them, each round on itself.
  PhDrawLineNode line;
  line.setClosed(true);
  line.findInput("points")->setValue(PhVariant(corners));
  line.findInput("line")->setValue(PhVariant(of));
  line.process();
  const auto drawn = line.findOutput("drawing")->value().getAs<PhDrawing>();
  ASSERT_TRUE(drawn);
  EXPECT_EQ(drawn->count(), 2u) << line.status().message;

  // As it was found, the slope is a stair.
  node.setOutlineTolerance(0.0f);
  node.findInput("image")->setValue(PhVariant(discs({{100, 100, 30}})));
  node.process();
  const auto exact = node.findOutput("outlines")->value().getAs<PhTensor>();
  ASSERT_TRUE(exact);
  node.setOutlineTolerance(2.0f);
  node.process();
  const auto coarse = node.findOutput("outlines")->value().getAs<PhTensor>();
  ASSERT_TRUE(coarse);
  EXPECT_LT(coarse->dim(0), exact->dim(0));

  node.findInput("image")->setValue(PhVariant(discs({})));
  node.process();
  EXPECT_FALSE(node.findOutput("outlines")->value().getAs<PhTensor>());
  EXPECT_FALSE(node.findOutput("outlineBlobs")->value().getAs<PhTensor>());
}

TEST(PhCvBlobsNode, TrackObjectsFollowsTheBlobs) {
  PhCvBlobsNode blobs;
  PhTrackObjectsNode track;
  track.setAppearTime(0.0f);
  int first = 0;
  for (int step = 0; step < 20; ++step) {
    // One disc moving right 6 pixels a step, one still.
    blobs.findInput("image")->setValue(PhVariant(
        discs({{40.0f + 6.0f * step, 60.0f, 10.0f}, {250.0f, 180.0f, 14.0f}})));
    blobs.process();
    track.findInput("boxes")->setValue(blobs.findOutput("blobs")->value());
    track.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (step == 0)
      continue; // counted from its second sighting
    const auto rows = track.findOutput("objects")->value().getAs<PhTensor>();
    ASSERT_TRUE(rows);
    ASSERT_EQ(rows->dim(0), 2);
    // The moving one keeps its id.
    for (int i = 0; i < 2; ++i) {
      const float *r = rows->floatData() + i * rows->dim(1);
      if (r[2] < 120.0f) {
        if (step == 1)
          first = static_cast<int>(r[0]);
        EXPECT_EQ(static_cast<int>(r[0]), first) << "step " << step;
      }
    }
  }
}

// ── Color Mask ─────────────────────────────────────────────────────────────

namespace {

// Balls on a plate: a pale grey ground, a disc of each colour at (x, y, r),
// each darker at the bottom as a lit ball is.
std::shared_ptr<PhImage>
balls(const std::vector<std::pair<std::array<float, 3>, PhColor>> &where) {
  constexpr int width = 320, height = 240;
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGB8);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      PhColor c{0.85f, 0.85f, 0.82f};
      for (const auto &[d, colour] : where)
        if (std::hypot(x + 0.5f - d[0], y + 0.5f - d[1]) <= d[2]) {
          const float shade = 1.0f - 0.5f * (y - d[1] + d[2]) / (2 * d[2]);
          c = {colour.r * shade, colour.g * shade, colour.b * shade};
        }
      uint8_t *p = image->data() + (static_cast<size_t>(y) * width + x) * 3;
      p[0] = static_cast<uint8_t>(c.r * 255);
      p[1] = static_cast<uint8_t>(c.g * 255);
      p[2] = static_cast<uint8_t>(c.b * 255);
    }
  return image;
}

int whiteIn(const PhImage &mask, int x0, int y0, int x1, int y1) {
  int count = 0;
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x)
      count += mask.data()[static_cast<size_t>(y) * mask.width() + x] != 0;
  return count;
}

} // namespace

TEST(PhCvColorMaskNode, FindsOneColourAmongOthersAndNotTheGround) {
  const PhColor yellow{1.0f, 0.95f, 0.1f}, orange{1.0f, 0.5f, 0.05f},
      pink{1.0f, 0.1f, 0.55f}, red{0.9f, 0.05f, 0.1f};
  const auto picture = balls({{{60, 60, 15}, yellow},
                              {{160, 60, 15}, orange},
                              {{260, 60, 15}, pink},
                              {{160, 170, 15}, red}});
  PhCvColorMaskNode node;
  const auto found = [&](const PhColor &colour) {
    node.setColor(colour);
    auto mask = runNode(node, picture);
    EXPECT_TRUE(mask);
    EXPECT_EQ(mask->format(), PhPixelFormat::R8);
    return mask;
  };

  auto mask = found(orange);
  EXPECT_GT(whiteIn(*mask, 145, 45, 175, 75), 500) << "the orange one, shade "
                                                      "and all";
  EXPECT_EQ(whiteIn(*mask, 45, 45, 75, 75), 0) << "not the yellow beside it";
  EXPECT_EQ(whiteIn(*mask, 245, 45, 275, 75), 0);
  EXPECT_EQ(whiteIn(*mask, 0, 100, 100, 240), 0) << "not the grey ground";

  // Red on the seam of the hue circle, a slightly purple one included.
  mask = found(PhColor{1.0f, 0.0f, 0.02f});
  EXPECT_GT(whiteIn(*mask, 145, 155, 175, 185), 500);
  EXPECT_EQ(whiteIn(*mask, 245, 45, 275, 75), 0) << "pink is not red";

  // Too pale to count once the bar is raised.
  node.setMinSaturation(0.99f);
  mask = found(orange);
  EXPECT_EQ(whiteIn(*mask, 0, 0, 320, 240), 0);
}

// A glint along a rim is as big as a ball but not round: kept out.
TEST(PhCvBlobsNode, ShapesThatAreNotRoundCanBeLeftOut) {
  auto picture = discs({{80.0f, 120.0f, 20.0f}});
  for (int y = 40; y < 48; ++y) // a bar 160 x 8: about a disc's area
    for (int x = 140; x < 300; ++x)
      picture->data()[static_cast<size_t>(y) * 320 + x] = 230;
  PhCvBlobsNode node;
  node.findInput("image")->setValue(PhVariant(picture));
  node.process();
  EXPECT_DOUBLE_EQ(node.findOutput("count")->value().toReal(), 2.0);
  node.setMinRoundness(0.6f);
  node.process();
  EXPECT_DOUBLE_EQ(node.findOutput("count")->value().toReal(), 1.0);
  const auto centre = node.findOutput("center")->value().getAs<PhVector2f>();
  ASSERT_TRUE(centre);
  EXPECT_NEAR(centre->x(), 80.0f, 0.6f) << "the disc, not the bar";
}
