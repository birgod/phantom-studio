#include <calibration/PhLensTable.hpp>
#include <resource/calibration/PhLensResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

namespace {

PhLensPoint pointAt(float zoom, float focus, float fy, float k1 = 0.0f,
                    float nodal = 0.0f) {
  PhLensPoint point;
  point.zoom = zoom;
  point.focus = focus;
  point.fx = fy;
  point.fy = fy;
  point.cx = 959.5f;
  point.cy = 539.5f;
  point.coeffs = {k1};
  point.nodalOffset = nodal;
  return point;
}

// What k1 does at the top edge of the picture, as a share of the radius.
double edgeBending(const PhCameraIntrinsics &k) {
  const double r = 0.5 * k.height / k.fy;
  return k.coeffs[0] * r * r;
}

} // namespace

TEST(PhLensTable, WithNothingMeasuredThereIsNoLens) {
  PhLensTable table;
  EXPECT_FALSE(table.evaluate(0.5f, 0.5f, 0.5f).intrinsics.isValid());
}

TEST(PhLensTable, OnePointIsTheLensEverywhere) {
  PhLensTable table;
  table.setPoints({pointAt(0.3f, 0.2f, 1500.0f, -0.1f)});
  for (const float zoom : {0.0f, 0.3f, 1.0f}) {
    const PhCameraIntrinsics k = table.evaluate(zoom, 0.9f, 0.0f).intrinsics;
    EXPECT_NEAR(k.fy, 1500.0f, 1e-2f);
    EXPECT_NEAR(k.coeffs[0], -0.1f, 1e-5f);
  }
}

TEST(PhLensTable, ItGoesThroughEveryPoint) {
  PhLensTable table;
  table.setPoints({pointAt(0.0f, 0.0f, 900.0f, -0.2f, 0.01f),
                   pointAt(0.3f, 0.0f, 2000.0f, 0.1f, 0.05f),
                   pointAt(1.0f, 0.0f, 30000.0f, -1.7f, 0.2f)});
  const float expected[][3] = {
      {900.0f, -0.2f, 0.01f}, {2000.0f, 0.1f, 0.05f}, {30000.0f, -1.7f, 0.2f}};
  const float zooms[] = {0.0f, 0.3f, 1.0f};
  for (int i = 0; i < 3; ++i) {
    const PhLensState state = table.evaluate(zooms[i], 0.0f, 0.0f);
    EXPECT_NEAR(state.intrinsics.fy, expected[i][0], expected[i][0] * 1e-5f);
    EXPECT_NEAR(state.intrinsics.coeffs[0], expected[i][1], 1e-3f);
    EXPECT_NEAR(state.nodalOffset, expected[i][2], 1e-5f);
  }
}

// A ring turns a focal length by ratios: halfway between 1000 and 4000 is 2000.
TEST(PhLensTable, FocalLengthGoesByRatios) {
  PhLensTable table;
  table.setPoints({pointAt(0.0f, 0.0f, 1000.0f), pointAt(1.0f, 0.0f, 4000.0f)});
  EXPECT_NEAR(table.evaluate(0.5f, 0.0f, 0.0f).intrinsics.fy, 2000.0f, 1e-1f);
}

TEST(PhLensTable, BetweenPointsItDoesNotOvershoot) {
  PhLensTable table;
  // Flat, then a jump: a plain spline would dip below and swing above.
  table.setPoints({pointAt(0.0f, 0.0f, 1000.0f), pointAt(0.2f, 0.0f, 1000.0f),
                   pointAt(0.4f, 0.0f, 1010.0f), pointAt(0.5f, 0.0f, 8000.0f),
                   pointAt(1.0f, 0.0f, 8000.0f)});
  float last = 0.0f;
  for (int i = 0; i <= 200; ++i) {
    const float fy = table.evaluate(static_cast<float>(i) * 0.005f, 0.0f, 0.0f)
                         .intrinsics.fy;
    EXPECT_GE(fy, last - 1e-2f) << "at " << i;
    EXPECT_LE(fy, 8000.1f);
    EXPECT_GE(fy, 999.9f);
    last = fy;
  }
}

// The raw number means fifty squared times less at the long end, so going
// straight between raw numbers is not going straight between what the lens
// does.
TEST(PhLensTable, DistortionGoesBetweenWhatItDoesAtTheEdge) {
  PhLensTable table;
  table.setFrame(1920, 1080);
  const PhLensPoint wide = pointAt(0.0f, 0.0f, 1000.0f, -0.2f);
  const PhLensPoint tele = pointAt(1.0f, 0.0f, 16000.0f, -1.7f);
  table.setPoints({wide, tele});

  const double rWide = 540.0 / 1000.0;
  const double rTele = 540.0 / 16000.0;
  const double edgeWide = -0.2 * rWide * rWide;
  const double edgeTele = -1.7 * rTele * rTele;

  const PhCameraIntrinsics mid = table.evaluate(0.5f, 0.0f, 0.0f).intrinsics;
  EXPECT_NEAR(edgeBending(mid), 0.5 * (edgeWide + edgeTele), 1e-4);
  // Going straight between the raw numbers would have said k1 = -0.95, and that
  // bends the edge by little more than half of what it should.
  const double r = 0.5 * mid.height / mid.fy;
  EXPECT_LT(edgeBending(mid), -0.95 * r * r * 1.5);
}

TEST(PhLensTable, EveryCoefficientComesBackThroughItsScaling) {
  PhLensTable table;
  PhLensPoint point = pointAt(0.5f, 0.0f, 1200.0f);
  point.coeffs = {-0.3f, 0.1f, 0.002f, -0.001f, 0.04f, 0.2f, -0.05f, 0.01f};
  table.setPoints({point});
  const PhCameraIntrinsics k = table.evaluate(0.5f, 0.0f, 0.0f).intrinsics;
  for (size_t i = 0; i < point.coeffs.size(); ++i)
    EXPECT_NEAR(k.coeffs[i], point.coeffs[i], 1e-5f) << i;

  table.setDistortion(PhLensDistortion::KannalaBrandt4);
  point.coeffs = {0.03f, -0.01f, 0.004f, -0.001f};
  table.setPoints({point});
  const PhCameraIntrinsics fisheye =
      table.evaluate(0.5f, 0.0f, 0.0f).intrinsics;
  EXPECT_EQ(fisheye.distortion, PhLensDistortion::KannalaBrandt4);
  for (size_t i = 0; i < point.coeffs.size(); ++i)
    EXPECT_NEAR(fisheye.coeffs[i], point.coeffs[i], 1e-5f) << i;
}

// Focusing breathes: the same zoom has another field of view at another focus.
TEST(PhLensTable, FocusMovesBetweenItsCurves) {
  PhLensTable table;
  table.setPoints({pointAt(0.0f, 0.0f, 1000.0f), pointAt(1.0f, 0.0f, 4000.0f),
                   pointAt(0.0f, 1.0f, 1100.0f), pointAt(1.0f, 1.0f, 4400.0f)});
  EXPECT_NEAR(table.evaluate(0.0f, 0.0f, 0.0f).intrinsics.fy, 1000.0f, 1e-1f);
  EXPECT_NEAR(table.evaluate(0.0f, 1.0f, 0.0f).intrinsics.fy, 1100.0f, 1e-1f);
  EXPECT_NEAR(table.evaluate(1.0f, 1.0f, 0.0f).intrinsics.fy, 4400.0f, 1e-1f);
  EXPECT_NEAR(table.evaluate(0.0f, 0.5f, 0.0f).intrinsics.fy,
              std::sqrt(1000.0f * 1100.0f), 1e-1f);
  EXPECT_NEAR(table.evaluate(0.5f, 0.5f, 0.0f).intrinsics.fy,
              std::sqrt(2000.0f * 2200.0f), 1e-1f);
  // Curves need not share their zooms.
  table.addPoint(pointAt(0.5f, 1.0f, 2500.0f));
  EXPECT_NEAR(table.evaluate(0.5f, 1.0f, 0.0f).intrinsics.fy, 2500.0f, 1e-1f);
}

TEST(PhLensTable, BeyondTheEndsItHolds) {
  PhLensTable table;
  table.setPoints({pointAt(0.2f, 0.2f, 1000.0f), pointAt(0.8f, 0.2f, 4000.0f),
                   pointAt(0.2f, 0.8f, 1100.0f), pointAt(0.8f, 0.8f, 4400.0f)});
  EXPECT_NEAR(table.evaluate(0.0f, 0.0f, 0.0f).intrinsics.fy, 1000.0f, 1e-1f);
  EXPECT_NEAR(table.evaluate(1.0f, 1.0f, 0.0f).intrinsics.fy, 4400.0f, 1e-1f);
}

TEST(PhLensTable, APointAtTheSamePositionIsReplaced) {
  PhLensTable table;
  table.addPoint(pointAt(0.5f, 0.5f, 1000.0f));
  table.addPoint(pointAt(0.5f, 0.5f, 1234.0f));
  EXPECT_EQ(table.points().size(), 1u);
  EXPECT_NEAR(table.evaluate(0.5f, 0.5f, 0.0f).intrinsics.fy, 1234.0f, 1e-2f);
}

TEST(PhLensTable, TheRingsReadOffTheirCurves) {
  PhLensTable table;
  table.setPoints({pointAt(0.0f, 0.0f, 1000.0f)});
  table.setFocusDistances({{1.0f, 50.0f}, {0.0f, 0.5f}});
  table.setApertures({{0.0f, 22.0f}, {1.0f, 2.8f}});
  const PhLensState near = table.evaluate(0.0f, 0.0f, 1.0f);
  EXPECT_FLOAT_EQ(near.focusDistance, 0.5f);
  EXPECT_FLOAT_EQ(near.aperture, 2.8f);
  const PhLensState middle = table.evaluate(0.0f, 0.5f, 0.5f);
  EXPECT_GT(middle.focusDistance, 0.5f);
  EXPECT_LT(middle.focusDistance, 50.0f);
  EXPECT_GT(middle.aperture, 2.8f);
  EXPECT_LT(middle.aperture, 22.0f);
}

TEST(PhLensResource, AMeasurementJoinsItsFrameAndModel) {
  PhLensResource lens;
  EXPECT_NE(lens.getStatus().message.find("Nothing"), std::string::npos);

  PhCameraIntrinsics k = PhCameraIntrinsics::fromFovY(1280, 720, 0.6f);
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs[0] = -0.1f;
  const uint64_t before = lens.getVersion();
  ASSERT_TRUE(lens.addMeasurement(0.0f, 0.0f, k));
  EXPECT_GT(lens.getVersion(), before);
  EXPECT_EQ(lens.getWidth(), 1280);

  // Another size is scaled onto the first.
  const PhCameraIntrinsics half = k.resized(640, 360);
  ASSERT_TRUE(lens.addMeasurement(1.0f, 0.0f, half));
  EXPECT_NEAR(lens.intrinsicsAt(1.0f, 0.0f).fy, k.fy, 1e-2f);

  // Another model's numbers mean something else.
  PhCameraIntrinsics fisheye = k;
  fisheye.distortion = PhLensDistortion::KannalaBrandt4;
  EXPECT_FALSE(lens.addMeasurement(0.5f, 0.0f, fisheye));
  EXPECT_EQ(lens.getPointCount(), 2);
  EXPECT_NE(lens.getStatus().message.find("2 points"), std::string::npos);
}

TEST(PhLensResource, ItComesBackFromItsAsset) {
  PhLensResource lens;
  PhCameraIntrinsics k = PhCameraIntrinsics::fromFovY(1920, 1080, 0.5f);
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {-0.2f, 0.05f, 0.001f, -0.002f, 0.01f};
  ASSERT_TRUE(lens.addMeasurement(0.25f, 0.75f, k));
  lens.setFocusDistances({{0.0f, 0.5f}, {1.0f, 50.0f}});

  const PhArchive saved = PhReflectionArchive::save(&lens, lens.getTypeInfo());
  PhLensResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(&loaded, loaded.getTypeInfo(), saved));
  EXPECT_EQ(loaded.getTable(), lens.getTable());
  EXPECT_EQ(loaded.intrinsicsAt(0.25f, 0.75f), lens.intrinsicsAt(0.25f, 0.75f));
}

namespace {

std::shared_ptr<PhLensResource> zoomLens() {
  auto lens = std::make_shared<PhLensResource>();
  PhLensTable table;
  table.setFrame(1920, 1080);
  table.setPoints({pointAt(0.0f, 0.0f, 1000.0f, -0.2f, 0.02f),
                   pointAt(1.0f, 0.0f, 4000.0f, 0.0f, 0.1f)});
  table.setFocusDistances({{0.0f, 0.5f}, {1.0f, 50.0f}});
  table.setApertures({{0.0f, 22.0f}, {1.0f, 2.8f}});
  lens->setTable(table);
  return lens;
}

struct CameraOnANode {
  PhScene3d scene;
  PhNode3d *node = scene.getRootNode()->createChild("Camera");
  std::shared_ptr<PhCameraComponent3d> camera =
      std::make_shared<PhCameraComponent3d>();
  CameraOnANode() {
    node->addComponent(camera);
    camera->setPerspective(40.0f, 0.1f, 100.0f);
  }
};

} // namespace

TEST(PhLensedCamera, ItLooksThroughTheLensAtItsZoom) {
  CameraOnANode rig;
  rig.camera->setLens(PhRef<PhLensResource>(zoomLens()));
  rig.camera->setZoom(0.0f);
  EXPECT_NEAR(rig.camera->getIntrinsics().fy, 1000.0f, 1e-1f);
  const float wide = rig.camera->getFieldOfView();
  rig.camera->setZoom(1.0f);
  EXPECT_NEAR(rig.camera->getIntrinsics().fy, 4000.0f, 1e-1f);
  EXPECT_LT(rig.camera->getFieldOfView(), wide);
  EXPECT_FLOAT_EQ(rig.camera->getProjectionMatrix()(1, 1),
                  2.0f * 4000.0f / 1080.0f);
}

TEST(PhLensedCamera, AChangedLensIsSeenAtOnce) {
  CameraOnANode rig;
  auto lens = zoomLens();
  rig.camera->setLens(PhRef<PhLensResource>(lens));
  EXPECT_NEAR(rig.camera->getIntrinsics().fy, 1000.0f, 1e-1f);
  PhCameraIntrinsics other = PhCameraIntrinsics::fromFovY(1920, 1080, 0.3f);
  other.distortion = PhLensDistortion::BrownConrady;
  ASSERT_TRUE(lens->addMeasurement(0.0f, 0.0f, other));
  EXPECT_NEAR(rig.camera->getIntrinsics().fy, other.fy, 1e-1f);
}

TEST(PhLensedCamera, WhatWasTypedStaysAndComesBack) {
  CameraOnANode rig;
  rig.camera->setFieldOfView(33.0f);
  rig.camera->setLensShift(PhVector2f(0.1f, -0.2f));
  PhArchive before =
      PhReflectionArchive::save(rig.camera.get(), rig.camera->getTypeInfo());

  rig.camera->setLens(PhRef<PhLensResource>(zoomLens()));
  rig.camera->setZoom(1.0f);
  EXPECT_NE(rig.camera->getFieldOfView(), 33.0f);
  EXPECT_FLOAT_EQ(rig.camera->getTypedFieldOfView(), 33.0f);

  // What is saved of the optics is still what was typed.
  PhArchive during =
      PhReflectionArchive::save(rig.camera.get(), rig.camera->getTypeInfo());
  EXPECT_EQ(during["fieldOfView"], before["fieldOfView"]);
  EXPECT_EQ(during["lensShift"], before["lensShift"]);

  rig.camera->setLens(PhRef<PhLensResource>());
  EXPECT_FLOAT_EQ(rig.camera->getFieldOfView(), 33.0f);
  EXPECT_NEAR(rig.camera->getLensShift().x(), 0.1f, 1e-6f);
}

// A camera on a head turns about its node; the picture is seen from the lens's
// entrance pupil, which slides along the axis as it zooms.
TEST(PhLensedCamera, ItSeesFromTheNodalPoint) {
  CameraOnANode rig;
  rig.node->transform().setPosition(PhVector3f(1.0f, 2.0f, 3.0f));
  // Looking along +x.
  rig.node->transform().setRotation(PhQuaternionf(
      PhVector3f(0.0f, 1.0f, 0.0f), std::numbers::pi_v<float> / 2.0f));
  rig.camera->setLens(PhRef<PhLensResource>(zoomLens()));
  rig.camera->setZoom(1.0f);
  const PhMatrix4f eye = rig.camera->getEyeMatrix();
  EXPECT_NEAR(eye(0, 3), 1.1f, 1e-5f);
  EXPECT_NEAR(eye(1, 3), 2.0f, 1e-5f);
  EXPECT_NEAR(eye(2, 3), 3.0f, 1e-5f);
  const PhMatrix4f viewFrom(rig.camera->getViewMatrix().inverse());
  EXPECT_NEAR(viewFrom(0, 3), 1.1f, 1e-5f);
  // The node stays where it is.
  EXPECT_NEAR(rig.node->getWorldMatrix()(0, 3), 1.0f, 1e-6f);
}

TEST(PhLensedCamera, TheRingsSayWhatTheyMean) {
  CameraOnANode rig;
  rig.camera->setLens(PhRef<PhLensResource>(zoomLens()));
  rig.camera->setFocus(1.0f);
  rig.camera->setIris(0.0f);
  EXPECT_FLOAT_EQ(rig.camera->getFocusDistance(), 50.0f);
  EXPECT_FLOAT_EQ(rig.camera->getAperture(), 22.0f);
}

TEST(PhLensedCamera, OnlyALensThatBendsBendsThePicture) {
  CameraOnANode rig;
  EXPECT_FALSE(rig.camera->bendsPicture());
  rig.camera->setLens(PhRef<PhLensResource>(zoomLens()));
  rig.camera->setZoom(0.0f);
  EXPECT_TRUE(rig.camera->bendsPicture());
  rig.camera->setDrawDistortion(false);
  EXPECT_FALSE(rig.camera->bendsPicture());
  rig.camera->setDrawDistortion(true);
  rig.camera->setZoom(1.0f); // k1 = 0 at this end
  EXPECT_FALSE(rig.camera->bendsPicture());
}

TEST(PhLensedCamera, ALensOfAnotherShapeFillsTheCamerasFrame) {
  CameraOnANode rig;
  rig.camera->setResolution({1000, 1000});
  rig.camera->setLens(PhRef<PhLensResource>(zoomLens()));
  const PhCameraIntrinsics k = rig.camera->getIntrinsics();
  EXPECT_EQ(k.width, 1000);
  // 1920 x 1080 scaled until it covers 1000 x 1000: by 1000 / 1080, sides cut.
  EXPECT_NEAR(k.fy, 1000.0f * 1000.0f / 1080.0f, 1e-1f);
  EXPECT_NEAR(k.cx, 499.5f, 1e-2f);
  EXPECT_NEAR(k.cy, 499.5f, 1e-2f);
}

TEST(PhLensedCamera, GivenOpticsCarryTheirBending) {
  CameraOnANode rig;
  PhCameraIntrinsics k = PhCameraIntrinsics::fromFovY(1280, 720, 0.7f);
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {-0.2f, 0.03f};
  rig.camera->setIntrinsics(k);
  EXPECT_EQ(rig.camera->getDistortion(), PhLensDistortion::BrownConrady);
  EXPECT_TRUE(rig.camera->bendsPicture());
  EXPECT_FLOAT_EQ(rig.camera->getIntrinsics().coeffs[1], 0.03f);

  // And they are saved.
  const PhArchive saved =
      PhReflectionArchive::save(rig.camera.get(), rig.camera->getTypeInfo());
  auto loaded = std::make_shared<PhCameraComponent3d>();
  ASSERT_TRUE(
      PhReflectionArchive::load(loaded.get(), loaded->getTypeInfo(), saved));
  EXPECT_FLOAT_EQ(loaded->getIntrinsics().coeffs[0], -0.2f);
}

TEST(PhLensedProjector, ItThrowsThroughTheLens) {
  PhScene3d scene;
  auto *node =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Projector"));
  auto projector = std::make_shared<PhProjectorComponent3d>();
  node->addComponent(projector);
  projector->setFieldOfView(25.0f);
  projector->setResolution({1920, 1080});
  projector->setLens(PhRef<PhLensResource>(zoomLens()));
  projector->setZoom(1.0f);
  EXPECT_NEAR(projector->getIntrinsics().fy, 4000.0f, 1e-1f);
  EXPECT_NEAR(projector->getEyeMatrix()(2, 3), 0.1f, 1e-5f);
  EXPECT_FLOAT_EQ(projector->getTypedFieldOfView(), 25.0f);
  projector->setLens(PhRef<PhLensResource>());
  EXPECT_FLOAT_EQ(projector->getFieldOfView(), 25.0f);
}

// Real lenses, measured by SixthSense. They are not in the repository:
// PHANTOM_SSLENS_DIR names a folder of .sslens files. Every other sample is
// left out, and what the table reads there has to match it.
TEST(PhLensTableRealLenses, ReadsWhatItWasNotGiven) {
  const char *folder = std::getenv("PHANTOM_SSLENS_DIR");
  if (!folder)
    GTEST_SKIP() << "PHANTOM_SSLENS_DIR names a folder of .sslens files";

  const auto controls = [](const PhArchive &table) {
    std::vector<std::pair<float, float>> out;
    for (const auto &control : table["controls"].elements())
      out.emplace_back(control["key"].as<float>(),
                       control["value"].as<float>());
    return out;
  };

  int lenses = 0;
  for (const auto &entry : std::filesystem::directory_iterator(folder)) {
    if (entry.path().extension() != ".sslens")
      continue;
    std::ifstream file(entry.path());
    const PhArchive data = PhArchive::fromJson(
        std::string(std::istreambuf_iterator<char>(file), {}));
    const int w = static_cast<int>(data["resolution"]["x"].as<float>());
    const int h = static_cast<int>(data["resolution"]["y"].as<float>());
    const auto fovY = controls(data["fieldOfViewYTable"]);
    if (fovY.size() < 5)
      continue;
    ++lenses;

    const auto focal = [&](float degrees) {
      return 0.5f * static_cast<float>(h) /
             std::tan(degrees * std::numbers::pi_v<float> / 360.0f);
    };
    std::vector<PhLensPoint> every;
    for (const auto &[zoom, degrees] : fovY) {
      PhLensPoint point;
      point.zoom = zoom;
      point.fx = point.fy = focal(degrees);
      point.cx = 0.5f * static_cast<float>(w) - 0.5f;
      point.cy = 0.5f * static_cast<float>(h) - 0.5f;
      every.push_back(point);
    }

    // Two of these files end on a hand-set value (1.0 degree, where the same
    // lens was later measured at 1.8): three times the step of any other. No
    // curve can be expected to go through that, and it is not what is being
    // tested here.
    double largestStep = 0.0;
    for (size_t i = 1; i + 1 < every.size(); ++i)
      largestStep =
          std::max(largestStep, double(every[i].fy / every[i - 1].fy));
    if (every.back().fy / every[every.size() - 2].fy > 1.5 * largestStep)
      every.pop_back();

    PhLensTable table;
    table.setFrame(w, h);
    std::vector<PhLensPoint> given;
    for (size_t i = 0; i < every.size(); ++i)
      if (i % 2 == 0 || i + 1 == every.size())
        given.push_back(every[i]);
    table.setPoints(given);

    double worstLog = 0.0;
    double worstStraight = 0.0;
    for (size_t i = 1; i + 1 < every.size(); i += 2) {
      const float read =
          table.evaluate(every[i].zoom, 0.0f, 0.0f).intrinsics.fy;
      worstLog = std::max(worstLog, std::abs(read / every[i].fy - 1.0) * 100.0);
      // What going straight between the field of view samples would have read.
      const float t = (fovY[i].first - fovY[i - 1].first) /
                      (fovY[i + 1].first - fovY[i - 1].first);
      const float straight = focal(
          fovY[i - 1].second + (fovY[i + 1].second - fovY[i - 1].second) * t);
      worstStraight = std::max(worstStraight,
                               std::abs(straight / every[i].fy - 1.0) * 100.0);
    }
    std::cout << entry.path().filename().string()
              << ": worst focal length error " << worstLog
              << "%, straight between fields of view " << worstStraight
              << "%\n";
    EXPECT_LT(worstLog, worstStraight) << entry.path();
    EXPECT_LT(worstLog, 8.0) << entry.path();
  }
  EXPECT_GT(lenses, 0);
}
