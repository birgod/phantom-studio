#include "PhCvMarkers.hpp"

#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <device/sensor/PhSensor.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhListValue.hpp>
#include <math/PhQuaternion.hpp>
#include <ml/PhTensor.hpp>
#include "PhCvCodeImageNodes.hpp"
#include "PhCvCodes.hpp"
#include "PhCvCodesNode.hpp"
#include "PhCvImage.hpp"
#include "PhCvMarkersNode.hpp"

#include <chrono>
#include <cmath>
#include <numbers>
#include <string>
#include <thread>

#include <gtest/gtest.h>
#include <opencv2/geometry.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>

namespace {

constexpr int64_t kMs = 1'000'000;
constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;

cv::Mat greyRoom(int width = 640, int height = 480) {
  return cv::Mat(height, width, CV_8UC1, cv::Scalar(140));
}

// A little of what a camera adds.
std::shared_ptr<PhImage> taken(const cv::Mat &scene) {
  cv::Mat picture, noise(scene.size(), CV_16SC1), sum;
  cv::GaussianBlur(scene, picture, cv::Size(0, 0), 0.8);
  cv::RNG(7).fill(noise, cv::RNG::NORMAL, 0, 3);
  picture.convertTo(sum, CV_16S);
  sum += noise;
  sum.convertTo(picture, CV_8U);
  return PhCv::toImage(picture);
}

// Puts a printed picture into the scene with the corners of what is inside its
// margin (pixels of the print) at `to`.
void put(cv::Mat &scene, const PhImage &print, int margin,
         const std::array<cv::Point2f, 4> &to) {
  const cv::Mat paper =
      PhCv::toMat(*PhImageOps::convert(print, PhPixelFormat::R8)).clone();
  const float near = static_cast<float>(margin) - 0.5f;
  const float far = static_cast<float>(paper.cols - margin) - 0.5f;
  const std::vector<cv::Point2f> from{
      {near, near}, {far, near}, {far, far}, {near, far}};
  const cv::Mat place = cv::getPerspectiveTransform(
      from, std::vector<cv::Point2f>(to.begin(), to.end()));
  cv::Mat seen, where;
  cv::warpPerspective(paper, seen, place, scene.size(), cv::INTER_AREA);
  cv::warpPerspective(cv::Mat(paper.size(), CV_8UC1, cv::Scalar(255)), where,
                      place, scene.size(), cv::INTER_NEAREST);
  seen.copyTo(scene, where);
}

// A square of `side` round a point, turned clockwise by `degrees`.
std::array<cv::Point2f, 4> square(cv::Point2f at, float side, float degrees) {
  const float c = std::cos(degrees * kRadians) * side / 2;
  const float s = std::sin(degrees * kRadians) * side / 2;
  return {cv::Point2f(at.x - c + s, at.y - s - c),
          cv::Point2f(at.x + c + s, at.y + s - c),
          cv::Point2f(at.x + c - s, at.y + s + c),
          cv::Point2f(at.x - c - s, at.y - s + c)};
}

void putMarker(cv::Mat &scene, PhCvMarkerSet set, int id,
               const std::array<cv::Point2f, 4> &to) {
  put(scene, *phCvMarkerImage(set, id, 16, 1), 16, to);
}

void putQr(cv::Mat &scene, const std::string &text,
           const std::array<cv::Point2f, 4> &to) {
  put(scene, *phCvQrImage(text, PhCvQrCorrection::Medium, 8, 4), 32, to);
}

// An EAN-13 barcode, its narrowest bar `bar` pixels wide.
void putEan13(cv::Mat &scene, const std::string &digits, cv::Point at, int bar,
              int height) {
  const char *left[] = {"0001101", "0011001", "0010011", "0111101", "0100011",
                        "0110001", "0101111", "0111011", "0110111", "0001011"};
  const char *parity[] = {"LLLLLL", "LLGLGG", "LLGGLG", "LLGGGL", "LGLLGG",
                          "LGGLLG", "LGGGLL", "LGLGLG", "LGLGGL", "LGGLGL"};
  std::string bars = "101";
  for (int i = 1; i <= 12; ++i) {
    std::string code = left[digits[i] - '0'];
    const bool isRight = i > 6;
    const bool isG = !isRight && parity[digits[0] - '0'][i - 1] == 'G';
    if (isRight || isG)
      for (char &c : code)
        c = c == '0' ? '1' : '0';
    if (isG)
      std::ranges::reverse(code);
    if (i == 7)
      bars += "01010";
    bars += code;
  }
  bars += "101";
  const int width = static_cast<int>(bars.size()) * bar;
  cv::rectangle(
      scene, cv::Rect(at.x - 12 * bar, at.y - 8, width + 24 * bar, height + 16),
      cv::Scalar(255), cv::FILLED);
  for (size_t i = 0; i < bars.size(); ++i)
    if (bars[i] == '1')
      cv::rectangle(
          scene, cv::Rect(at.x + static_cast<int>(i) * bar, at.y, bar, height),
          cv::Scalar(0), cv::FILLED);
}

float worstCorner(const PhCvQuad &found,
                  const std::array<cv::Point2f, 4> &real) {
  float worst = 0.0f;
  for (size_t i = 0; i < 4; ++i)
    worst = std::max(worst, std::hypot(found.corners[i].x() - real[i].x,
                                       found.corners[i].y() - real[i].y));
  return worst;
}

// Steps a node until it has done what it was given.
void work(PhAsyncGraphNode &node) {
  node.process();
  for (int i = 0; i < 10000 && node.running(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    node.process();
  }
  ASSERT_FALSE(node.running());
}

PhVariant out(PhGraphNode &node, const char *name) {
  return node.findOutput(name)->value();
}

uint64_t pulses(PhGraphNode &node, const char *name) {
  return node.findOutput(name)->revision();
}

} // namespace

// ── Markers ───────────────────────────────────────────────────────────────

TEST(PhCvMarkers, AreFoundWhereTheyAreAndAsTheyAreTurned) {
  for (const PhCvMarkerSet set :
       {PhCvMarkerSet::Aruco4x4_50, PhCvMarkerSet::Aruco6x6_250,
        PhCvMarkerSet::AprilTag36h11})
    for (const float turn : {0.0f, 37.0f, 90.0f, 171.0f, -120.0f}) {
      cv::Mat scene = greyRoom();
      const auto a = square({160.3f, 200.6f}, 90.0f, turn);
      const auto b = square({430.0f, 240.0f}, 60.0f, -turn);
      putMarker(scene, set, 31, a);
      putMarker(scene, set, 7, b);
      const auto found = phCvFindMarkers(*taken(scene), set, false);
      ASSERT_EQ(found.size(), 2u) << int(set) << " turned " << turn;
      EXPECT_EQ(found[0].id, 7);
      EXPECT_EQ(found[1].id, 31);
      EXPECT_LT(worstCorner(found[1].quad, a), 1.0f);
      EXPECT_LT(worstCorner(found[0].quad, b), 1.0f);
      EXPECT_NEAR(found[1].quad.centre().x(), 160.3f, 0.5f);
      EXPECT_NEAR(found[1].quad.centre().y(), 200.6f, 0.5f);
      EXPECT_NEAR(found[1].quad.size(), 90.0f, 1.0f);
      EXPECT_NEAR(std::remainder(found[1].quad.turn() - turn, 360.0f), 0.0f,
                  1.0f);
    }
}

TEST(PhCvMarkers, TheMiddleOfATiltedOneIsWhereItsDiagonalsCross) {
  PhCvQuad quad;
  // Its far side half as wide as its near one: the middle is nearer to it.
  quad.corners = {PhVector2f(25, 0), PhVector2f(75, 0), PhVector2f(100, 90),
                  PhVector2f(0, 90)};
  EXPECT_NEAR(quad.centre().x(), 50.0f, 1e-3f);
  EXPECT_NEAR(quad.centre().y(), 30.0f, 1e-3f);
  // Nothing to cross: no numbers that are none.
  quad.corners.fill(PhVector2f(5, 6));
  EXPECT_FLOAT_EQ(quad.centre().x(), 5.0f);
  EXPECT_FLOAT_EQ(quad.centre().y(), 6.0f);
}

TEST(PhCvMarkers, WhatIsMadeOfEverySetIsFound) {
  for (int s = 0; s <= int(PhCvMarkerSet::ArucoMip36h12); ++s) {
    const auto set = static_cast<PhCvMarkerSet>(s);
    const int count = phCvMarkersIn(set);
    ASSERT_GE(count, 30);
    for (const int id : {0, count / 2, count - 1}) {
      const auto image = phCvMarkerImage(set, id, 10, 2);
      ASSERT_TRUE(image);
      EXPECT_EQ(image->format(), PhPixelFormat::RGBA8);
      const auto found = phCvFindMarkers(*image, set, false);
      ASSERT_EQ(found.size(), 1u) << "set " << s << " id " << id;
      EXPECT_EQ(found[0].id, id) << "set " << s;
      EXPECT_NEAR(found[0].quad.turn(), 0.0f, 1.0f) << "set " << s;
    }
    EXPECT_FALSE(phCvMarkerImage(set, count, 10, 2));
    EXPECT_FALSE(phCvMarkerImage(set, -1, 10, 2));
  }
}

TEST(PhCvMarkers, AnAprilTagIsTheRightWayUpAsItsMakersDrawIt) {
  // Tag 5 of 36h11 and of 25h9 in AprilRobotics' apriltag-imgs.
  struct Drawn {
    PhCvMarkerSet set;
    std::vector<std::string> rows;
  };
  const std::vector<Drawn> tags{
      {PhCvMarkerSet::AprilTag36h11,
       {"oooooooooo", "o########o", "o#oooo###o", "o#oo###o#o", "o#oo#oo##o",
        "o#o#o#oo#o", "o###ooo##o", "o#o#oo###o", "o########o", "oooooooooo"}},
      {PhCvMarkerSet::AprilTag25h9,
       {"ooooooooo", "o#######o", "o####oo#o", "o##o#o##o", "o#o##o##o",
        "o###o#o#o", "o#oo#oo#o", "o#######o", "ooooooooo"}}};
  for (const Drawn &tag : tags) {
    const auto image = phCvMarkerImage(tag.set, 5, 1, 1);
    ASSERT_TRUE(image);
    ASSERT_EQ(image->width(), int(tag.rows.size()));
    for (int y = 0; y < image->height(); ++y)
      for (int x = 0; x < image->width(); ++x)
        EXPECT_EQ(image->data()[(y * image->width() + x) * 4] > 127,
                  tag.rows[y][x] == 'o')
            << x << ", " << y;
  }
}

TEST(PhCvMarkers, WhiteOnBlackIsFoundWhenAskedFor) {
  cv::Mat scene = greyRoom();
  putMarker(scene, PhCvMarkerSet::Aruco4x4_50, 3,
            square({320, 240}, 100.0f, 20.0f));
  cv::Mat negative;
  cv::bitwise_not(scene, negative);
  const auto picture = taken(negative);
  EXPECT_TRUE(
      phCvFindMarkers(*picture, PhCvMarkerSet::Aruco4x4_50, false).empty());
  const auto found =
      phCvFindMarkers(*picture, PhCvMarkerSet::Aruco4x4_50, true);
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found[0].id, 3);
  EXPECT_NEAR(found[0].quad.turn(), 20.0f, 1.0f);
}

TEST(PhCvMarkers, NothingIsFoundInNothing) {
  const auto set = PhCvMarkerSet::Aruco4x4_50;
  EXPECT_TRUE(phCvFindMarkers(*taken(greyRoom()), set, true).empty());
  EXPECT_TRUE(
      phCvFindMarkers(PhImage(1, 1, PhPixelFormat::R8), set, false).empty());
  EXPECT_TRUE(phCvFindMarkers(PhImage(), set, false).empty());
}

TEST(PhCvMarkerTracks, AMarkerMissedForAMomentHasNotGone) {
  PhCvMarkerTracks tracks;
  const auto at = [](int id, float x, float side) {
    PhCvMarker marker{id, {}};
    const auto corners = square({x, 50.0f}, side, 90.0f);
    for (size_t i = 0; i < 4; ++i)
      marker.quad.corners[i] = PhVector2f(corners[i].x, corners[i].y);
    return marker;
  };
  const int64_t grace = 200 * kMs;
  int64_t now = 1000 * kMs;
  tracks.see(std::vector{at(4, 100.0f, 30.0f), at(4, 300.0f, 20.0f),
                         at(9, 200.0f, 10.0f)},
             now);
  EXPECT_FALSE(tracks.expire(now, grace));
  EXPECT_EQ(tracks.takeNews(), std::make_optional(std::pair(4, true)));
  EXPECT_EQ(tracks.takeNews(), std::make_optional(std::pair(9, true)));
  EXPECT_FALSE(tracks.takeNews());
  auto frame = tracks.frame(now);
  ASSERT_EQ(frame->objects.size(), 2u);
  // Of the two with one id, the larger; clockwise in the picture is the other
  // way about y.
  EXPECT_FLOAT_EQ(frame->objects[0].position.x(), 100.0f);
  EXPECT_FLOAT_EQ(frame->objects[0].position.z(), 50.0f);
  EXPECT_NEAR(frame->objects[0].width, 30.0f, 1e-3f);
  EXPECT_NEAR(frame->objects[0].yaw, -90.0f * kRadians, 1e-4f);
  // With no other picture nothing goes, however long it is.
  EXPECT_FALSE(tracks.isBusy());
  EXPECT_FALSE(tracks.expire(now + 60000 * kMs, grace));

  now += 100 * kMs;
  tracks.see(std::vector{at(4, 100.0f, 30.0f)}, now);
  EXPECT_FALSE(tracks.expire(now, grace));
  EXPECT_TRUE(tracks.isBusy());
  frame = tracks.frame(now);
  ASSERT_EQ(frame->objects.size(), 2u);
  EXPECT_TRUE(frame->objects[0].seen);
  EXPECT_FALSE(frame->objects[1].seen);
  // Back within its time: no news. Not back: gone, once.
  tracks.see(std::vector{at(4, 100.0f, 30.0f), at(9, 200.0f, 10.0f)},
             now += 50 * kMs);
  tracks.see(std::vector{at(4, 100.0f, 30.0f)}, now += 50 * kMs);
  EXPECT_FALSE(tracks.expire(now, grace));
  EXPECT_FALSE(tracks.takeNews());
  EXPECT_TRUE(tracks.expire(now + 200 * kMs, grace));
  EXPECT_FALSE(tracks.expire(now + 300 * kMs, grace));
  EXPECT_EQ(tracks.takeNews(), std::make_optional(std::pair(9, false)));
  EXPECT_FALSE(tracks.takeNews());
  EXPECT_EQ(tracks.frame(now)->objects.size(), 1u);
}

TEST(PhCvMarkerTracks, SayHowFastOneMovesAndWhenItHasStopped) {
  PhCvMarkerTracks tracks;
  int64_t now = 0;
  float x = 100.0f;
  const auto step = [&](float dx) {
    PhCvMarker marker{1, {}};
    const auto corners = square({x += dx, 50.0f}, 30.0f, 0.0f);
    for (size_t i = 0; i < 4; ++i)
      marker.quad.corners[i] = PhVector2f(corners[i].x, corners[i].y);
    tracks.see(std::vector{marker}, now += 20 * kMs);
    return tracks.frame(now)->objects.front();
  };
  PhTrackedObject object;
  for (int i = 0; i < 50; ++i)
    object = step(4.0f); // 200 a second
  EXPECT_NEAR(object.velocity.x(), 200.0f, 2.0f);
  EXPECT_EQ(object.motion, PhObjectMotion::Moving);
  EXPECT_NEAR(object.age, 0.98f, 1e-3f);
  for (int i = 0; i < 60; ++i)
    object = step(0.0f);
  EXPECT_EQ(object.motion, PhObjectMotion::Settling);
  for (int i = 0; i < 100; ++i)
    object = step(0.0f);
  EXPECT_EQ(object.motion, PhObjectMotion::Stopped);
  EXPECT_NEAR(object.velocity.x(), 0.0f, 0.1f);
}

TEST(PhCvMarkersNode, GivesWhatItFindsAndSaysWhatComesAndGoes) {
  const auto set = PhCvMarkerSet::Aruco4x4_50;
  cv::Mat both = greyRoom(), one = greyRoom();
  putMarker(both, set, 2, square({150, 240}, 60.0f, 30.0f));
  putMarker(both, set, 11, square({450, 240}, 120.0f, 0.0f));
  putMarker(one, set, 2, square({150, 240}, 60.0f, 30.0f));

  PhCvMarkersNode node;
  node.setLostTime(0.0f);
  node.findInput("image")->setValue(PhVariant(taken(both)));
  work(node);
  const auto rows = out(node, "markers").getAs<PhTensor>();
  ASSERT_TRUE(rows);
  EXPECT_EQ(rows->dim(0), 2);
  EXPECT_EQ(rows->dim(1), 5);
  EXPECT_FLOAT_EQ(rows->floatData()[0], 2.0f);
  EXPECT_NEAR(rows->floatData()[1], 150.0f, 0.5f);
  EXPECT_NEAR(rows->floatData()[3], 60.0f, 1.0f);
  EXPECT_NEAR(rows->floatData()[4], 30.0f, 1.0f);
  EXPECT_FLOAT_EQ(rows->floatData()[5], 11.0f);
  const auto outlines = out(node, "outlines").getAs<PhTensor>();
  const auto owners = out(node, "outlineMarkers").getAs<PhTensor>();
  ASSERT_TRUE(outlines && owners);
  EXPECT_EQ(outlines->dim(0), 8);
  EXPECT_EQ(outlines->dim(1), 2);
  ASSERT_EQ(owners->dim(0), 8);
  EXPECT_FLOAT_EQ(owners->floatData()[3], 0.0f);
  EXPECT_FLOAT_EQ(owners->floatData()[4], 1.0f);
  EXPECT_DOUBLE_EQ(out(node, "count").toDouble(), 2.0);
  EXPECT_TRUE(out(node, "image").getAs<PhImage>());
  // The largest, until one is chosen; without a lens, not where in space.
  EXPECT_TRUE(out(node, "found").toBool());
  EXPECT_NEAR(out(node, "center").getAs<PhVector2f>()->x(), 450.0f, 0.5f);
  EXPECT_FALSE(out(node, "position").getAs<PhVector3f>());
  EXPECT_FALSE(out(node, "poses").getAs<PhTensor>());
  EXPECT_EQ(out(node, "error").toString(), "");
  node.setMarker(2);
  node.process();
  EXPECT_NEAR(out(node, "center").getAs<PhVector2f>()->x(), 150.0f, 0.5f);
  EXPECT_NEAR(out(node, "turn").toDouble(), 30.0, 1.0);
  node.setMarker(40);
  node.process();
  EXPECT_FALSE(out(node, "found").toBool());

  // Both have come by now, a pulse each; the same picture again is no news.
  EXPECT_EQ(pulses(node, "appeared"), 2u);
  EXPECT_DOUBLE_EQ(out(node, "id").toDouble(), 11.0);
  node.process();
  EXPECT_FALSE(node.running());
  EXPECT_EQ(pulses(node, "disappeared"), 0u);
  EXPECT_FALSE(node.needsGraphTick());

  node.findInput("image")->setValue(PhVariant(taken(one)));
  work(node);
  node.process();
  EXPECT_EQ(pulses(node, "appeared"), 2u);
  EXPECT_EQ(pulses(node, "disappeared"), 1u);
  EXPECT_DOUBLE_EQ(out(node, "id").toDouble(), 11.0);
  EXPECT_EQ(out(node, "frame").getAs<PhObjectFrame>()->objects.size(), 1u);

  // No picture any more: nothing there either.
  node.findInput("image")->setValue(PhVariant());
  work(node);
  node.process();
  EXPECT_EQ(pulses(node, "disappeared"), 2u);
  EXPECT_FALSE(out(node, "markers").getAs<PhTensor>());
  EXPECT_FALSE(out(node, "image").getAs<PhImage>());
  EXPECT_TRUE(out(node, "frame").getAs<PhObjectFrame>()->objects.empty());
}

TEST(PhCvMarkersNode, SaysWhereInSpaceAMarkerIsGivenTheLens) {
  PhCameraIntrinsics lens;
  lens.width = 1280;
  lens.height = 960;
  lens.fx = lens.fy = 1000.0f;
  lens.cx = 650.0f;
  lens.cy = 470.0f;
  lens.distortion = PhLensDistortion::BrownConrady;
  lens.coeffs = {-0.15f, 0.03f};
  // The picture is half the size the lens was measured on.
  const PhCameraIntrinsics half = lens.resized(640, 480);

  const float size = 0.08f;
  // As a node held by the camera: right, up and away; turned about each axis.
  const PhVector3f position(0.06f, 0.04f, 0.5f);
  for (const PhVector3f &rotation :
       {PhVector3f(0, 0, 0), PhVector3f(35, 0, 0), PhVector3f(0, -40, 0),
        PhVector3f(20, 30, 70)}) {
    const PhQuaternionf turn =
        PhQuaternionf::fromEulerYXZ(PhVector3f(rotation * kRadians));
    std::array<cv::Point2f, 4> corners;
    const float h = size / 2;
    // From the printed top left on: x right and y up, as a node has them.
    const PhVector3f printed[] = {
        {-h, h, 0}, {h, h, 0}, {h, -h, 0}, {-h, -h, 0}};
    for (size_t i = 0; i < 4; ++i) {
      const PhVector3f p = PhVector3f(turn * printed[i] + position);
      const PhVector2f pixel = half.project(PhVector3f(p.x(), -p.y(), p.z()));
      corners[i] = cv::Point2f(pixel.x(), pixel.y());
    }
    cv::Mat scene = greyRoom();
    putMarker(scene, PhCvMarkerSet::AprilTag36h11, 12, corners);
    auto frame = std::make_shared<PhCameraFrame>();
    frame->image = taken(scene);
    frame->intrinsics = lens;

    PhCvMarkersNode node;
    node.setMarkerSet(PhCvMarkerSet::AprilTag36h11);
    node.setMarkerSize(size);
    node.findInput("camera")->setValue(PhVariant(frame));
    work(node);
    ASSERT_TRUE(out(node, "found").toBool());
    const auto at = out(node, "position").getAs<PhVector3f>();
    const auto turned = out(node, "rotation").getAs<PhVector3f>();
    ASSERT_TRUE(at && turned);
    EXPECT_LT((*at - position).norm(), 0.01f) << rotation.y();
    const PhQuaternionf found =
        PhQuaternionf::fromEulerYXZ(PhVector3f(*turned * kRadians));
    const float off =
        found.toEigen().angularDistance(turn.toEigen()) / kRadians;
    // Seen straight on, how far it is tilted is the least certain.
    EXPECT_LT(off, rotation.norm() == 0.0f ? 8.0f : 4.0f)
        << rotation.x() << " " << rotation.y() << " " << rotation.z();
    const auto poses = out(node, "poses").getAs<PhTensor>();
    ASSERT_TRUE(poses);
    EXPECT_EQ(poses->dim(0), 1);
    EXPECT_EQ(poses->dim(1), 6);
    EXPECT_FLOAT_EQ(poses->floatData()[2], at->z());
  }
}

// ── Codes ─────────────────────────────────────────────────────────────────

TEST(PhCvCodes, QrCodesAreReadHoweverTheyAreTurned) {
  const std::string address = "https://example.com/x";
  const std::string greeting = "こんにちは、世界";
  for (const float turn : {0.0f, 25.0f, 90.0f, 180.0f, 260.0f}) {
    cv::Mat scene = greyRoom();
    const auto a = square({170, 240}, 190.0f, turn);
    putQr(scene, address, a);
    putQr(scene, greeting, square({470, 240}, 170.0f, -turn));
    const auto found = phCvFindCodes(*taken(scene), {});
    ASSERT_EQ(found.size(), 2u) << turn;
    EXPECT_EQ(found[0].text, address);
    EXPECT_EQ(found[1].text, greeting);
    EXPECT_EQ(found[0].kind, "QR");
    EXPECT_LT(worstCorner(found[0].quad, a), 4.0f) << turn;
    EXPECT_TRUE(phCvFindCodes(*taken(scene), {.qrCodes = false}).empty());
  }
}

TEST(PhCvCodes, SmallQrCodesAreReadEnlargedAndOnce) {
  int plain = 0, enlarged = 0;
  for (int i = 0; i < 6; ++i) {
    cv::Mat scene = greyRoom();
    // 2.6 pixels a square.
    const auto at = square({320, 240}, 65.0f, 15.0f * static_cast<float>(i));
    putQr(scene, "https://example.com/x", at);
    const auto picture = taken(scene);
    plain += static_cast<int>(phCvFindCodes(*picture, {}).size());
    const auto found = phCvFindCodes(*picture, {.enlarge = 2});
    ASSERT_LE(found.size(), 1u);
    if (!found.empty()) {
      ++enlarged;
      EXPECT_LT(worstCorner(found[0].quad, at), 3.0f);
    }
  }
  EXPECT_GT(enlarged, plain);
}

TEST(PhCvCodes, WhatIsMadeIsReadAtEverySize) {
  // Up to the 101 squares OpenCV writes wrongly, and past them.
  for (const PhCvQrCorrection correction :
       {PhCvQrCorrection::Low, PhCvQrCorrection::High})
    for (const int length : {1, 30, 120, 400, 900}) {
      std::string text;
      for (int i = 0; i < length; ++i)
        text += static_cast<char>('a' + i * 7 % 26);
      const auto image = phCvQrImage(text, correction, 5, 4);
      ASSERT_TRUE(image) << length;
      EXPECT_NE((image->width() / 5 - 8 - 17) / 4, 21);
      const auto found = phCvFindCodes(*image, {.barcodes = false});
      ASSERT_EQ(found.size(), 1u) << length << " " << int(correction);
      EXPECT_EQ(found[0].text, text);
    }
  EXPECT_FALSE(phCvQrImage("", PhCvQrCorrection::Low, 5, 4));
  EXPECT_FALSE(
      phCvQrImage(std::string(4000, 'a'), PhCvQrCorrection::Low, 5, 4));
}

TEST(PhCvCodes, AnOlderCodeInShiftJisIsReadAsText) {
  cv::QRCodeEncoder::Params parameters;
  parameters.mode = cv::QRCodeEncoder::MODE_KANJI;
  cv::Mat code;
  cv::QRCodeEncoder::create(parameters)
      ->encode("\x82\xb1\x82\xf1\x82\xc9\x82\xbf\x82\xcd", code);
  cv::copyMakeBorder(code, code, 4, 4, 4, 4, cv::BORDER_CONSTANT, 255);
  cv::resize(code, code, cv::Size(), 6, 6, cv::INTER_NEAREST);
  const auto found = phCvFindCodes(*PhCv::toImage(code), {});
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found[0].text, "こんにちは");
}

TEST(PhCvCodes, ABarcodeIsRead) {
  cv::Mat scene = greyRoom();
  putEan13(scene, "4901234567894", {180, 180}, 3, 110);
  const auto found = phCvFindCodes(*taken(scene), {});
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found[0].text, "4901234567894");
  EXPECT_EQ(found[0].kind, "EAN_13");
  // From its top left on, clockwise.
  const auto &corners = found[0].quad.corners;
  EXPECT_LT(corners[0].x(), corners[1].x());
  EXPECT_LT(corners[1].y(), corners[2].y());
  EXPECT_GT(corners[2].x(), corners[3].x());
  EXPECT_NEAR(found[0].quad.turn(), 0.0f, 3.0f);
  EXPECT_TRUE(phCvFindCodes(*taken(scene), {.barcodes = false}).empty());
}

TEST(PhCvCodes, NothingIsReadInNothing) {
  EXPECT_TRUE(phCvFindCodes(*taken(greyRoom()), {.enlarge = 2}).empty());
  EXPECT_TRUE(phCvFindCodes(PhImage(1, 1, PhPixelFormat::R8), {}).empty());
  EXPECT_TRUE(phCvFindCodes(PhImage(), {}).empty());
}

TEST(PhCvCodesNode, SaysACodeOnceUntilItHasGone) {
  cv::Mat scene = greyRoom();
  putQr(scene, "first", square({180, 240}, 200.0f, 0.0f));
  putQr(scene, "second", square({470, 240}, 150.0f, 0.0f));
  const auto shown = taken(scene);
  const auto empty = taken(greyRoom());

  PhCvCodesNode node;
  node.setLostTime(0.0f);
  node.findInput("image")->setValue(PhVariant(shown));
  work(node);
  EXPECT_EQ(out(node, "text").toString(), "first");
  EXPECT_DOUBLE_EQ(out(node, "count").toDouble(), 2.0);
  const PhValueList texts = phItemsOf(out(node, "texts"));
  ASSERT_EQ(texts.size(), 2u);
  EXPECT_EQ(texts[1].toString(), "second");
  EXPECT_EQ(phItemsOf(out(node, "kinds"))[0].toString(), "QR");
  EXPECT_EQ(out(node, "outlines").getAs<PhTensor>()->dim(0), 8);
  EXPECT_EQ(out(node, "outlineCodes").getAs<PhTensor>()->dim(0), 8);
  node.process();
  EXPECT_EQ(pulses(node, "appeared"), 2u);
  EXPECT_EQ(out(node, "code").toString(), "second");

  // Another picture of the same: no news.
  node.findInput("image")->setValue(PhVariant(taken(scene)));
  work(node);
  EXPECT_EQ(pulses(node, "appeared"), 2u);
  node.findInput("image")->setValue(PhVariant(empty));
  work(node);
  node.process();
  EXPECT_EQ(pulses(node, "disappeared"), 2u);
  EXPECT_EQ(out(node, "text").toString(), "");
  EXPECT_TRUE(phItemsOf(out(node, "texts")).empty());
  EXPECT_FALSE(node.needsGraphTick());
  node.findInput("image")->setValue(PhVariant(shown));
  work(node);
  node.process();
  EXPECT_EQ(pulses(node, "appeared"), 4u);
}

// ── Making them ───────────────────────────────────────────────────────────

TEST(PhCvMakeMarkerNode, MakesTheOneWiredOrItsOwn) {
  PhCvMakeMarkerNode node;
  node.setMarker(6);
  node.process();
  auto image = out(node, "image").getAs<PhImage>();
  ASSERT_TRUE(image);
  EXPECT_EQ(image->width(), 8 * 32); // 4 squares, the frame and the margin
  const auto idIn = [](const PhImage &picture) {
    const auto found =
        phCvFindMarkers(picture, PhCvMarkerSet::Aruco4x4_50, false);
    return found.size() == 1 ? found[0].id : -1;
  };
  EXPECT_EQ(idIn(*image), 6);
  node.findInput("marker")->setValue(17.0);
  node.process();
  EXPECT_EQ(idIn(*out(node, "image").getAs<PhImage>()), 17);
  for (const double wrong : {50.0, -1.0, 1e12, std::nan("")}) {
    node.findInput("marker")->setValue(wrong);
    node.process();
    EXPECT_FALSE(out(node, "image").getAs<PhImage>()) << wrong;
    EXPECT_EQ(out(node, "error").toString(),
              "This set has the markers 0 to 49.");
  }
}

TEST(PhCvMakeQrCodeNode, MakesTheTextWiredOrItsOwn) {
  PhCvMakeQrCodeNode node;
  node.process();
  EXPECT_FALSE(out(node, "image").getAs<PhImage>());
  EXPECT_EQ(out(node, "error").toString(), "");
  const auto textIn = [&] {
    const auto image = out(node, "image").getAs<PhImage>();
    const auto found = image ? phCvFindCodes(*image, {})
                             : decltype(phCvFindCodes(*image, {})){};
    return found.size() == 1 ? found[0].text : std::string();
  };
  node.setText("https://example.com/");
  node.process();
  EXPECT_EQ(textIn(), "https://example.com/");
  node.findInput("text")->setValue(std::string("入場券 42"));
  node.process();
  EXPECT_EQ(textIn(), "入場券 42");
  node.findInput("text")->setValue(std::string(4000, 'a'));
  node.process();
  EXPECT_FALSE(out(node, "image").getAs<PhImage>());
  EXPECT_NE(out(node, "error").toString(), "");
}
