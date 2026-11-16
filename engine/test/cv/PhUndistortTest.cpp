#include <core/PhImage.hpp>
#include <cv/PhUndistort.hpp>
#include <math/PhCameraIntrinsics.hpp>
#include <math/PhVector.hpp>
#include <resource/calibration/PhLensCalibratorResource.hpp>
#include <resource/calibration/PhLensResource.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/cv/PhUndistortNode.hpp>

#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A lens taken out of a picture. Known points are put where the lens puts them
// and have to come out where a straight lens would: no solving, no OpenCV (the
// OpenCV plugin's tests hold this against cv::undistort).
namespace {

PhCameraIntrinsics lensOf(PhLensDistortion model,
                          std::array<float, 8> coefficients) {
  PhCameraIntrinsics k;
  k.width = 640;
  k.height = 360;
  k.fx = 450.0f;
  k.fy = 452.0f;
  k.cx = 326.0f;
  k.cy = 174.0f;
  k.distortion = model;
  k.coeffs = coefficients;
  return k;
}

PhCameraIntrinsics barrel() {
  return lensOf(PhLensDistortion::BrownConrady,
                {-0.25f, 0.06f, 0.001f, -0.001f, 0.0f, 0.0f, 0.0f, 0.0f});
}

PhCameraIntrinsics pincushion() {
  return lensOf(PhLensDistortion::BrownConrady,
                {0.18f, 0.02f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f});
}

PhCameraIntrinsics rational() {
  return lensOf(PhLensDistortion::BrownConrady,
                {-0.3f, 0.1f, 0.0005f, 0.0005f, 0.01f, 0.05f, 0.01f, 0.0f});
}

PhCameraIntrinsics inverse() {
  return lensOf(PhLensDistortion::InverseBrownConrady,
                {0.12f, -0.03f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f});
}

PhCameraIntrinsics fisheye() {
  return lensOf(PhLensDistortion::KannalaBrandt4,
                {0.04f, -0.01f, 0.002f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f});
}

std::vector<PhVector3f> gridOfRays() {
  std::vector<PhVector3f> rays;
  for (int y = -2; y <= 2; ++y)
    for (int x = -3; x <= 3; ++x)
      rays.emplace_back(static_cast<float>(x) * 0.17f,
                        static_cast<float>(y) * 0.13f, 1.0f);
  return rays;
}

// White spots on black, each where the lens puts its ray.
std::shared_ptr<PhImage> spotsThrough(const PhCameraIntrinsics &k,
                                      PhPixelFormat format, int channels) {
  auto image = std::make_shared<PhImage>(k.width, k.height, format);
  std::memset(image->data(), 0, image->totalBytes());
  uint8_t *data = image->data();
  for (const PhVector3f &ray : gridOfRays()) {
    const PhVector2f at = k.project(ray);
    for (int y = std::max(0, static_cast<int>(at.y()) - 6);
         y <= std::min(k.height - 1, static_cast<int>(at.y()) + 7); ++y)
      for (int x = std::max(0, static_cast<int>(at.x()) - 6);
           x <= std::min(k.width - 1, static_cast<int>(at.x()) + 7); ++x) {
        const float dx = static_cast<float>(x) - at.x();
        const float dy = static_cast<float>(y) - at.y();
        const auto value = static_cast<uint8_t>(
            std::lround(255.0f * std::exp(-(dx * dx + dy * dy) / 3.0f)));
        uint8_t *p = data + (static_cast<size_t>(y) * k.width + x) * channels;
        for (int c = 0; c < channels; ++c)
          p[c] = std::max(p[c], value);
      }
  }
  return image;
}

// The middle of the brightness around where a spot is expected.
PhVector2f spotAround(const PhImage &image, PhVector2f near, int channels) {
  double sum = 0.0, sx = 0.0, sy = 0.0;
  for (int y = std::max(0, static_cast<int>(near.y()) - 8);
       y <= std::min(image.height() - 1, static_cast<int>(near.y()) + 8); ++y)
    for (int x = std::max(0, static_cast<int>(near.x()) - 8);
         x <= std::min(image.width() - 1, static_cast<int>(near.x()) + 8);
         ++x) {
      const double value =
          image.data()[(static_cast<size_t>(y) * image.width() + x) * channels];
      sum += value;
      sx += value * x;
      sy += value * y;
    }
  return sum > 0.0 ? PhVector2f(static_cast<float>(sx / sum),
                                static_cast<float>(sy / sum))
                   : PhVector2f(-1.0f, -1.0f);
}

void expectSpotsWhereStraight(const PhCameraIntrinsics &k, PhUndistortFit fit,
                              const std::string &name) {
  const auto picture = spotsThrough(k, PhPixelFormat::R8, 1);
  PhUndistorter undistorter;
  const auto out = undistorter.apply(*picture, k, fit);
  ASSERT_NE(out, nullptr) << name;
  const PhCameraIntrinsics straight = undistorter.straightLens();
  EXPECT_FALSE(straight.hasDistortion()) << name;
  int seen = 0;
  for (const PhVector3f &ray : gridOfRays()) {
    const PhVector2f expected = straight.project(ray);
    const PhVector2f from = k.project(ray);
    // Whatever falls off the frame on either side, or too near to measure.
    constexpr float kClear = 9.0f;
    if (expected.x() < kClear || expected.y() < kClear ||
        expected.x() > static_cast<float>(k.width) - kClear ||
        expected.y() > static_cast<float>(k.height) - kClear ||
        from.x() < kClear || from.y() < kClear ||
        from.x() > static_cast<float>(k.width) - kClear ||
        from.y() > static_cast<float>(k.height) - kClear)
      continue;
    const PhVector2f found = spotAround(*out, expected, 1);
    EXPECT_NEAR(found.x(), expected.x(), 0.15f) << name;
    EXPECT_NEAR(found.y(), expected.y(), 0.15f) << name;
    ++seen;
  }
  EXPECT_GT(seen, 12) << name;
}

} // namespace

TEST(PhUndistort, ARayComesOutWhereAStraightLensPutsIt) {
  const std::vector<std::pair<std::string, PhCameraIntrinsics>> lenses = {
      {"barrel", barrel()},     {"pincushion", pincushion()},
      {"rational", rational()}, {"inverse", inverse()},
      {"fisheye", fisheye()},
  };
  for (const auto &[name, lens] : lenses)
    for (const PhUndistortFit fit :
         {PhUndistortFit::SameLens, PhUndistortFit::Inside,
          PhUndistortFit::Whole})
      expectSpotsWhereStraight(lens, fit, name);
}

TEST(PhUndistort, TheFitDecidesWhatIsEmptyAndWhatIsLost) {
  for (const PhCameraIntrinsics &lens : {barrel(), pincushion()}) {
    PhImage picture(lens.width, lens.height, PhPixelFormat::RGBA8);
    picture.fill(200, 200, 200, 255);

    PhUndistorter undistorter;
    const auto inside =
        undistorter.apply(picture, lens, PhUndistortFit::Inside);
    ASSERT_NE(inside, nullptr);
    size_t emptyInside = 0;
    for (size_t i = 0; i < static_cast<size_t>(lens.width) * lens.height; ++i)
      if (inside->data()[i * 4 + 3] == 0)
        ++emptyInside;
    EXPECT_EQ(emptyInside, 0u);

    const auto whole = undistorter.apply(picture, lens, PhUndistortFit::Whole);
    ASSERT_NE(whole, nullptr);
    const PhCameraIntrinsics straight = undistorter.straightLens();
    // Every pixel of the picture's edge lands in the frame.
    for (int t = 0; t <= 16; ++t) {
      const float along = static_cast<float>(t) / 16.0f;
      for (const PhVector2f &edge :
           {PhVector2f(along * (lens.width - 1), 0.0f),
            PhVector2f(along * (lens.width - 1), lens.height - 1.0f),
            PhVector2f(0.0f, along * (lens.height - 1)),
            PhVector2f(lens.width - 1.0f, along * (lens.height - 1))}) {
        const PhVector3f ray = lens.deproject(edge.x(), edge.y(), 1.0f);
        const PhVector2f there = straight.project(ray);
        EXPECT_GE(there.x(), -0.51f);
        EXPECT_GE(there.y(), -0.51f);
        EXPECT_LE(there.x(), lens.width - 0.49f);
        EXPECT_LE(there.y(), lens.height - 0.49f);
      }
    }
    // A circle stays a circle.
    EXPECT_NEAR(straight.fx / straight.fy, lens.fx / lens.fy, 1e-4f);
  }
}

TEST(PhUndistort, AStraightLensChangesNothing) {
  PhCameraIntrinsics k = barrel();
  k.distortion = PhLensDistortion::None;
  k.coeffs = {};
  const auto picture = spotsThrough(k, PhPixelFormat::R8, 1);
  PhUndistorter undistorter;
  for (const PhUndistortFit fit :
       {PhUndistortFit::SameLens, PhUndistortFit::Inside,
        PhUndistortFit::Whole}) {
    const auto out = undistorter.apply(*picture, k, fit);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::memcmp(out->data(), picture->data(), picture->totalBytes()),
              0);
    EXPECT_EQ(undistorter.straightLens(), k);
  }
}

TEST(PhUndistort, EveryChannelGoesTheSameWay) {
  const PhCameraIntrinsics k = barrel();
  for (const auto &[format, channels] :
       std::vector<std::pair<PhPixelFormat, int>>{{PhPixelFormat::R8, 1},
                                                  {PhPixelFormat::RG8, 2},
                                                  {PhPixelFormat::RGB8, 3},
                                                  {PhPixelFormat::BGR8, 3},
                                                  {PhPixelFormat::RGBA8, 4},
                                                  {PhPixelFormat::BGRA8, 4}}) {
    const auto picture = spotsThrough(k, format, channels);
    PhUndistorter undistorter;
    const auto out = undistorter.apply(*picture, k, PhUndistortFit::SameLens);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(out->format(), format);
    const PhVector3f ray(0.17f, 0.13f, 1.0f);
    const PhVector2f expected = undistorter.straightLens().project(ray);
    const PhVector2f found = spotAround(*out, expected, channels);
    EXPECT_NEAR(found.x(), expected.x(), 0.15f);
    EXPECT_NEAR(found.y(), expected.y(), 0.15f);
    const uint8_t *p =
        out->data() +
        (static_cast<size_t>(std::lround(expected.y())) * k.width +
         std::lround(expected.x())) *
            channels;
    for (int c = 1; c < channels; ++c)
      EXPECT_EQ(p[c], p[0]);
  }
}

// A depth half way across an edge is on neither side of it.
TEST(PhUndistort, ADepthIsTakenNotBlended) {
  const PhCameraIntrinsics k = barrel();
  PhImage depth(k.width, k.height, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth.data());
  for (int y = 0; y < k.height; ++y)
    for (int x = 0; x < k.width; ++x)
      values[static_cast<size_t>(y) * k.width + x] =
          x < k.width / 2 ? 1.0f : 3.0f;
  PhUndistorter undistorter;
  const auto out = undistorter.apply(depth, k, PhUndistortFit::Whole);
  ASSERT_NE(out, nullptr);
  ASSERT_EQ(out->format(), PhPixelFormat::R32F);
  const auto *written = reinterpret_cast<const float *>(out->data());
  size_t readings = 0;
  for (size_t i = 0; i < static_cast<size_t>(k.width) * k.height; ++i) {
    const float value = written[i];
    ASSERT_TRUE(value == 0.0f || value == 1.0f || value == 3.0f) << value;
    if (value != 0.0f)
      ++readings;
  }
  EXPECT_GT(readings, static_cast<size_t>(k.width) * k.height / 2);
}

// A lens measured on one size, a camera delivering another.
TEST(PhUndistort, ALensIsScaledToThePicture) {
  const PhCameraIntrinsics measured = barrel();
  const PhCameraIntrinsics half = measured.resized(1280, 720);
  const auto picture = spotsThrough(half, PhPixelFormat::R8, 1);
  PhUndistorter undistorter;
  const auto out =
      undistorter.apply(*picture, measured, PhUndistortFit::SameLens);
  ASSERT_NE(out, nullptr);
  EXPECT_EQ(undistorter.straightLens().width, 1280);
  const PhVector3f ray(0.17f, 0.13f, 1.0f);
  const PhVector2f expected = undistorter.straightLens().project(ray);
  const PhVector2f found = spotAround(*out, expected, 1);
  EXPECT_NEAR(found.x(), expected.x(), 0.15f);
  EXPECT_NEAR(found.y(), expected.y(), 0.15f);
}

namespace {

std::shared_ptr<PhImage> runNode(PhUndistortNode &node,
                                 const std::shared_ptr<PhImage> &picture,
                                 std::string &error) {
  node.getInputs()[0]->setValue(PhVariant(picture));
  node.process();
  const auto outs = node.getOutputs();
  error = outs[1]->value().toString();
  return outs[0]->value().getAs<PhImage>();
}

} // namespace

TEST(PhUndistortNode, SaysWhatItNeedsAndNeverPassesThePictureThrough) {
  const PhCameraIntrinsics k = barrel();
  const auto picture = spotsThrough(k, PhPixelFormat::R8, 1);
  PhUndistortNode node;
  std::string error;
  EXPECT_EQ(runNode(node, picture, error), nullptr);
  EXPECT_NE(error.find("Choose"), std::string::npos) << error;

  auto calibrator = std::make_shared<PhLensCalibratorResource>();
  node.setLens(PhRef<PhResource>(calibrator));
  EXPECT_FALSE(node.readsRings());
  EXPECT_EQ(runNode(node, picture, error), nullptr);
  EXPECT_NE(error.find("solved"), std::string::npos) << error;

  calibrator->setIntrinsics(k);
  const auto out = runNode(node, picture, error);
  ASSERT_NE(out, nullptr);
  EXPECT_TRUE(error.empty()) << error;
  const PhVector3f ray(0.17f, 0.13f, 1.0f);
  const PhVector2f expected = phStraightLens(k, node.getFit()).project(ray);
  const PhVector2f found = spotAround(*out, expected, 1);
  EXPECT_NEAR(found.x(), expected.x(), 0.15f);
  EXPECT_NEAR(found.y(), expected.y(), 0.15f);
}

TEST(PhUndistortNode, ReadsALensAtItsRings) {
  // Bent at one end of the zoom and straight at the other.
  PhCameraIntrinsics straight = barrel();
  straight.distortion = PhLensDistortion::BrownConrady;
  straight.coeffs = {};
  auto lens = std::make_shared<PhLensResource>();
  lens->addMeasurement(0.0f, 0.0f, barrel());
  lens->addMeasurement(1.0f, 0.0f, straight);

  PhUndistortNode node;
  node.setLens(PhRef<PhResource>(lens));
  EXPECT_TRUE(node.readsRings());
  const auto picture = spotsThrough(barrel(), PhPixelFormat::R8, 1);
  std::string error;

  node.setZoom(0.0f);
  const auto bent = runNode(node, picture, error);
  ASSERT_NE(bent, nullptr) << error;
  node.setZoom(1.0f);
  const auto unchanged = runNode(node, picture, error);
  ASSERT_NE(unchanged, nullptr) << error;
  EXPECT_EQ(
      std::memcmp(unchanged->data(), picture->data(), picture->totalBytes()),
      0);
  EXPECT_NE(std::memcmp(bent->data(), picture->data(), picture->totalBytes()),
            0);
}
