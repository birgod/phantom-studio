#include "calibration/PhCameraRig.hpp"

#include "core/PhImage.hpp"
#include "cv/PhPanoramaStitcher.hpp"
#include "math/PhCameraIntrinsics.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <random>

#include <gtest/gtest.h>

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

PhQuaternionf aboutAxes(float yawDegrees, float pitchDegrees) {
  // Optical frame: y down, so a positive turn about y looks to the right.
  const Eigen::Quaternionf yaw(
      Eigen::AngleAxisf(yawDegrees * kPi / 180.0f, Eigen::Vector3f::UnitY()));
  const Eigen::Quaternionf pitch(
      Eigen::AngleAxisf(pitchDegrees * kPi / 180.0f, Eigen::Vector3f::UnitX()));
  return PhQuaternionf(Eigen::Quaternionf(yaw * pitch));
}

// What the old rig was: seven in a ring tilted down, and one up.
std::vector<PhQuaternionf> ringOfEight() {
  std::vector<PhQuaternionf> rotations;
  rotations.push_back(PhQuaternionf());
  for (int i = 1; i < 7; ++i)
    rotations.push_back(aboutAxes(360.0f * i / 7.0f, 0.0f));
  rotations.push_back(aboutAxes(0.0f, -60.0f));
  return rotations;
}

PhCameraIntrinsics pinhole(int width = 640, int height = 480,
                           float f = 340.0f) {
  PhCameraIntrinsics lens;
  lens.width = width;
  lens.height = height;
  lens.fx = f;
  lens.fy = f;
  lens.cx = (static_cast<float>(width) - 1.0f) / 2.0f;
  lens.cy = (static_cast<float>(height) - 1.0f) / 2.0f;
  return lens;
}

PhCameraIntrinsics barrel(int width = 640, int height = 480, float f = 300.0f) {
  PhCameraIntrinsics lens = pinhole(width, height, f);
  lens.distortion = PhLensDistortion::BrownConrady;
  lens.coeffs = {-0.18f, 0.03f, 0.001f, -0.002f};
  return lens;
}

PhCameraIntrinsics fisheye(int size = 800, float f = 240.0f) {
  PhCameraIntrinsics lens = pinhole(size, size, f);
  lens.distortion = PhLensDistortion::KannalaBrandt4;
  // As a real one: rising all the way round, to more than it could see.
  lens.coeffs = {0.01f, -0.002f, 0.0003f, -0.00002f};
  return lens;
}

Eigen::Vector3f rotated(const PhQuaternionf &q, const Eigen::Vector3f &v) {
  return q.toEigen() * v;
}

float angleBetween(const PhQuaternionf &a, const PhQuaternionf &b) {
  return a.toEigen().angularDistance(b.toEigen()) * 180.0f / kPi;
}

// Places all around, each one seen by the cameras it falls in.
std::vector<PhRigRayPairs>
raysSeenBy(const std::vector<PhQuaternionf> &rotations,
           const PhCameraIntrinsics &lens, int places, float noisePixels,
           float strayShare, uint32_t seed) {
  std::mt19937 random(seed);
  std::normal_distribution<float> normal;
  std::uniform_real_distribution<float> unit(0.0f, 1.0f);
  std::vector<PhRigRayPairs> pairs;
  for (size_t a = 0; a < rotations.size(); ++a)
    for (size_t b = a + 1; b < rotations.size(); ++b) {
      PhRigRayPairs pair;
      pair.a = static_cast<int>(a);
      pair.b = static_cast<int>(b);
      pairs.push_back(pair);
    }
  const auto seen = [&](const Eigen::Vector3f &world, size_t c,
                        PhVector3f &ray) {
    const Eigen::Vector3f local = rotations[c].toEigen().conjugate() * world;
    PhVector2f pixel;
    if (!lens.projectDirection(PhVector3f(local), pixel) || pixel.x() < 0.0f ||
        pixel.y() < 0.0f || pixel.x() > lens.width - 1.0f ||
        pixel.y() > lens.height - 1.0f)
      return false;
    ray = lens.rayThrough(pixel.x() + normal(random) * noisePixels,
                          pixel.y() + normal(random) * noisePixels);
    return true;
  };
  for (int i = 0; i < places; ++i) {
    const Eigen::Vector3f world =
        Eigen::Vector3f(normal(random), normal(random), normal(random))
            .normalized();
    for (PhRigRayPairs &pair : pairs) {
      PhVector3f inA, inB;
      if (seen(world, pair.a, inA) && seen(world, pair.b, inB)) {
        if (unit(random) < strayShare) {
          // Something else that merely looked alike.
          const Eigen::Vector3f other =
              rotations[pair.b].toEigen().conjugate() *
              Eigen::Vector3f(normal(random), normal(random), normal(random))
                  .normalized();
          inB = PhVector3f(other);
        }
        pair.inA.push_back(inA);
        pair.inB.push_back(inB);
      }
    }
  }
  return pairs;
}

// A world that is not a repeating pattern, and has a known colour everywhere.
void worldColour(const Eigen::Vector3f &direction, uint8_t rgb[3]) {
  const Eigen::Vector3f d = direction.normalized();
  const float a = 0.5f + 0.5f * std::sin(9.0f * d.x() + 2.0f * d.y());
  const float b = 0.5f + 0.5f * std::sin(11.0f * d.y() - 3.0f * d.z());
  const float c = 0.5f + 0.5f * std::sin(13.0f * d.z() + 5.0f * d.x());
  rgb[0] = static_cast<uint8_t>(30.0f + 195.0f * a);
  rgb[1] = static_cast<uint8_t>(30.0f + 195.0f * b);
  rgb[2] = static_cast<uint8_t>(30.0f + 195.0f * c);
}

// What a camera of the rig shows of that world.
std::shared_ptr<PhImage>
photograph(const PhCameraIntrinsics &lens, const PhQuaternionf &rotation,
           float gain = 1.0f, PhPixelFormat format = PhPixelFormat::RGBA8) {
  auto image = std::make_shared<PhImage>(lens.width, lens.height, format);
  const int bytes = image->bytesPerPixel();
  for (int v = 0; v < lens.height; ++v)
    for (int u = 0; u < lens.width; ++u) {
      const PhVector3f ray =
          lens.rayThrough(static_cast<float>(u), static_cast<float>(v));
      uint8_t rgb[3];
      worldColour(rotated(rotation, ray.toEigen()), rgb);
      uint8_t *out =
          image->data() + (static_cast<size_t>(v) * lens.width + u) * bytes;
      for (int c = 0; c < 3; ++c)
        out[c] = static_cast<uint8_t>(
            std::clamp(std::lround(rgb[c] * gain), 0l, 255l));
      if (bytes == 4)
        out[3] = 255;
    }
  return image;
}

// The rig's direction for a point of an equirectangular picture, from what one
// is: the middle is ahead (+z), the right of it to the right (+x), the top of
// it above (-y, the frame having y down).
Eigen::Vector3f aheadIsTheMiddle(float u, float v) {
  const float longitude = (u - 0.5f) * 2.0f * kPi;
  const float latitude = (0.5f - v) * kPi;
  return Eigen::Vector3f(std::cos(latitude) * std::sin(longitude),
                         -std::sin(latitude),
                         std::cos(latitude) * std::cos(longitude));
}

struct Difference {
  double mean = 0.0;
  int worst = 0;
  int covered = 0;
  int total = 0;
};

Difference fromTheWorld(const PhImage &panorama, float gain = 1.0f) {
  Difference difference;
  double sum = 0.0;
  for (int v = 0; v < panorama.height(); ++v)
    for (int u = 0; u < panorama.width(); ++u) {
      ++difference.total;
      const uint8_t *in =
          panorama.data() + (static_cast<size_t>(v) * panorama.width() + u) * 4;
      if (in[3] == 0)
        continue;
      ++difference.covered;
      uint8_t rgb[3];
      worldColour(aheadIsTheMiddle((u + 0.5f) / panorama.width(),
                                   (v + 0.5f) / panorama.height()),
                  rgb);
      for (int c = 0; c < 3; ++c) {
        const int off = std::abs(
            static_cast<int>(in[c]) -
            static_cast<int>(std::clamp(std::lround(rgb[c] * gain), 0l, 255l)));
        sum += off;
        difference.worst = std::max(difference.worst, off);
      }
    }
  difference.mean = sum / std::max(difference.covered * 3, 1);
  return difference;
}

std::vector<const PhImage *>
pointersTo(const std::vector<std::shared_ptr<PhImage>> &images) {
  std::vector<const PhImage *> pointers;
  for (const auto &image : images)
    pointers.push_back(image.get());
  return pointers;
}

std::vector<PhPanoramaCamera> rigOf(const std::vector<PhQuaternionf> &rotations,
                                    const PhCameraIntrinsics &lens) {
  std::vector<PhPanoramaCamera> cameras;
  for (const PhQuaternionf &rotation : rotations)
    cameras.push_back({lens, rotation});
  return cameras;
}

// Three fisheyes facing apart: all round, with overlaps of a good width.
std::vector<PhQuaternionf> threeAround() {
  return {PhQuaternionf(), aboutAxes(120.0f, 0.0f), aboutAxes(240.0f, 0.0f)};
}

} // namespace

TEST(PhCameraIntrinsicsDirection, MeansWhatProjectMeansInFront) {
  for (const PhCameraIntrinsics &lens : {pinhole(), barrel(), fisheye()})
    for (float x : {-0.6f, 0.0f, 0.3f})
      for (float y : {-0.4f, 0.2f}) {
        const PhVector3f direction(x, y, 1.0f);
        PhVector2f pixel;
        ASSERT_TRUE(lens.projectDirection(direction, pixel));
        const PhVector2f through = lens.project(direction);
        EXPECT_NEAR(pixel.x(), through.x(), 1e-2f);
        EXPECT_NEAR(pixel.y(), through.y(), 1e-2f);
        // Length does not come into it.
        PhVector2f longer;
        ASSERT_TRUE(lens.projectDirection(
            PhVector3f(direction.toEigen() * 7.0f), longer));
        EXPECT_NEAR(pixel.x(), longer.x(), 1e-2f);
      }
}

TEST(PhCameraIntrinsicsDirection, AFisheyeSeesBehindItsPlane) {
  // A plain equidistant fisheye, written out: the image is f * angle off axis.
  PhCameraIntrinsics lens = fisheye();
  lens.coeffs = {1e-7f, 0.0f, 0.0f, 0.0f};
  for (float degrees : {60.0f, 89.0f, 91.0f, 120.0f}) {
    const float angle = degrees * kPi / 180.0f;
    const PhVector3f direction(std::sin(angle), 0.0f, std::cos(angle));
    PhVector2f pixel;
    ASSERT_TRUE(lens.projectDirection(direction, pixel)) << degrees;
    EXPECT_NEAR(pixel.x(), lens.cx + lens.fx * angle, 0.05f) << degrees;
    EXPECT_NEAR(pixel.y(), lens.cy, 1e-3f) << degrees;
    // And back.
    const PhVector3f ray = lens.rayThrough(pixel.x(), pixel.y());
    EXPECT_NEAR(ray.x(), direction.x(), 1e-3f) << degrees;
    EXPECT_NEAR(ray.z(), direction.z(), 1e-3f) << degrees;
  }
}

TEST(PhCameraIntrinsicsDirection, ARayThroughAPixelComesBackToIt) {
  for (const PhCameraIntrinsics &lens : {pinhole(), barrel(), fisheye()})
    for (float u : {3.0f, 200.0f, 320.0f, 630.0f})
      for (float v : {4.0f, 130.0f, 470.0f}) {
        const PhVector3f ray = lens.rayThrough(u, v);
        EXPECT_NEAR(ray.norm(), 1.0f, 1e-4f);
        PhVector2f pixel;
        ASSERT_TRUE(lens.projectDirection(ray, pixel));
        EXPECT_NEAR(pixel.x(), u, 0.02f);
        EXPECT_NEAR(pixel.y(), v, 0.02f);
      }
}

TEST(PhCameraIntrinsicsDirection, PastWhereAFisheyeTurnsBackItHasNoAnswer) {
  // Fitted polynomials do turn back somewhere past what they were fitted on,
  // and would have what is behind the lens in the middle of the picture.
  PhCameraIntrinsics lens = fisheye();
  lens.coeffs = {0.02f, -0.004f, 0.001f, -0.0002f};
  const auto at = [](float degrees) {
    const float angle = degrees * kPi / 180.0f;
    return PhVector3f(std::sin(angle), 0.0f, std::cos(angle));
  };
  PhVector2f pixel;
  EXPECT_TRUE(lens.projectDirection(at(100.0f), pixel));
  EXPECT_FALSE(lens.projectDirection(at(170.0f), pixel));
  // A pixel beyond the furthest the image gets stays this side of the fold.
  const PhVector3f ray = lens.rayThrough(lens.cx + 2.6f * lens.fx, lens.cy);
  EXPECT_TRUE(lens.projectDirection(ray, pixel));
  EXPECT_GT(pixel.x(), lens.cx + 2.0f * lens.fx);
}

TEST(PhCameraIntrinsicsDirection, OtherLensesDoNotAnswerBehindThem) {
  PhVector2f pixel;
  EXPECT_FALSE(
      pinhole().projectDirection(PhVector3f(0.0f, 0.0f, -1.0f), pixel));
  EXPECT_FALSE(barrel().projectDirection(PhVector3f(1.0f, 0.0f, 0.0f), pixel));
  EXPECT_FALSE(pinhole().projectDirection(PhVector3f(0.0f, 0.0f, 0.0f), pixel));
}

TEST(PhCameraRig, TwoCamerasFromCleanRays) {
  const std::vector<PhQuaternionf> truth = {PhQuaternionf(),
                                            aboutAxes(60.0f, 10.0f)};
  const PhRigSolution solution =
      phSolveRigRotations(2, raysSeenBy(truth, pinhole(), 4000, 0.0f, 0.0f, 1));
  ASSERT_TRUE(solution.solved) << solution.error;
  EXPECT_LT(angleBetween(solution.rotations[1], truth[1]), 0.01f);
  EXPECT_LT(solution.rmsDegrees, 0.01f);
}

TEST(PhCameraRig, TheRotationIsRigFromCamera) {
  // Written out for one turn: the second camera turned 60 degrees to the right
  // has at the left of its picture what the first has at the right of its own.
  const PhQuaternionf turned = aboutAxes(60.0f, 0.0f);
  const Eigen::Vector3f ahead = rotated(turned, Eigen::Vector3f::UnitZ());
  EXPECT_NEAR(ahead.x(), std::sin(60.0f * kPi / 180.0f), 1e-5f);
  EXPECT_NEAR(ahead.z(), 0.5f, 1e-5f);
  const PhRigSolution solution = phSolveRigRotations(
      2, raysSeenBy({PhQuaternionf(), turned}, pinhole(), 4000, 0.0f, 0.0f, 2));
  ASSERT_TRUE(solution.solved) << solution.error;
  const Eigen::Vector3f solved =
      rotated(solution.rotations[1], Eigen::Vector3f::UnitZ());
  EXPECT_NEAR(solved.x(), ahead.x(), 1e-3f);
  EXPECT_NEAR(solved.z(), ahead.z(), 1e-3f);
}

TEST(PhCameraRig, ARingWithAnUpCameraSurvivesWrongMatchesAndNoise) {
  const std::vector<PhQuaternionf> truth = ringOfEight();
  // Every draw: one that happened to pass would say little.
  for (uint32_t seed = 10; seed < 16; ++seed) {
    const PhRigSolution solution = phSolveRigRotations(
        8, raysSeenBy(truth, pinhole(), 8000, 0.5f, 0.35f, seed));
    ASSERT_TRUE(solution.solved) << solution.error;
    for (int c = 0; c < 8; ++c)
      EXPECT_LT(angleBetween(solution.rotations[c], truth[c]), 0.05f)
          << "camera " << c << " seed " << seed;
    EXPECT_LT(solution.rmsDegrees, 0.3f);
  }
}

TEST(PhCameraRig, FirstCameraIsTheFrame) {
  std::vector<PhQuaternionf> truth = ringOfEight();
  const PhQuaternionf turn = aboutAxes(33.0f, 12.0f);
  for (PhQuaternionf &rotation : truth)
    rotation =
        PhQuaternionf(Eigen::Quaternionf(turn.toEigen() * rotation.toEigen()));
  const PhRigSolution solution =
      phSolveRigRotations(8, raysSeenBy(truth, pinhole(), 6000, 0.2f, 0.0f, 3));
  ASSERT_TRUE(solution.solved) << solution.error;
  EXPECT_LT(angleBetween(solution.rotations[0], PhQuaternionf()), 1e-3f);
  // What it found is the same rig with the first camera's turn taken out.
  for (int c = 1; c < 8; ++c) {
    const PhQuaternionf expected(
        Eigen::Quaternionf(turn.toEigen().conjugate() * truth[c].toEigen()));
    EXPECT_LT(angleBetween(solution.rotations[c], expected), 0.05f) << c;
  }
}

TEST(PhCameraRig, ARingClosesRatherThanLeavingItAllInTheLastOverlap) {
  // Without the whole being solved together, a chain of noisy overlaps leaves
  // what accumulated between the last camera and the first.
  const std::vector<PhQuaternionf> truth = ringOfEight();
  const PhRigSolution solution =
      phSolveRigRotations(8, raysSeenBy(truth, pinhole(), 3000, 1.0f, 0.0f, 4));
  ASSERT_TRUE(solution.solved) << solution.error;
  for (const PhRigOverlapReport &overlap : solution.overlaps)
    if (overlap.used)
      EXPECT_LT(overlap.rmsDegrees, 0.45f) << overlap.a << "-" << overlap.b;
}

TEST(PhCameraRig, ACameraThatSharesNothingIsNamed) {
  const std::vector<PhQuaternionf> truth = {
      PhQuaternionf(), aboutAxes(50.0f, 0.0f), aboutAxes(180.0f, 0.0f)};
  const PhRigSolution solution =
      phSolveRigRotations(3, raysSeenBy(truth, pinhole(), 4000, 0.0f, 0.0f, 5));
  EXPECT_FALSE(solution.solved);
  EXPECT_NE(solution.error.find("Camera 3"), std::string::npos)
      << solution.error;
  EXPECT_TRUE(solution.rotations.empty());
}

TEST(PhCameraRig, NothingButNoiseIsNotAnOverlap) {
  std::mt19937 random(6);
  std::normal_distribution<float> normal;
  PhRigRayPairs pair;
  pair.a = 0;
  pair.b = 1;
  for (int i = 0; i < 2000; ++i) {
    pair.inA.emplace_back(normal(random), normal(random), 2.0f);
    pair.inB.emplace_back(normal(random), normal(random), 2.0f);
  }
  const PhRigSolution solution = phSolveRigRotations(2, {pair});
  EXPECT_FALSE(solution.solved);
  EXPECT_NE(solution.error.find("Camera 2"), std::string::npos)
      << solution.error;
}

TEST(PhCameraRig, PlacesAllInOneSpotSayNothingOfTheTurnAboutThem) {
  // A patch two and a half degrees across: some pairs far enough apart to try,
  // and little to hold the turn about its middle against any error at all.
  PhRigRayPairs pair;
  pair.a = 0;
  pair.b = 1;
  const PhQuaternionf turn = aboutAxes(30.0f, 0.0f);
  std::mt19937 random(7);
  std::uniform_real_distribution<float> along(-0.022f, 0.022f);
  while (pair.inA.size() < 200) {
    const float x = along(random);
    const float y = along(random);
    if (x * x + y * y > 0.022f * 0.022f)
      continue;
    const Eigen::Vector3f a(x, y, 1.0f);
    pair.inA.emplace_back(a);
    pair.inB.emplace_back(Eigen::Vector3f(turn.toEigen().conjugate() * a));
  }
  EXPECT_FALSE(phSolveRigRotations(2, {pair}).solved);
}

TEST(PhCameraRig, AnOverlapThatCannotBeTrueIsLeftOut) {
  // A window matching itself one along: many pairs, all in agreement, wrong.
  // Lenses wide enough for each camera to overlap more than its neighbours:
  // with one way round a ring and one wrong overlap, nothing says which it is.
  const std::vector<PhQuaternionf> truth = ringOfEight();
  std::vector<PhRigRayPairs> pairs =
      raysSeenBy(truth, pinhole(640, 480, 220.0f), 8000, 0.2f, 0.0f, 8);
  int spoiled = -1;
  for (size_t i = 0; i < pairs.size(); ++i)
    if (pairs[i].a == 1 && pairs[i].b == 2) {
      const PhQuaternionf off = aboutAxes(4.0f, 3.0f);
      for (PhVector3f &ray : pairs[i].inB)
        ray = PhVector3f(Eigen::Vector3f(off.toEigen() * ray.toEigen()));
      spoiled = static_cast<int>(i);
    }
  ASSERT_GE(spoiled, 0);
  ASSERT_GE(pairs[spoiled].inA.size(), 100u);
  const PhRigSolution solution = phSolveRigRotations(8, pairs);
  ASSERT_TRUE(solution.solved) << solution.error;
  EXPECT_FALSE(solution.overlaps[spoiled].used);
  for (int c = 0; c < 8; ++c)
    EXPECT_LT(angleBetween(solution.rotations[c], truth[c]), 0.05f) << c;
}

TEST(PhCameraRig, ARingThatCannotCloseIsNotOpenedUp) {
  // Parallax: every overlap says its cameras are further apart than they are,
  // so the ring has too much in it. Cutting one would put it all in one seam.
  std::vector<PhQuaternionf> truth;
  for (int i = 0; i < 7; ++i)
    truth.push_back(aboutAxes(360.0f * i / 7.0f, 0.0f));
  std::vector<PhRigRayPairs> pairs;
  std::mt19937 random(9);
  std::uniform_real_distribution<float> across(-0.7f, 0.7f);
  const PhQuaternionf more = aboutAxes(2.5f, 0.0f);
  for (int i = 0; i < 7; ++i) {
    PhRigRayPairs pair;
    pair.a = i;
    pair.b = (i + 1) % 7;
    const Eigen::Quaternionf bFromA = truth[pair.b].toEigen().conjugate() *
                                      truth[pair.a].toEigen() * more.toEigen();
    // Some overlaps with far less in them than others.
    for (int k = 0; k < (i == 3 ? 40 : 400); ++k) {
      const Eigen::Vector3f inA(0.75f + across(random) * 0.3f, across(random),
                                1.0f);
      pair.inA.emplace_back(inA);
      pair.inB.emplace_back(Eigen::Vector3f(bFromA * inA));
    }
    pairs.push_back(pair);
  }
  PhRigOptions options;
  const PhRigSolution solution = phSolveRigRotations(7, pairs, options);
  ASSERT_TRUE(solution.solved) << solution.error;
  float most = 0.0f;
  float least = 100.0f;
  for (const PhRigOverlapReport &overlap : solution.overlaps) {
    EXPECT_TRUE(overlap.used) << overlap.a << "-" << overlap.b;
    most = std::max(most, overlap.rmsDegrees);
    least = std::min(least, overlap.rmsDegrees);
  }
  // Shared out, and said to be there.
  EXPECT_GT(solution.rmsDegrees, 1.5f);
  EXPECT_LT(most, least * 1.3f);
}

TEST(PhCameraRig, GainsBringCamerasTogetherAndStayNearOne) {
  // Three cameras, the middle one exposed 1.4 times as much.
  std::vector<PhRigOverlapColour> overlaps;
  const auto seen = [](float x) { return PhVector3f(x, x * 0.8f, x * 0.6f); };
  overlaps.push_back({0, 1, seen(100.0f), seen(140.0f), 5000.0});
  overlaps.push_back({1, 2, seen(112.0f), seen(80.0f), 5000.0});
  const std::vector<PhVector3f> gains = phSolveRigGains(3, overlaps);
  ASSERT_EQ(gains.size(), 3u);
  EXPECT_NEAR(gains[0].x() * 100.0f, gains[1].x() * 140.0f, 1.5f);
  EXPECT_NEAR(gains[1].x() * 112.0f, gains[2].x() * 80.0f, 1.5f);
  EXPECT_NEAR(gains[0].x() / gains[1].x(), 1.4f, 0.02f);
  EXPECT_NEAR((gains[0].x() + gains[1].x() + gains[2].x()) / 3.0f, 1.0f, 0.2f);
  // A camera that shares nothing is left as it is.
  EXPECT_FLOAT_EQ(phSolveRigGains(4, overlaps)[3].x(), 1.0f);
}

TEST(PhPanoramaStitcher, EveryPlaceShowsWhatIsThere) {
  const std::vector<PhQuaternionf> rotations = threeAround();
  const PhCameraIntrinsics lens = fisheye();
  std::vector<std::shared_ptr<PhImage>> pictures;
  for (const PhQuaternionf &rotation : rotations)
    pictures.push_back(photograph(lens, rotation));
  PhPanoramaOptions options;
  options.height = 256;
  PhPanoramaStitcher stitcher;
  const auto panorama =
      stitcher.stitch(pointersTo(pictures), rigOf(rotations, lens), options);
  ASSERT_TRUE(panorama);
  EXPECT_EQ(panorama->width(), 512);
  EXPECT_EQ(panorama->height(), 256);
  const Difference difference = fromTheWorld(*panorama);
  EXPECT_GT(difference.covered, difference.total * 8 / 10);
  EXPECT_LT(difference.mean, 1.0);
  EXPECT_LT(difference.worst, 12);
}

TEST(PhPanoramaStitcher, TheMiddleOfThePictureIsWhatTheFirstCameraSees) {
  const PhCameraIntrinsics lens = pinhole();
  const std::vector<PhQuaternionf> rotations = {PhQuaternionf()};
  // A mark to the right of the frame's middle, above it: not mirrored or
  // upside down, which a world of smooth waves could hide.
  auto picture =
      std::make_shared<PhImage>(lens.width, lens.height, PhPixelFormat::RGBA8);
  picture->fill(0, 0, 0, 255);
  const auto mark = [&](float u, float v, uint8_t r, uint8_t g) {
    for (int y = -3; y <= 3; ++y)
      for (int x = -3; x <= 3; ++x) {
        uint8_t *out =
            picture->data() +
            (static_cast<size_t>(static_cast<int>(v) + y) * lens.width +
             static_cast<int>(u) + x) *
                4;
        out[0] = r;
        out[1] = g;
      }
  };
  const PhVector2f right = lens.project(PhVector3f(0.3f, 0.0f, 1.0f));
  const PhVector2f above = lens.project(PhVector3f(0.0f, -0.3f, 1.0f));
  mark(right.x(), right.y(), 255, 0);
  mark(above.x(), above.y(), 0, 255);

  PhPanoramaOptions options;
  options.height = 720;
  PhPanoramaStitcher stitcher;
  const auto panorama =
      stitcher.stitch({picture.get()}, {{lens, rotations[0]}}, options);
  ASSERT_TRUE(panorama);
  const auto at = [&](float longitude, float latitude) {
    const int u =
        static_cast<int>((longitude / 360.0f + 0.5f) * panorama->width());
    const int v =
        static_cast<int>((0.5f - latitude / 180.0f) * panorama->height());
    return panorama->data() +
           (static_cast<size_t>(v) * panorama->width() + u) * 4;
  };
  const float angle = std::atan(0.3f) * 180.0f / kPi;
  EXPECT_GT(at(angle, 0.0f)[0], 200);
  EXPECT_GT(at(0.0f, angle)[1], 200);
  EXPECT_LT(at(-angle, 0.0f)[0], 50);
  EXPECT_LT(at(0.0f, -angle)[1], 50);
  EXPECT_EQ(at(0.0f, 0.0f)[3], 255);
  // Behind it nothing is known.
  EXPECT_EQ(at(170.0f, 0.0f)[3], 0);
}

TEST(PhPanoramaStitcher, OrientationTurnsTheRigInThePicture) {
  const PhCameraIntrinsics lens = pinhole();
  const auto picture = photograph(lens, PhQuaternionf());
  PhPanoramaOptions options;
  options.height = 256;
  PhPanoramaStitcher stitcher;
  const auto ahead =
      stitcher.stitch({picture.get()}, {{lens, PhQuaternionf()}}, options);
  options.orientation =
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.0f, 90.0f, 0.0f));
  const auto turned =
      stitcher.stitch({picture.get()}, {{lens, PhQuaternionf()}}, options);
  ASSERT_TRUE(ahead && turned);
  // The same picture a quarter of the way along, one way or the other.
  const int w = ahead->width();
  int nearlySame[2] = {0, 0};
  for (int v = 0; v < ahead->height(); ++v)
    for (int u = 0; u < w; ++u) {
      const uint8_t *from =
          ahead->data() + (static_cast<size_t>(v) * w + u) * 4;
      if (from[3] == 0)
        continue;
      for (int side = 0; side < 2; ++side) {
        const int along = (u + (side == 0 ? w / 4 : w - w / 4)) % w;
        const uint8_t *to =
            turned->data() + (static_cast<size_t>(v) * w + along) * 4;
        if (to[3] != 0 && std::abs(from[0] - to[0]) < 16)
          ++nearlySame[side];
      }
    }
  EXPECT_GT(std::max(nearlySame[0], nearlySame[1]),
            8 * std::min(nearlySame[0], nearlySame[1]) + 100);
}

TEST(PhPanoramaStitcher, ACameraGoneLeavesItsPartToTheOthers) {
  const std::vector<PhQuaternionf> rotations = threeAround();
  const PhCameraIntrinsics lens = fisheye();
  std::vector<std::shared_ptr<PhImage>> pictures;
  for (const PhQuaternionf &rotation : rotations)
    pictures.push_back(photograph(lens, rotation));
  PhPanoramaOptions options;
  options.height = 256;
  PhPanoramaStitcher stitcher;
  const auto cameras = rigOf(rotations, lens);
  const auto whole = stitcher.stitch(pointersTo(pictures), cameras, options);
  auto pointers = pointersTo(pictures);
  pointers[1] = nullptr;
  const auto missing = stitcher.stitch(pointers, cameras, options);
  ASSERT_TRUE(whole && missing);
  const Difference all = fromTheWorld(*whole);
  const Difference some = fromTheWorld(*missing);
  EXPECT_LT(some.covered, all.covered);
  EXPECT_GT(some.covered, all.covered / 3);
  // What is left is still right, with no dark band at what the others share.
  EXPECT_LT(some.mean, 1.2);
  EXPECT_LT(some.worst, 14);
}

TEST(PhPanoramaStitcher, AcrossASeamNothingJumps) {
  // Two cameras a quarter turn apart on the same world: a step at the edge of a
  // frame, which is what weighting by the distance from it prevents, is a line
  // across the sky once their exposures differ.
  const std::vector<PhQuaternionf> rotations = {PhQuaternionf(),
                                                aboutAxes(40.0f, 0.0f)};
  const PhCameraIntrinsics lens = pinhole(640, 480, 340.0f);
  auto one =
      std::make_shared<PhImage>(lens.width, lens.height, PhPixelFormat::RGBA8);
  auto two =
      std::make_shared<PhImage>(lens.width, lens.height, PhPixelFormat::RGBA8);
  one->fill(100, 100, 100, 255);
  two->fill(140, 140, 140, 255);
  PhPanoramaOptions options;
  options.height = 1024;
  options.seamSharpness = 1.0f;
  PhPanoramaStitcher stitcher;
  const auto panorama =
      stitcher.stitch({one.get(), two.get()}, rigOf(rotations, lens), options);
  ASSERT_TRUE(panorama);
  const int v = panorama->height() / 2;
  int biggest = 0;
  int last = -1;
  int seen100 = 0;
  int seen140 = 0;
  for (int u = 0; u < panorama->width(); ++u) {
    const uint8_t *in =
        panorama->data() + (static_cast<size_t>(v) * panorama->width() + u) * 4;
    if (in[3] == 0) {
      last = -1;
      continue;
    }
    seen100 += in[0] == 100;
    seen140 += in[0] == 140;
    if (last >= 0)
      biggest = std::max(biggest, std::abs(in[0] - last));
    last = in[0];
  }
  EXPECT_GT(seen100, 0);
  EXPECT_GT(seen140, 0);
  EXPECT_LE(biggest, 2);
}

TEST(PhPanoramaStitcher, ASharperSeamIsNarrower) {
  const std::vector<PhQuaternionf> rotations = {PhQuaternionf(),
                                                aboutAxes(40.0f, 0.0f)};
  const PhCameraIntrinsics lens = pinhole(640, 480, 340.0f);
  auto one =
      std::make_shared<PhImage>(lens.width, lens.height, PhPixelFormat::RGBA8);
  auto two =
      std::make_shared<PhImage>(lens.width, lens.height, PhPixelFormat::RGBA8);
  one->fill(100, 100, 100, 255);
  two->fill(200, 200, 200, 255);
  const auto blended = [&](float sharpness) {
    PhPanoramaOptions options;
    options.height = 1024;
    options.seamSharpness = sharpness;
    PhPanoramaStitcher stitcher;
    const auto panorama = stitcher.stitch({one.get(), two.get()},
                                          rigOf(rotations, lens), options);
    int count = 0;
    const int v = panorama->height() / 2;
    for (int u = 0; u < panorama->width(); ++u) {
      const uint8_t *in = panorama->data() +
                          (static_cast<size_t>(v) * panorama->width() + u) * 4;
      if (in[3] != 0 && in[0] > 105 && in[0] < 195)
        ++count;
    }
    return count;
  };
  EXPECT_LT(blended(16.0f), blended(1.0f) / 3);
}

TEST(PhPanoramaStitcher, MaxAngleLeavesTheFrameOutsideACircle) {
  const PhCameraIntrinsics lens = fisheye(800, 240.0f);
  auto picture =
      std::make_shared<PhImage>(lens.width, lens.height, PhPixelFormat::RGBA8);
  picture->fill(200, 200, 200, 255);
  PhPanoramaOptions options;
  options.height = 512;
  options.maxAngle = 60.0f;
  PhPanoramaStitcher stitcher;
  const auto panorama =
      stitcher.stitch({picture.get()}, {{lens, PhQuaternionf()}}, options);
  ASSERT_TRUE(panorama);
  const auto covered = [&](float longitude) {
    const int u =
        static_cast<int>((longitude / 360.0f + 0.5f) * panorama->width());
    return panorama->data()[(static_cast<size_t>(panorama->height() / 2) *
                                 panorama->width() +
                             u) *
                                4 +
                            3] != 0;
  };
  EXPECT_TRUE(covered(0.0f));
  EXPECT_TRUE(covered(58.0f));
  EXPECT_TRUE(covered(-58.0f));
  EXPECT_FALSE(covered(62.0f));
  EXPECT_FALSE(covered(-62.0f));
}

TEST(PhPanoramaStitcher, AFisheyeFillsBeyondAHemisphere) {
  // 190 degrees of it: what an ordinary camera model has no answer to.
  PhCameraIntrinsics lens = fisheye(800, 220.0f);
  const auto picture = photograph(lens, PhQuaternionf());
  PhPanoramaOptions options;
  options.height = 512;
  options.maxAngle = 95.0f;
  PhPanoramaStitcher stitcher;
  const auto panorama =
      stitcher.stitch({picture.get()}, {{lens, PhQuaternionf()}}, options);
  ASSERT_TRUE(panorama);
  const int u = static_cast<int>((92.0f / 360.0f + 0.5f) * panorama->width());
  const uint8_t *in =
      panorama->data() +
      (static_cast<size_t>(panorama->height() / 2) * panorama->width() + u) * 4;
  EXPECT_EQ(in[3], 255);
  EXPECT_LT(fromTheWorld(*panorama).mean, 1.5);
}

TEST(PhPanoramaStitcher, GainsMakeUpForExposure) {
  const std::vector<PhQuaternionf> rotations = threeAround();
  const PhCameraIntrinsics lens = fisheye();
  // One over and one under, none of it so far as to clip.
  const std::vector<float> exposures = {1.0f, 1.1f, 0.8f};
  std::vector<std::shared_ptr<PhImage>> pictures;
  for (size_t i = 0; i < rotations.size(); ++i)
    pictures.push_back(photograph(lens, rotations[i], exposures[i]));
  PhPanoramaOptions options;
  options.height = 256;
  options.seamSharpness = 1.0f;
  PhPanoramaStitcher stitcher;
  const auto cameras = rigOf(rotations, lens);
  const auto pointers = pointersTo(pictures);
  const auto before = stitcher.stitch(pointers, cameras, options);
  const std::vector<PhVector3f> gains =
      phSolveRigGains(3, stitcher.measureOverlaps(pointers));
  // Up to the overall level, which nothing here can tell: each against the
  // first.
  EXPECT_NEAR(gains[1].x() / gains[0].x(), 1.0f / 1.1f, 0.03f);
  EXPECT_NEAR(gains[2].x() / gains[0].x(), 1.0f / 0.8f, 0.03f);
  stitcher.setGains(gains);
  const auto after = stitcher.stitch(pointers, cameras, options);
  ASSERT_TRUE(before && after);
  // Against the world, at whatever level the whole now is.
  EXPECT_LT(fromTheWorld(*after, gains[0].x()).mean,
            fromTheWorld(*before).mean / 3.0);
}

TEST(PhPanoramaStitcher, RgbIsReadAsItIs) {
  const std::vector<PhQuaternionf> rotations = threeAround();
  const PhCameraIntrinsics lens = fisheye(400, 120.0f);
  std::vector<std::shared_ptr<PhImage>> pictures;
  for (const PhQuaternionf &rotation : rotations)
    pictures.push_back(photograph(lens, rotation, 1.0f, PhPixelFormat::RGB8));
  PhPanoramaOptions options;
  options.height = 128;
  PhPanoramaStitcher stitcher;
  const auto panorama =
      stitcher.stitch(pointersTo(pictures), rigOf(rotations, lens), options);
  ASSERT_TRUE(panorama);
  EXPECT_LT(fromTheWorld(*panorama).mean, 1.5);
}

TEST(PhPanoramaStitcher, AnotherLayoutReadsTheSameWorld) {
  // A cross: every cell is a face, each place checked through the engine's own
  // table for the layout, which the environment reads by.
  const std::vector<PhQuaternionf> rotations = threeAround();
  const PhCameraIntrinsics lens = fisheye(400, 120.0f);
  std::vector<std::shared_ptr<PhImage>> pictures;
  for (const PhQuaternionf &rotation : rotations)
    pictures.push_back(photograph(lens, rotation));
  PhPanoramaOptions options;
  options.layout = PhEnvironmentLayout::CubemapCross;
  options.height = 240;
  PhPanoramaStitcher stitcher;
  const auto panorama =
      stitcher.stitch(pointersTo(pictures), rigOf(rotations, lens), options);
  ASSERT_TRUE(panorama);
  EXPECT_EQ(panorama->width(), 320);
  int blank = 0;
  double sum = 0.0;
  int counted = 0;
  for (int v = 0; v < panorama->height(); ++v)
    for (int u = 0; u < panorama->width(); ++u) {
      PhVector3f direction;
      const uint8_t *in = panorama->data() +
                          (static_cast<size_t>(v) * panorama->width() + u) * 4;
      if (!phEnvUvToDirection(PhVector2f((u + 0.5f) / panorama->width(),
                                         (v + 0.5f) / panorama->height()),
                              options.layout, direction)) {
        blank += in[3] == 0;
        continue;
      }
      if (in[3] == 0)
        continue;
      uint8_t rgb[3];
      worldColour(-direction.toEigen(), rgb);
      sum += std::abs(static_cast<int>(in[0]) - static_cast<int>(rgb[0]));
      ++counted;
    }
  EXPECT_GT(blank, 0);
  EXPECT_GT(counted, 30000);
  EXPECT_LT(sum / counted, 1.5);
}

TEST(PhPanoramaStitcher, ChangingARotationChangesThePicture) {
  std::vector<PhQuaternionf> rotations = threeAround();
  const PhCameraIntrinsics lens = fisheye(400, 120.0f);
  std::vector<std::shared_ptr<PhImage>> pictures;
  for (const PhQuaternionf &rotation : rotations)
    pictures.push_back(photograph(lens, rotation));
  PhPanoramaOptions options;
  options.height = 128;
  PhPanoramaStitcher stitcher;
  const auto pointers = pointersTo(pictures);
  ASSERT_LT(
      fromTheWorld(*stitcher.stitch(pointers, rigOf(rotations, lens), options))
          .mean,
      1.5);
  rotations[1] = aboutAxes(130.0f, 0.0f);
  EXPECT_GT(
      fromTheWorld(*stitcher.stitch(pointers, rigOf(rotations, lens), options))
          .mean,
      3.0);
}

TEST(PhPanoramaStitcher, HowLongAPictureTakes) {
  const std::vector<PhQuaternionf> rotations = ringOfEight();
  const PhCameraIntrinsics lens = barrel(1920, 1080, 800.0f);
  std::vector<std::shared_ptr<PhImage>> pictures;
  auto first =
      std::make_shared<PhImage>(lens.width, lens.height, PhPixelFormat::RGBA8);
  first->fill(90, 120, 150, 255);
  for (size_t i = 0; i < rotations.size(); ++i)
    pictures.push_back(first);
  const auto pointers = pointersTo(pictures);
  const auto cameras = rigOf(rotations, lens);
  for (int height : {1024, 2048}) {
    PhPanoramaOptions options;
    options.height = height;
    PhPanoramaStitcher stitcher;
    auto into = std::make_shared<PhImage>(
        phPanoramaWidth(options.layout, height), height, PhPixelFormat::RGBA8);
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now();
    ASSERT_TRUE(stitcher.stitchInto(pointers, cameras, options, *into));
    const double built =
        std::chrono::duration<double>(Clock::now() - start).count();
    start = Clock::now();
    constexpr int kRounds = 10;
    for (int i = 0; i < kRounds; ++i)
      stitcher.stitchInto(pointers, cameras, options, *into);
    const double each =
        std::chrono::duration<double>(Clock::now() - start).count() / kRounds;
    std::printf("8 at 1080p to %dx%d: %.0f ms the first, %.1f ms each after\n",
                into->width(), height, built * 1000.0, each * 1000.0);
    // Not a measure of anything but that the table is being kept.
    EXPECT_LT(each, built);
  }
}
