#include <calibration/PhCalibration.hpp>
#include <calibration/PhCalibrationSolve.hpp>
#include <command/PhReflectedCommand.hpp>
#include <command/calibration/PhPlaceFromPointsCommand.hpp>
#include <core/PhImage.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/calibration/PhHandEyeCalibratorResource.hpp>
#include <resource/calibration/PhLidarCameraCalibratorResource.hpp>
#include <resource/calibration/PhPointAlignResource.hpp>
#include <resource/calibration/PhProjectorCalibratorResource.hpp>
#include <resource/calibration/PhTestPatternResource.hpp>
#include <resource/procedure/PhProcedureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <vector>

#include <Eigen/Dense>
#include <gtest/gtest.h>

// Relating one thing to another, against answers known beforehand.
namespace {

PhMatrix4f poseOf(float rx, float ry, float rz, float x, float y, float z) {
  Eigen::Matrix3f R = (Eigen::AngleAxisf(rz, Eigen::Vector3f::UnitZ()) *
                       Eigen::AngleAxisf(ry, Eigen::Vector3f::UnitY()) *
                       Eigen::AngleAxisf(rx, Eigen::Vector3f::UnitX()))
                          .toRotationMatrix();
  PhMatrix4f pose = PhMatrix4f::Identity();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      pose(r, c) = R(r, c);
  pose(0, 3) = x;
  pose(1, 3) = y;
  pose(2, 3) = z;
  return pose;
}

PhVector3f apply(const PhMatrix4f &m, const PhVector3f &p) {
  const Eigen::Vector4f out =
      m.toEigen() * Eigen::Vector4f(p.x(), p.y(), p.z(), 1.0f);
  return PhVector3f(out.x(), out.y(), out.z());
}

float poseDistance(const PhMatrix4f &a, const PhMatrix4f &b) {
  return (a.toEigen() - b.toEigen()).cwiseAbs().maxCoeff();
}

// A projector aimed up from its stand, its lens shifted well off the middle.
PhCameraIntrinsics projectorLens() {
  PhCameraIntrinsics k;
  k.width = 1920;
  k.height = 1080;
  k.fx = 2100.0f;
  k.fy = 2100.0f;
  k.cx = 959.5f;
  k.cy = 1250.0f; // the throw is above the axis: a lens shift of more than 1
  return k;
}

std::vector<PhVector3f> scatteredPoints() {
  return {{-1.5f, 0.2f, 4.0f},  {1.4f, -0.8f, 3.2f}, {0.2f, 1.1f, 5.0f},
          {-0.9f, -1.0f, 6.0f}, {1.1f, 0.9f, 4.5f},  {-1.2f, 1.3f, 3.5f},
          {0.5f, -1.2f, 4.2f},  {-0.3f, 0.1f, 7.0f}, {1.6f, 0.3f, 5.5f}};
}

} // namespace

TEST(PhSolveRigid, LaysOneSetOfPointsOnAnother) {
  const PhMatrix4f truth = poseOf(0.4f, -0.7f, 1.1f, 2.0f, -1.0f, 0.5f);
  std::vector<PhVector3f> from = scatteredPoints(), to;
  for (const PhVector3f &p : from)
    to.push_back(apply(truth, p));
  const PhRigidSolution solved = phSolveRigid(from, to);
  ASSERT_TRUE(solved.solved) << solved.error;
  EXPECT_LT(poseDistance(solved.toFromFrom, truth), 1e-4f);
  EXPECT_LT(solved.rms, 1e-4);
}

TEST(PhSolveRigid, FlatPointsAreNotMirrored) {
  const PhMatrix4f truth = poseOf(0.2f, 0.3f, 0.1f, 0.0f, 0.0f, 1.0f);
  const std::vector<PhVector3f> from = {
      {0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}};
  std::vector<PhVector3f> to;
  for (const PhVector3f &p : from)
    to.push_back(apply(truth, p));
  const PhRigidSolution solved = phSolveRigid(from, to);
  ASSERT_TRUE(solved.solved);
  EXPECT_LT(poseDistance(solved.toFromFrom, truth), 1e-4f);
  const Eigen::Matrix3f turn = solved.toFromFrom.toEigen().block<3, 3>(0, 0);
  EXPECT_GT(turn.determinant(), 0.0f);
}

TEST(PhSolveRigid, SaysWhatItCannotDo) {
  EXPECT_FALSE(
      phSolveRigid({{0, 0, 0}, {1, 0, 0}}, {{0, 0, 0}, {1, 0, 0}}).solved);
  const std::vector<PhVector3f> line = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}};
  EXPECT_FALSE(phSolveRigid(line, line).solved);
}

TEST(PhSolveProjection, FindsALensAndWhereItIs) {
  const PhCameraIntrinsics truth = projectorLens();
  const PhMatrix4f pose = poseOf(0.1f, -0.2f, 0.05f, 0.3f, -0.1f, 0.5f);
  std::vector<PhVector3f> objects = scatteredPoints();
  std::vector<PhVector2f> pixels;
  for (const PhVector3f &p : objects)
    pixels.push_back(truth.project(apply(pose, p)));
  const PhProjectionSolution solved =
      phSolveProjection(objects, pixels, truth.width, truth.height);
  ASSERT_TRUE(solved.solved) << solved.error;
  EXPECT_NEAR(solved.intrinsics.fx, truth.fx, 1.0f);
  EXPECT_NEAR(solved.intrinsics.fy, truth.fy, 1.0f);
  EXPECT_NEAR(solved.intrinsics.cx, truth.cx, 1.0f);
  EXPECT_NEAR(solved.intrinsics.cy, truth.cy, 1.0f) << "the lens shift";
  EXPECT_LT(poseDistance(solved.opticalFromObject, pose), 2e-3f);
  EXPECT_LT(solved.rms, 0.01);
}

// A person marking pixels by eye.
TEST(PhSolveProjection, StaysCloseWithMarksOffByAPixel) {
  const PhCameraIntrinsics truth = projectorLens();
  const PhMatrix4f pose = poseOf(0.1f, -0.2f, 0.05f, 0.3f, -0.1f, 0.5f);
  std::mt19937 random(3);
  std::uniform_real_distribution<float> off(-1.0f, 1.0f);
  std::vector<PhVector3f> objects = scatteredPoints();
  std::vector<PhVector2f> pixels;
  for (const PhVector3f &p : objects) {
    const PhVector2f pixel = truth.project(apply(pose, p));
    pixels.emplace_back(pixel.x() + off(random), pixel.y() + off(random));
  }
  const PhProjectionSolution solved =
      phSolveProjection(objects, pixels, truth.width, truth.height);
  ASSERT_TRUE(solved.solved);
  // What counts is where it puts things.
  for (const PhVector3f &p : objects) {
    const PhVector2f wanted = truth.project(apply(pose, p));
    const PhVector2f got =
        solved.intrinsics.project(apply(solved.opticalFromObject, p));
    EXPECT_LT(std::hypot(got.x() - wanted.x(), got.y() - wanted.y()), 2.0f);
  }
  EXPECT_LT(solved.rms, 1.5);
}

TEST(PhSolveProjection, PointsOnOnePlaneSayNothingOfTheLens) {
  const PhCameraIntrinsics truth = projectorLens();
  const PhMatrix4f pose = poseOf(0.1f, 0.2f, 0.0f, 0.0f, 0.0f, 0.5f);
  std::vector<PhVector3f> objects;
  std::vector<PhVector2f> pixels;
  for (float x = -1.0f; x <= 1.0f; x += 0.5f)
    for (float y = -1.0f; y <= 1.0f; y += 1.0f) {
      objects.emplace_back(x, y, 4.0f);
      pixels.push_back(truth.project(apply(pose, objects.back())));
    }
  const PhProjectionSolution solved =
      phSolveProjection(objects, pixels, truth.width, truth.height);
  EXPECT_FALSE(solved.solved);
  EXPECT_NE(solved.error.find("one plane"), std::string::npos) << solved.error;
}

namespace {

// A carrier on the move, a camera bolted to it, a board that stays put.
struct HandEyeRig {
  PhMatrix4f toolFromOptical = poseOf(0.3f, -0.2f, 0.6f, 0.05f, 0.12f, -0.03f);
  PhMatrix4f baseFromBoard = poseOf(-0.5f, 0.1f, 0.2f, 1.0f, 0.3f, 2.0f);
  std::vector<PhMatrix4f> tool, camera;

  void view(const PhMatrix4f &baseFromTool, float noise = 0.0f,
            std::mt19937 *random = nullptr) {
    PhMatrix4f seen(toolFromOptical.inverse() * baseFromTool.inverse() *
                    baseFromBoard);
    if (random) {
      std::uniform_real_distribution<float> off(-noise, noise);
      seen = PhMatrix4f(poseOf(off(*random), off(*random), off(*random),
                               off(*random), off(*random), off(*random))
                            .toEigen() *
                        seen.toEigen());
    }
    tool.push_back(baseFromTool);
    camera.push_back(seen);
  }
};

} // namespace

TEST(PhSolveHandEye, FindsWhatTheCameraIsBoltedTo) {
  HandEyeRig rig;
  rig.view(poseOf(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f));
  rig.view(poseOf(0.4f, 0.1f, -0.2f, 0.2f, 0.0f, 0.1f));
  rig.view(poseOf(-0.3f, 0.5f, 0.1f, -0.2f, 0.1f, 0.0f));
  rig.view(poseOf(0.1f, -0.4f, 0.4f, 0.1f, -0.2f, 0.2f));
  rig.view(poseOf(0.5f, 0.3f, 0.3f, 0.0f, 0.2f, -0.1f));
  const PhHandEyeSolution solved = phSolveHandEye(rig.tool, rig.camera);
  ASSERT_TRUE(solved.solved) << solved.error;
  EXPECT_LT(poseDistance(solved.toolFromOptical, rig.toolFromOptical), 2e-3f);
  EXPECT_LT(poseDistance(solved.baseFromObject, rig.baseFromBoard), 2e-3f);
  EXPECT_LT(solved.positionRms, 1e-3);
}

TEST(PhSolveHandEye, StaysCloseWithNoise) {
  HandEyeRig rig;
  std::mt19937 random(9);
  std::uniform_real_distribution<float> turn(-0.6f, 0.6f);
  std::uniform_real_distribution<float> move(-0.4f, 0.4f);
  for (int i = 0; i < 20; ++i)
    rig.view(poseOf(turn(random), turn(random), turn(random), move(random),
                    move(random), move(random)),
             0.002f, &random);
  const PhHandEyeSolution solved = phSolveHandEye(rig.tool, rig.camera);
  ASSERT_TRUE(solved.solved);
  EXPECT_LT(poseDistance(solved.toolFromOptical, rig.toolFromOptical), 0.02f);
  EXPECT_GT(solved.positionRms, 0.0);
}

// Pan alone says nothing along the pan axis: a head on a pedestal that only
// pans is not enough, and it has to say so rather than answer.
TEST(PhSolveHandEye, ACarrierThatOnlyPansIsNotEnough) {
  HandEyeRig rig;
  for (const float pan : {0.0f, 0.3f, 0.6f, 0.9f, 1.2f})
    rig.view(poseOf(0.0f, pan, 0.0f, 0.0f, 0.0f, 0.0f));
  const PhHandEyeSolution solved = phSolveHandEye(rig.tool, rig.camera);
  EXPECT_FALSE(solved.solved);
  EXPECT_NE(solved.error.find("two different axes"), std::string::npos);
}

TEST(PhFitPlane, FindsTheBoardInACloudWithAFloorOfNoise) {
  std::mt19937 random(1);
  std::uniform_real_distribution<float> along(-0.4f, 0.4f);
  std::uniform_real_distribution<float> depth(-0.002f, 0.002f);
  std::uniform_real_distribution<float> scatter(-3.0f, 3.0f);
  const PhMatrix4f pose = poseOf(0.5f, -0.3f, 0.1f, 0.2f, 0.1f, 2.5f);
  std::vector<PhVector3f> cloud;
  for (int i = 0; i < 500; ++i)
    cloud.push_back(
        apply(pose, PhVector3f(along(random), along(random), depth(random))));
  for (int i = 0; i < 150; ++i)
    cloud.emplace_back(scatter(random), scatter(random), scatter(random));
  const PhPlaneFit fit = phFitPlane(cloud, 0.01f);
  ASSERT_TRUE(fit.found);
  EXPECT_GE(fit.inliers, 490u);
  EXPECT_LT(fit.rms, 0.004);
  const PhPlane wanted = phBoardPlane(pose);
  EXPECT_LT((fit.plane.normal.toEigen() - wanted.normal.toEigen()).norm(),
            5e-3f);
  EXPECT_NEAR(fit.plane.distance, wanted.distance, 2e-3f);
}

namespace {

// One board at several attitudes, as a camera has it and as a scanner elsewhere
// has it.
void planesOf(const PhMatrix4f &cameraFromScanner, std::vector<PhPlane> &camera,
              std::vector<PhPlane> &scanner, float noise = 0.0f) {
  std::mt19937 random(4);
  std::uniform_real_distribution<float> off(-noise, noise);
  const PhMatrix4f scannerFromCamera(cameraFromScanner.inverse());
  for (const PhMatrix4f &board :
       {poseOf(0.5f, 0.1f, 0.0f, 0.0f, 0.1f, 2.0f),
        poseOf(-0.4f, 0.5f, 0.2f, -0.3f, 0.0f, 2.5f),
        poseOf(0.1f, -0.6f, -0.1f, 0.4f, -0.2f, 3.0f),
        poseOf(0.6f, 0.4f, 0.3f, 0.2f, 0.3f, 1.8f),
        poseOf(-0.5f, -0.4f, 0.0f, -0.1f, -0.3f, 2.2f),
        poseOf(0.0f, 0.7f, 0.1f, 0.3f, 0.2f, 2.8f)}) {
    PhPlane inCamera = phBoardPlane(board);
    camera.push_back(inCamera);
    PhPlane inScanner =
        phBoardPlane(PhMatrix4f(scannerFromCamera.toEigen() * board.toEigen()));
    if (noise > 0.0f) {
      inScanner.normal =
          PhVector3f((inScanner.normal.toEigen() +
                      Eigen::Vector3f(off(random), off(random), off(random)))
                         .normalized());
      inScanner.distance += off(random);
    }
    scanner.push_back(inScanner);
  }
}

} // namespace

TEST(PhSolveFromPlanes, FindsAScannerFromTheFaceOfABoard) {
  const PhMatrix4f truth = poseOf(0.2f, -0.4f, 1.2f, 0.15f, -0.08f, 0.04f);
  std::vector<PhPlane> camera, scanner;
  planesOf(truth, camera, scanner);
  const PhRigidSolution solved = phSolveFromPlanes(camera, scanner);
  ASSERT_TRUE(solved.solved) << solved.error;
  EXPECT_LT(poseDistance(solved.toFromFrom, truth), 2e-3f);
  EXPECT_LT(solved.rms, 1e-3);
}

TEST(PhSolveFromPlanes, StaysCloseWithNoise) {
  const PhMatrix4f truth = poseOf(0.2f, -0.4f, 1.2f, 0.15f, -0.08f, 0.04f);
  std::vector<PhPlane> camera, scanner;
  planesOf(truth, camera, scanner, 0.003f);
  const PhRigidSolution solved = phSolveFromPlanes(camera, scanner);
  ASSERT_TRUE(solved.solved);
  EXPECT_LT(poseDistance(solved.toFromFrom, truth), 0.04f);
}

// What a spinning scanner really returns off a small board: a few lines, each
// point centimetres out. The result's own number barely shows it, so what to do
// about it is written down: this is how many views it takes.
TEST(PhSolveFromPlanes, ASparseScannerAsksForMoreViews) {
  const PhMatrix4f truth = poseOf(0.03f, -0.05f, 0.02f, 0.02f, 0.15f, -0.04f);
  const PhMatrix4f cameraFromScanner(truth.inverse());
  const auto worstError = [&](int views, unsigned seed) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> noise(-0.02f, 0.02f);
    std::uniform_real_distribution<float> tilt(-0.6f, 0.6f);
    std::uniform_real_distribution<float> place(-0.1f, 0.1f);
    std::uniform_real_distribution<float> depth(0.7f, 1.1f);
    std::vector<PhPlane> camera, scanner;
    for (int view = 0; view < views; ++view) {
      const PhMatrix4f board =
          poseOf(tilt(random), tilt(random), 0.0f, place(random), place(random),
                 depth(random));
      const PhMatrix4f scannerFromBoard(truth.toEigen() * board.toEigen());
      std::vector<PhVector3f> points;
      for (float y = -0.1f; y <= 0.1f; y += 0.05f)
        for (float x = -0.19f; x <= 0.19f; x += 0.01f)
          points.push_back(
              apply(scannerFromBoard, PhVector3f(x, y, noise(random))));
      const PhPlaneFit fit = phFitPlane(points, 0.03f);
      if (!fit.found)
        continue;
      camera.push_back(phBoardPlane(board));
      scanner.push_back(fit.plane);
    }
    const PhRigidSolution solved = phSolveFromPlanes(camera, scanner);
    EXPECT_TRUE(solved.solved) << solved.error;
    float worst = 0.0f;
    for (const PhVector3f &point :
         {PhVector3f(1.5f, 0.2f, -0.3f), PhVector3f(0.5f, -0.4f, 2.5f),
          PhVector3f(-0.5f, 0.1f, 1.5f)})
      worst = std::max(worst, (apply(solved.toFromFrom, point) -
                               apply(cameraFromScanner, point))
                                  .norm());
    return worst;
  };
  float few = 0.0f, many = 0.0f;
  constexpr int kSeeds = 8;
  for (unsigned seed = 0; seed < kSeeds; ++seed) {
    few += worstError(7, seed + 1) / kSeeds;
    many += worstError(40, seed + 101) / kSeeds;
  }
  RecordProperty("worst_mm_7_views", static_cast<int>(few * 1000.0f));
  RecordProperty("worst_mm_40_views", static_cast<int>(many * 1000.0f));
  std::cout << "worst of three points: " << few * 1000.0f
            << " mm from 7 views, " << many * 1000.0f << " mm from 40\n";
  EXPECT_LT(many, few * 0.75f);
  EXPECT_LT(many, 0.012f);
}

TEST(PhSolveFromPlanes, ABoardThatOnlySwingsOneWayIsNotEnough) {
  std::vector<PhPlane> camera, scanner;
  for (const float swing : {0.0f, 0.2f, 0.4f, 0.6f}) {
    const PhPlane plane = phBoardPlane(poseOf(0.0f, swing, 0.0f, 0, 0, 2.0f));
    camera.push_back(plane);
    scanner.push_back(plane);
  }
  const PhRigidSolution solved = phSolveFromPlanes(camera, scanner);
  EXPECT_FALSE(solved.solved);
  EXPECT_NE(solved.error.find("three different ways"), std::string::npos);
}

TEST(PhPixelOnPlane, ARayLandsWhereThePointWas) {
  const PhCameraIntrinsics k = PhCameraIntrinsics::fromFovY(1280, 720, 1.0f);
  const PhMatrix4f pose = poseOf(0.4f, 0.3f, 0.1f, 0.1f, -0.2f, 3.0f);
  const PhVector3f onPlane(0.3f, -0.2f, 0.0f);
  const PhVector2f pixel = k.project(apply(pose, onPlane));
  PhVector3f found;
  ASSERT_TRUE(phPixelOnPlane(k, pose, pixel.x(), pixel.y(), found));
  EXPECT_NEAR(found.x(), onPlane.x(), 1e-3f);
  EXPECT_NEAR(found.y(), onPlane.y(), 1e-3f);
  EXPECT_FLOAT_EQ(found.z(), 0.0f);
}

// ── Point Align ─────────────────────────────────────────────────────────────

// A projector placed from marks on nodes in a scene: what counts is that the
// matrix the scene draws through lands each place on the pixel it was marked
// at.
TEST(PhPointAlign, APlacedProjectorThrowsEachPlaceOntoItsPixel) {
  const PhCameraIntrinsics truth = projectorLens();
  const PhMatrix4f optical = poseOf(0.1f, -0.2f, 0.05f, 0.3f, -0.1f, 0.5f);

  PhNode3d world{"World"};
  std::vector<PhNode3d *> marks;
  auto align = std::make_shared<PhPointAlignResource>();
  align->setWidth(truth.width);
  align->setHeight(truth.height);
  align->setSolveLens(true);
  std::vector<PhVector3f> places = scatteredPoints();
  for (const PhVector3f &place : places) {
    PhNode3d *mark = world.createChild("Mark");
    mark->transform().setPosition(place);
    marks.push_back(mark);
    const PhVector2f pixel = truth.project(
        apply(optical, PhVector3f(place.x(), -place.y(), place.z())));
    align->setCursor(pixel);
    align->setCursorAnchor(mark->getId());
    align->addPoint();
  }

  PhNode3d *rig = world.createChild("Rig");
  rig->transform().setPosition(
      PhVector3f(1.0f, 2.0f, 0.0f)); // not at the origin
  PhNode3d *node = rig->createChild("Projector");
  auto component = std::make_shared<PhProjectorComponent3d>();
  PhProjectorComponent3d *projector = component.get();
  node->addComponent(component);
  world.sceneLoad();

  const PhVector3f before = node->transform().position();
  const PhVector2f shiftBefore = projector->getLensShift();
  PhPlaceFromPointsCommand command(align.get(), projector);
  command.execute();
  EXPECT_NE(align->getStatus().message.find("Placed from 9 points"),
            std::string::npos)
      << align->getStatus().message;
  EXPECT_EQ(align->getAppliedTo(), projector->getId());

  const PhMatrix4f throwing = projector->getViewProjectionMatrix();
  for (size_t i = 0; i < places.size(); ++i) {
    const Eigen::Vector4f clip =
        throwing.toEigen() *
        Eigen::Vector4f(places[i].x(), places[i].y(), places[i].z(), 1.0f);
    const float u = (clip.x() / clip.w() * 0.5f + 0.5f) * truth.width - 0.5f;
    const float v = (0.5f - clip.y() / clip.w() * 0.5f) * truth.height - 0.5f;
    const PhVector2f wanted = align->getPoints()[i].pixel;
    EXPECT_NEAR(u, wanted.x(), 0.5f) << "point " << i;
    EXPECT_NEAR(v, wanted.y(), 0.5f) << "point " << i;
  }

  command.undo();
  EXPECT_EQ(node->transform().position(), before);
  EXPECT_EQ(projector->getLensShift(), shiftBefore);
  command.execute();
  EXPECT_NE(node->transform().position(), before);
  world.sceneUnload();
}

TEST(PhPointAlign, TooFewPointsSayWhyAndMoveNothing) {
  PhNode3d world{"World"};
  PhNode3d *node = world.createChild("Projector");
  auto component = std::make_shared<PhProjectorComponent3d>();
  node->addComponent(component);
  auto align = std::make_shared<PhPointAlignResource>();
  align->setSolveLens(true);
  align->addPoint();
  const PhVector3f before = node->transform().position();
  PhPlaceFromPointsCommand command(align.get(), component.get());
  command.execute();
  EXPECT_EQ(node->transform().position(), before);
  EXPECT_NE(align->getStatus().message.find("Not placed"), std::string::npos);
}

// The crosshair is drawn by the Test Pattern the tool shows it on, which it
// sets to Crosshair; the pixels are of the pattern's area.
TEST(PhPointAlign, ThePatternShowsACrosshairOnTheCursor) {
  auto pattern = std::make_shared<PhTestPatternResource>();
  pattern->setWidth(64);
  pattern->setHeight(36);
  PhPointAlignResource align;
  align.setPattern(PhRef<PhTestPatternResource>(pattern));
  EXPECT_EQ(pattern->getPattern(), PhTestPatternKind::Crosshair);
  EXPECT_EQ(align.getPictureSize(), PhVector2i(64, 36));
  align.setCursor(PhVector2f(20.0f, 10.0f));
  const auto image = pattern->acquireImage();
  ASSERT_NE(image, nullptr);
  ASSERT_EQ(image->width(), 64);
  const auto at = [&](int x, int y) {
    return image->data()[(static_cast<size_t>(y) * 64 + x) * 4];
  };
  EXPECT_EQ(at(20, 30), 255);
  EXPECT_EQ(at(50, 10), 255);
  EXPECT_EQ(at(50, 30), 0);
  align.setCursor(PhVector2f(40.0f, 10.0f));
  const auto moved = pattern->acquireImage();
  EXPECT_EQ(moved->data()[(static_cast<size_t>(30) * 64 + 40) * 4], 255);
  EXPECT_EQ(moved->data()[(static_cast<size_t>(30) * 64 + 20) * 4], 0);
}

// What was captured is the work of an afternoon in front of a rig: it comes
// back with the asset, nested views and all.
TEST(PhCalibrationAssets, WhatWasCapturedSurvivesTheAsset) {
  PhBoardView board;
  board.width = 1280;
  board.height = 720;
  board.ids = {3, 7};
  board.pixels = {10.5f, 20.25f, 30.0f, 40.0f};

  PhProjectorCalibratorResource projector;
  projector.setViews({{board, board}});
  PhProjectorCalibratorResource projectorBack;
  ASSERT_TRUE(PhReflectionArchive::load(
      &projectorBack, projectorBack.getTypeInfo(),
      PhReflectionArchive::save(&projector, projector.getTypeInfo())));
  ASSERT_EQ(projectorBack.getViews().size(), 1u);
  EXPECT_EQ(projectorBack.getViews()[0].projected.ids, board.ids);
  EXPECT_EQ(projectorBack.getViews()[0].printed.pixels, board.pixels);

  PhHandEyeCalibratorResource handEye;
  handEye.setViews(
      {{board, PhVector3f(1.0f, 2.0f, 3.0f), PhQuaternionf::Identity()}});
  PhHandEyeCalibratorResource handEyeBack;
  ASSERT_TRUE(PhReflectionArchive::load(
      &handEyeBack, handEyeBack.getTypeInfo(),
      PhReflectionArchive::save(&handEye, handEye.getTypeInfo())));
  ASSERT_EQ(handEyeBack.getViews().size(), 1u);
  EXPECT_EQ(handEyeBack.getViews()[0].board.ids, board.ids);
  EXPECT_EQ(handEyeBack.getViews()[0].position, PhVector3f(1.0f, 2.0f, 3.0f));

  PhLidarCameraCalibratorResource lidar;
  lidar.setViews({{board, PhVector3f(0.0f, 1.0f, 0.0f), 1.5f}});
  PhLidarCameraCalibratorResource lidarBack;
  ASSERT_TRUE(PhReflectionArchive::load(
      &lidarBack, lidarBack.getTypeInfo(),
      PhReflectionArchive::save(&lidar, lidar.getTypeInfo())));
  ASSERT_EQ(lidarBack.getViews().size(), 1u);
  EXPECT_EQ(lidarBack.getViews()[0].board.pixels, board.pixels);
  EXPECT_FLOAT_EQ(lidarBack.getViews()[0].distance, 1.5f);

  PhPointAlignResource align;
  align.setCursor(PhVector2f(5.0f, 6.0f));
  align.setCursorPosition(PhVector3f(1.0f, 0.0f, 2.0f));
  align.addPoint();
  PhPointAlignResource alignBack;
  ASSERT_TRUE(PhReflectionArchive::load(
      &alignBack, alignBack.getTypeInfo(),
      PhReflectionArchive::save(&align, align.getTypeInfo())));
  ASSERT_EQ(alignBack.getPoints().size(), 1u);
  EXPECT_EQ(alignBack.getPoints()[0].pixel, PhVector2f(5.0f, 6.0f));
}

// A card's commands are made by name: built by hand, a command can work while
// the menu that names it cannot.
TEST(PhCalibrationCommands, EveryCardCommandCanBeMadeByName) {
  PhNode3d node("Node");
  auto camera = std::make_shared<PhCameraComponent3d>();
  node.addComponent(camera);
  size_t commands = 0;
  for (PhTypeInfo *type : PhTypeRegistry::getAllTypes()) {
    if (!type->hasMetadata(PhMeta::ComponentCommands))
      continue;
    std::istringstream words(type->metaString(PhMeta::ComponentCommands));
    std::string name;
    while (words >> name) {
      std::string why;
      const PhArchive params = PhArchive::object(
          {{"kwargs", PhArchive::object({{"component", camera->getId()}})}});
      EXPECT_NE(phCreateCommand(name, params, &why), nullptr)
          << type->getName() << " names " << name << ": " << why;
      ++commands;
    }
  }
  EXPECT_GE(commands, 2u);
}

// Tools are sensor sources (they show what they see), but a property that reads
// a device's sensors does not offer them: only one that asks for a tool does.
TEST(PhCalibrationCommands, ToolsAreOfferedOnlyWhereAToolIsAsked) {
  auto type = [](const char *name) {
    PhTypeInfo *found = PhTypeRegistry::getTypeByName(name);
    EXPECT_NE(found, nullptr) << name;
    return found;
  };
  PhTypeInfo *lensCalibrator = type("LensCalibratorResource");
  EXPECT_FALSE(
      PhTypeChain::offeredFor(lensCalibrator, type("SensorSourceResource")));
  EXPECT_FALSE(PhTypeChain::offeredFor(lensCalibrator, type("Resource")));
  EXPECT_TRUE(
      PhTypeChain::offeredFor(lensCalibrator, type("ProcedureResource")));
  EXPECT_TRUE(PhTypeChain::offeredFor(lensCalibrator, lensCalibrator));
  EXPECT_TRUE(PhTypeChain::offeredFor(type("WebCameraResource"),
                                      type("SensorSourceResource")));
  EXPECT_TRUE(PhTypeChain::offeredFor(type("BodyTrackerResource"),
                                      type("SensorSourceResource")));
  EXPECT_FALSE(PhTypeChain::offeredFor(type("WebCameraResource"),
                                       type("ProcedureResource")));
}

// A tool's steps name commands made from {procedure, target}: each must exist
// and take them, and say what it applies to.
TEST(PhCalibrationCommands, EveryProcedureCommandCanBeMadeByName) {
  PhNode3d node("Node");
  auto camera = std::make_shared<PhCameraComponent3d>();
  node.addComponent(camera);
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("ProcedureResource");
  ASSERT_NE(base, nullptr);
  size_t tools = 0;
  size_t commands = 0;
  for (PhTypeInfo *type : PhTypeRegistry::getAllDerivedTypes(base)) {
    if (type->getConstructorCount() == 0)
      continue;
    PhVariant made = type->create();
    auto *tool = static_cast<PhProcedureResource *>(
        PhTypeChain::upcast(type, base, made.getObjectRef().get()));
    ASSERT_NE(tool, nullptr) << type->getName();
    ++tools;
    const auto steps = tool->getSteps();
    EXPECT_FALSE(steps.empty()) << type->getName() << " has no steps";
    for (const PhProcedureStep &step : steps) {
      EXPECT_EQ(step.commands.empty(), step.targetType.empty())
          << type->getName() << " / " << step.name;
      for (const std::string &command : step.commands) {
        std::string why;
        const PhArchive params = PhArchive::object(
            {{"args", PhArchive::array(
                          {PhArchive::object({{"$ref", tool->getId()}}),
                           PhArchive::object({{"$ref", camera->getId()}})})}});
        EXPECT_NE(phCreateCommand(command, params, &why), nullptr)
            << type->getName() << " names " << command << ": " << why;
        ++commands;
      }
    }
  }
  EXPECT_GE(tools, 11u);
  EXPECT_GE(commands, 13u);
}
