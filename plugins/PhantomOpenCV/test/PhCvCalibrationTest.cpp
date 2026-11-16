#include "PhCvCalibration.hpp"

#include <PhEngine.hpp>
#include <calibration/PhCalibrationServer.hpp>
#include <calibration/PhCalibrationSolve.hpp>
#include <calibration/PhLensTable.hpp>
#include <command/calibration/PhApplyCalibrationCommand.hpp>
#include <command/calibration/PhFitWarpToScanCommand.hpp>
#include <command/calibration/PhPlaceFromCalibratorCommands.hpp>
#include <command/calibration/PhPlaceFromPointsCommand.hpp>
#include <core/PhImage.hpp>
#include <core/PhPointCloud.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhTensor.hpp>
#include <cv/PhUndistort.hpp>
#include <device/range/PhRange.hpp>
#include <device/sensor/PhSensor.hpp>
#include <device/sensor/PhSensors.hpp>
#include <math/PhTransform.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/calibration/PhBoardCalibratorResource.hpp>
#include <resource/calibration/PhCalibrationBoardResource.hpp>
#include <resource/calibration/PhHandEyeCalibratorResource.hpp>
#include <resource/calibration/PhLensCalibratorResource.hpp>
#include <resource/calibration/PhLensResource.hpp>
#include <resource/calibration/PhLidarCameraCalibratorResource.hpp>
#include <resource/calibration/PhMultiCameraCalibratorResource.hpp>
#include <resource/calibration/PhPointAlignResource.hpp>
#include <resource/calibration/PhProjectorCalibratorResource.hpp>
#include <resource/calibration/PhStructuredLightResource.hpp>
#include <resource/calibration/PhTestPatternResource.hpp>
#include <resource/calibration/PhZoomSweepCalibratorResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhProjectionScan3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCalibrationBoardComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhPanoramicCameraComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <scene/3d/components/PhSensorComponent3d.hpp>
#include <scene/3d/components/PhTrackedPoseComponent3d.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhWarpLayerComponent.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/cv/PhFundamentalMatrixNode.hpp>
#include <scene/graph/nodes/cv/PhMatchFeaturesNode.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhCvCornersNode.hpp"
#include "PhCvImage.hpp"
#include "PhCvSensor.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <numbers>
#include <random>
#include <thread>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>
#include <opencv2/calib.hpp>
#include <opencv2/geometry.hpp>
#include <opencv2/imgproc.hpp>

// Calibrating, whole: a board drawn by the provider, seen through a camera
// whose answer is known, found in the picture and solved back to that answer.
// The pictures are made with the engine's own camera model, so solving them
// proves the model and OpenCV agree on what a lens is, as well as the plumbing.
namespace {

PhCalibrationBoard makeBoard() {
  PhCalibrationBoard board;
  board.columns = 10;
  board.rows = 7;
  board.spacing = 0.04f;
  board.markerLength = 0.03f;
  return board;
}

PhMatrix4f makePose(float turnX, float turnY, float turnZ, float x, float y,
                    float z) {
  const cv::Vec3d rvec(turnX, turnY, turnZ);
  cv::Matx33d R;
  cv::Rodrigues(rvec, R);
  PhMatrix4f pose = PhMatrix4f::Identity();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      pose(r, c) = static_cast<float>(R(r, c));
  pose(0, 3) = x;
  pose(1, 3) = y;
  pose(2, 3) = z;
  return pose;
}

// A board as a lens delivers it: a sensor's pixel averages what falls on it, so
// a picture sampled point by point has stair-stepped edges that move a corner
// by a fifth of a pixel, and solving them would measure this test and not the
// lens.
std::shared_ptr<PhImage> softened(const PhImage &board, double sigma = 1.2) {
  cv::Mat soft;
  cv::GaussianBlur(PhCv::toMat(board), soft, cv::Size(), sigma);
  return PhCv::toImage(soft);
}

// What a camera with these optics sees of the board at this pose, on white: for
// each pixel, the ray through the lens and where it meets the board.
std::shared_ptr<PhImage> photograph(const PhImage &boardImage,
                                    const PhCalibrationBoard &board,
                                    const PhCameraIntrinsics &k,
                                    const PhMatrix4f &opticalFromBoard) {
  const PhMatrix4f boardFromOptical(opticalFromBoard.inverse());
  const PhVector3f origin(boardFromOptical(0, 3), boardFromOptical(1, 3),
                          boardFromOptical(2, 3));
  auto image =
      std::make_shared<PhImage>(k.width, k.height, PhPixelFormat::RGBA8);
  uint8_t *out = image->data();
  const uint8_t *in = boardImage.data();
  const int bw = boardImage.width();
  const int bh = boardImage.height();
  const float sx = static_cast<float>(bw) / board.width();
  const float sy = static_cast<float>(bh) / board.height();
  for (int v = 0; v < k.height; ++v)
    for (int u = 0; u < k.width; ++u) {
      const PhVector3f ray =
          k.deproject(static_cast<float>(u), static_cast<float>(v), 1.0f);
      const PhVector3f d(
          boardFromOptical(0, 0) * ray.x() + boardFromOptical(0, 1) * ray.y() +
              boardFromOptical(0, 2),
          boardFromOptical(1, 0) * ray.x() + boardFromOptical(1, 1) * ray.y() +
              boardFromOptical(1, 2),
          boardFromOptical(2, 0) * ray.x() + boardFromOptical(2, 1) * ray.y() +
              boardFromOptical(2, 2));
      uint8_t value = 255;
      if (std::abs(d.z()) > 1e-6f) {
        const float t = -origin.z() / d.z();
        // Board pixels, centres at whole coordinates.
        const float bx =
            (origin.x() + t * d.x() + 0.5f * board.width()) * sx - 0.5f;
        const float by =
            (origin.y() + t * d.y() + 0.5f * board.height()) * sy - 0.5f;
        if (t > 0.0f && bx >= 0.0f && by >= 0.0f && bx < bw - 1 &&
            by < bh - 1) {
          const int ix = static_cast<int>(bx);
          const int iy = static_cast<int>(by);
          const float fx = bx - ix;
          const float fy = by - iy;
          const auto at = [&](int x, int y) {
            return static_cast<float>(
                in[(static_cast<size_t>(y) * bw + x) * 4]);
          };
          value = static_cast<uint8_t>(
              (at(ix, iy) * (1 - fx) + at(ix + 1, iy) * fx) * (1 - fy) +
              (at(ix, iy + 1) * (1 - fx) + at(ix + 1, iy + 1) * fx) * fy +
              0.5f);
        }
      }
      uint8_t *p = out + (static_cast<size_t>(v) * k.width + u) * 4;
      p[0] = p[1] = p[2] = value;
      p[3] = 255;
    }
  return image;
}

// Poses that take the board all over this lens's frame, its corners too, tilted
// this way and that, as you would by hand. A lens is only known where it was
// shown the board: beyond that, a solution is extrapolating a polynomial.
std::vector<PhMatrix4f> coveringPoses(const PhCameraIntrinsics &k,
                                      const PhCalibrationBoard &board) {
  std::vector<PhMatrix4f> poses;
  const float depth = k.fx * board.width() * 2.5f / static_cast<float>(k.width);
  float tilt = 0.35f;
  for (const float v : {0.12f, 0.5f, 0.88f})
    for (const float u : {0.08f, 0.3f, 0.5f, 0.7f, 0.92f}) {
      const PhVector3f at =
          k.deproject(u * static_cast<float>(k.width),
                      v * static_cast<float>(k.height), depth);
      poses.push_back(makePose(tilt, -tilt, 0.1f, at.x(), at.y(), at.z()));
      poses.push_back(
          makePose(-tilt, tilt * 0.5f, -0.1f, at.x(), at.y(), at.z()));
      tilt = -tilt;
    }
  return poses;
}

PhCalibrationView viewOf(const PhCalibrationBoard &board,
                         const PhBoardDetection &detection) {
  PhCalibrationView view;
  for (size_t i = 0; i < detection.ids.size(); ++i) {
    view.objectPoints.push_back(board.pointPosition(detection.ids[i]));
    view.imagePoints.push_back(detection.pixels[i]);
  }
  return view;
}

// The worst two lenses disagree anywhere in the frame, in pixels: coefficients
// trade off against each other, so what counts is where they put things.
float worstDisagreement(const PhCameraIntrinsics &a,
                        const PhCameraIntrinsics &b, float inset = 0.0f) {
  float worst = 0.0f;
  for (int v = 0; v <= 8; ++v)
    for (int u = 0; u <= 8; ++u) {
      const float along = static_cast<float>(u) / 8.0f;
      const float down = static_cast<float>(v) / 8.0f;
      const float px = (inset + along * (1.0f - 2.0f * inset)) * (a.width - 1);
      const float py = (inset + down * (1.0f - 2.0f * inset)) * (a.height - 1);
      const PhVector2f there = b.project(a.deproject(px, py, 1.0f));
      worst = std::max(worst, std::hypot(there.x() - px, there.y() - py));
    }
  return worst;
}

PhCameraIntrinsics solveLens(const PhCameraIntrinsics &truth, PhLensModel model,
                             double *rms = nullptr) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCalibrationBoard board = makeBoard();
  const auto drawn = provider->drawBoard(board, 64);
  EXPECT_NE(drawn, nullptr);
  const auto boardImage = softened(*drawn);

  std::vector<PhCalibrationView> views;
  for (const PhMatrix4f &pose : coveringPoses(truth, board)) {
    const auto picture = photograph(*boardImage, board, truth, pose);
    const PhBoardDetection detection = provider->detectBoard(*picture, board);
    if (detection.ids.size() >= 12)
      views.push_back(viewOf(board, detection));
  }
  EXPECT_GE(views.size(), 10u);

  PhIntrinsicsOptions options;
  options.model = model;
  const PhIntrinsicsSolution solution =
      provider->solveIntrinsics(views, truth.width, truth.height, options);
  EXPECT_TRUE(solution.solved) << solution.error;
  EXPECT_EQ(solution.viewRms.size(), views.size());
  if (rms)
    *rms = solution.rms;
  return solution.intrinsics;
}

PhCameraIntrinsics truthLens() {
  PhCameraIntrinsics k;
  k.width = 1280;
  k.height = 720;
  k.fx = 900.0f;
  k.fy = 905.0f;
  k.cx = 652.5f;
  k.cy = 348.25f;
  return k;
}

} // namespace

// The board's id order and its frame are what everything else rests on.
// Straight on, a corner has to be exactly where the board says it is.
TEST(PhCvCalibration, TheBoardsCornersAreWhereItsFrameSays) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCalibrationBoard board = makeBoard();
  const auto image = provider->drawBoard(board, 64);
  ASSERT_NE(image, nullptr);
  EXPECT_EQ(image->width(), 640);
  EXPECT_EQ(image->height(), 448);
  EXPECT_EQ(image->format(), PhPixelFormat::RGBA8);

  PhCameraIntrinsics k = truthLens();
  // 1 metre away, the board's metres are fx pixels each.
  const PhMatrix4f pose = makePose(0, 0, 0, 0, 0, 1.0f);
  const auto picture = photograph(*softened(*image), board, k, pose);
  const PhBoardDetection detection = provider->detectBoard(*picture, board);
  ASSERT_EQ(static_cast<int>(detection.ids.size()), board.pointCount());
  for (size_t i = 0; i < detection.ids.size(); ++i) {
    const PhVector2f expected = k.project(
        board.pointPosition(detection.ids[i]) + PhVector3f(0.0f, 0.0f, 1.0f));
    EXPECT_NEAR(detection.pixels[i].x(), expected.x(), 0.2f)
        << detection.ids[i];
    EXPECT_NEAR(detection.pixels[i].y(), expected.y(), 0.2f)
        << detection.ids[i];
  }
}

TEST(PhCvCalibration, NoBoardFindsNothing) {
  auto provider = phCreateCvCalibrationProvider();
  PhImage blank(320, 240, PhPixelFormat::RGBA8);
  blank.fill(128, 128, 128, 255);
  EXPECT_TRUE(provider->detectBoard(blank, makeBoard()).ids.empty());
}

TEST(PhCvCalibration, PartOfTheBoardStillNamesItsCorners) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCalibrationBoard board = makeBoard();
  const auto image = provider->drawBoard(board, 64);
  PhCameraIntrinsics k = truthLens();
  // Pushed off the right of the frame.
  const PhMatrix4f pose = makePose(0, 0, 0, 0.42f, 0.0f, 0.6f);
  const auto picture = photograph(*softened(*image), board, k, pose);
  const PhBoardDetection detection = provider->detectBoard(*picture, board);
  ASSERT_GT(detection.ids.size(), 4u);
  ASSERT_LT(static_cast<int>(detection.ids.size()), board.pointCount());
  for (size_t i = 0; i < detection.ids.size(); ++i) {
    const PhVector3f corner = board.pointPosition(detection.ids[i]);
    const PhVector2f expected =
        k.project(corner + PhVector3f(0.42f, 0.0f, 0.6f));
    EXPECT_NEAR(detection.pixels[i].x(), expected.x(), 0.3f);
    EXPECT_NEAR(detection.pixels[i].y(), expected.y(), 0.3f);
  }
}

TEST(PhCvCalibration, AnIdealLensIsSolvedBack) {
  const PhCameraIntrinsics truth = truthLens();
  double rms = 0.0;
  const PhCameraIntrinsics solved =
      solveLens(truth, PhLensModel::Radial2, &rms);
  EXPECT_LT(rms, 0.2);
  EXPECT_NEAR(solved.fx, truth.fx, truth.fx * 0.003f);
  EXPECT_NEAR(solved.fy, truth.fy, truth.fy * 0.003f);
  EXPECT_NEAR(solved.cx, truth.cx, 2.0f);
  EXPECT_NEAR(solved.cy, truth.cy, 2.0f);
  EXPECT_LT(worstDisagreement(truth, solved), 0.75f);
}

TEST(PhCvCalibration, ABarrelLensIsSolvedBack) {
  PhCameraIntrinsics truth = truthLens();
  truth.distortion = PhLensDistortion::BrownConrady;
  truth.coeffs = {-0.25f, 0.08f, 0.0008f, -0.0006f, -0.012f};
  double rms = 0.0;
  const PhCameraIntrinsics solved =
      solveLens(truth, PhLensModel::Radial3, &rms);
  EXPECT_LT(rms, 0.2);
  EXPECT_EQ(solved.distortion, PhLensDistortion::BrownConrady);
  EXPECT_NEAR(solved.coeffs[0], truth.coeffs[0], 0.02f);
  EXPECT_LT(worstDisagreement(truth, solved), 0.75f);
}

TEST(PhCvCalibration, ARationalLensIsSolvedBack) {
  PhCameraIntrinsics truth = truthLens();
  truth.distortion = PhLensDistortion::BrownConrady;
  truth.coeffs = {0.3f, -0.1f, 0.0f, 0.0f, 0.01f, 0.5f, -0.05f, 0.01f};
  double rms = 0.0;
  const PhCameraIntrinsics solved =
      solveLens(truth, PhLensModel::Rational, &rms);
  EXPECT_LT(rms, 0.2);
  EXPECT_LT(worstDisagreement(truth, solved), 1.0f);
}

TEST(PhCvCalibration, AFisheyeLensIsSolvedBack) {
  PhCameraIntrinsics truth = truthLens();
  truth.fx = truth.fy = 520.0f;
  truth.distortion = PhLensDistortion::KannalaBrandt4;
  truth.coeffs = {0.03f, -0.015f, 0.005f, -0.001f};
  double rms = 0.0;
  const PhCameraIntrinsics solved =
      solveLens(truth, PhLensModel::Fisheye, &rms);
  EXPECT_LT(rms, 0.3);
  EXPECT_EQ(solved.distortion, PhLensDistortion::KannalaBrandt4);
  EXPECT_NEAR(solved.fx, truth.fx, truth.fx * 0.01f);
  EXPECT_LT(worstDisagreement(truth, solved), 1.5f);
}

TEST(PhCvCalibration, TooLittleIsSaid) {
  auto provider = phCreateCvCalibrationProvider();
  const PhIntrinsicsSolution solution =
      provider->solveIntrinsics({}, 640, 480, {});
  EXPECT_FALSE(solution.solved);
  EXPECT_FALSE(solution.error.empty());
}

TEST(PhCvCalibration, APoseIsSolvedBack) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCalibrationBoard board = makeBoard();
  const auto image = provider->drawBoard(board, 64);
  PhCameraIntrinsics k = truthLens();
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {-0.2f, 0.05f, 0.0f, 0.0f, 0.0f};

  for (const PhMatrix4f &truth :
       {makePose(0.4f, -0.3f, 0.1f, 0.05f, -0.03f, 0.8f),
        makePose(-0.5f, 0.2f, -0.4f, -0.1f, 0.05f, 1.1f)}) {
    const auto picture = photograph(*softened(*image), board, k, truth);
    const PhBoardDetection detection = provider->detectBoard(*picture, board);
    const PhPoseSolution pose =
        provider->solvePose(k, viewOf(board, detection));
    ASSERT_TRUE(pose.solved) << pose.error;
    EXPECT_LT(pose.rms, 0.2);
    for (int r = 0; r < 3; ++r) {
      EXPECT_NEAR(pose.opticalFromObject(r, 3), truth(r, 3), 2e-3f);
      for (int c = 0; c < 3; ++c)
        EXPECT_NEAR(pose.opticalFromObject(r, c), truth(r, c), 3e-3f);
    }
  }
}

// Through the engine: real assets, a real render, and the command a camera's
// card runs. The camera is put somewhere wrong and has to find its way back.
namespace {

class FakeCamera final : public PhSensorSourceResource {
public:
  FakeCamera() { setSensors({sensor}); }
  std::shared_ptr<PhCameraSensor> sensor =
      std::make_shared<PhCameraSensor>("Color");
};

class PhCvCalibrationRender : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() {
    _ready = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    server = PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
    ASSERT_NE(server, nullptr);
    server->registerProvider(phCreateCvCalibrationProvider());
  }
  void TearDown() override {
    if (_ready)
      server->unregisterProvider("opencv");
  }
  PhCalibrationServer *server = nullptr;
};

bool PhCvCalibrationRender::_ready = false;

} // namespace

TEST_F(PhCvCalibrationRender, ACameraIsPlacedFromTheBoardItSees) {
  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  boardAsset->setBoard(makeBoard());
  boardAsset->enable();
  const PhCalibrationBoard board = boardAsset->getBoard();

  PhScene3d scene;
  // The board lies on the floor of this scene: a node laid on its back, a
  // little way from the origin, with the board as a texture on a card of its
  // true size.
  auto *holder =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Board"));
  holder->transform().setPosition(PhVector3f(0.5f, 0.0f, 1.0f));
  holder->transform().setRotation(PhQuaternionf(
      PhVector3f(1.0f, 0.0f, 0.0f), std::numbers::pi_v<float> / 2.0f));
  auto marker = std::make_shared<PhCalibrationBoardComponent3d>();
  marker->setBoard(PhRef<PhCalibrationBoardResource>(boardAsset));
  holder->addComponent(marker);

  auto *card = holder->addChild(std::make_unique<PhNode3d>("Card"));
  // A plane lies flat with its top towards -z and its u along -x. Turned about
  // its normal and stood up in the node's frame, it faces -z with its top
  // towards +y and its u along +x, which is how the board is defined.
  card->transform().setRotation(
      PhQuaternionf(PhVector3f(1.0f, 0.0f, 0.0f),
                    -std::numbers::pi_v<float> / 2.0f) *
      PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f), std::numbers::pi_v<float>));
  auto mesh = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(board.width(), board.height()));
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColorMap(PhRef<PhTextureResource>(boardAsset));
  auto meshComponent = std::make_shared<PhMeshComponent3d>();
  meshComponent->setMesh(PhRef<PhMesh3dResource>(mesh));
  card->addComponent(std::move(meshComponent));
  auto cardRenderer = std::make_shared<PhMeshRendererComponent3d>();
  cardRenderer->setMaterialAt(0, material);
  card->addComponent(std::move(cardRenderer));

  // The camera looks down at it from where we say, off to the side.
  auto *eye = scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
  const PhVector3f truePosition(0.75f, 0.55f, 0.6f);
  eye->transform().setPosition(truePosition);
  eye->transform().lookAt(PhVector3f(0.5f, 0.0f, 1.0f));
  const PhMatrix4f trueWorld = eye->getWorldMatrix();
  auto camera = std::make_shared<PhCameraComponent3d>();
  PhCameraIntrinsics k;
  k.width = 1280;
  k.height = 720;
  k.fx = 1000.0f;
  k.fy = 1000.0f;
  k.cx = 660.5f;
  k.cy = 350.25f;
  camera->setPerspective(50.0f, 0.05f, 50.0f);
  camera->setIntrinsics(k);
  eye->addComponent(camera);

  PhScene3dRenderer renderer;
  renderer.setSize(k.width, k.height);
  renderer.setClearColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(renderer.render(scene, *camera));
  ASSERT_NE(renderer.image(), nullptr);
  auto picture =
      std::make_shared<PhImage>(k.width, k.height, PhPixelFormat::RGBA8);
  std::memcpy(picture->data(), renderer.image()->data(), picture->totalBytes());

  // What the real camera would hand over.
  auto device = std::make_shared<FakeCamera>();
  auto calibrator = std::make_shared<PhLensCalibratorResource>();
  calibrator->setAutoCapture(false);
  calibrator->setCamera(PhRef<PhSensorSourceResource>(device));
  calibrator->setBoard(PhRef<PhCalibrationBoardResource>(boardAsset));
  calibrator->enable();
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (calibrator->getCornersInView() == 0 &&
         std::chrono::steady_clock::now() < deadline) {
    PhCameraFrame frame;
    frame.image = picture;
    device->sensor->publish(std::move(frame));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ASSERT_GT(calibrator->getCornersInView(), board.pointCount() / 2)
      << "the board was not found in the rendered picture";

  // Lost, then placed from what it sees.
  eye->transform().setPosition(PhVector3f(5.0f, 5.0f, 5.0f));
  eye->transform().setRotation(PhQuaternionf());
  PhPlaceCameraFromBoardCommand place(calibrator.get(), camera.get());
  place.execute();

  const PhMatrix4f placed = eye->getWorldMatrix();
  for (int r = 0; r < 3; ++r) {
    EXPECT_NEAR(placed(r, 3), trueWorld(r, 3), 3e-3f) << "position, row " << r;
    for (int c = 0; c < 3; ++c)
      EXPECT_NEAR(placed(r, c), trueWorld(r, c), 5e-3f);
  }
  calibrator->disable();
  boardAsset->disable();
}

// The printed board: exported as a PDF, turned into a picture by a real PDF
// renderer at a known resolution, found, and measured. A square has to come out
// the millimetres the asset says, or nothing downstream is to scale.
TEST_F(PhCvCalibrationRender, AnExportedPdfIsTheSizeItSays) {
  if (std::system("pdftoppm -v > /dev/null 2>&1") != 0)
    GTEST_SKIP() << "pdftoppm is not installed";
  const auto folder =
      std::filesystem::temp_directory_path() /
      ("phantom-board-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(folder);
  const std::filesystem::path pdf = folder / "board.pdf";

  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  boardAsset->setExportPath(pdf.string());
  ASSERT_TRUE(boardAsset->exportImage());
  const PhCalibrationBoard board = boardAsset->getBoard();
  EXPECT_NEAR(board.spacing, 0.027f, 1e-6f); // A4 landscape, 10 x 7

  constexpr int kDpi = 200;
  const std::filesystem::path out = folder / "page";
  const std::string command = "pdftoppm -png -singlefile -r " +
                              std::to_string(kDpi) + " \"" + pdf.string() +
                              "\" \"" + out.string() + "\"";
  ASSERT_EQ(std::system(command.c_str()), 0);

  PhImage page((out.string() + ".png").c_str());
  ASSERT_TRUE(page.isValid());
  // A4 landscape at 200 dpi.
  EXPECT_NEAR(page.width(), 297.0 / 25.4 * kDpi, 1.5);
  EXPECT_NEAR(page.height(), 210.0 / 25.4 * kDpi, 1.5);

  const PhBoardDetection found = server->detectBoard(page, board);
  ASSERT_EQ(static_cast<int>(found.ids.size()), board.pointCount());
  const float expected = 27.0f / 25.4f * kDpi;
  for (size_t i = 0; i + 1 < found.ids.size(); ++i)
    if (found.ids[i + 1] == found.ids[i] + 1 &&
        found.ids[i] % board.pointColumns() != board.pointColumns() - 1)
      EXPECT_NEAR(found.pixels[i + 1].x() - found.pixels[i].x(), expected,
                  0.5f);
  // The whole board end to end, where an error would add up.
  const size_t last = found.ids.size() - 1;
  EXPECT_NEAR(found.pixels[last].x() - found.pixels[0].x(),
              expected * (board.columns - 2), 1.0f);
  EXPECT_NEAR(found.pixels[last].y() - found.pixels[0].y(),
              expected * (board.rows - 2), 1.0f);
  // In the middle of the sheet.
  EXPECT_NEAR(0.5f * (found.pixels[last].x() + found.pixels[0].x()),
              0.5f * page.width(), 1.5f);
  std::filesystem::remove_all(folder);
}

// A screen: every square exactly its pixels, wherever a screen shows it.
TEST_F(PhCvCalibrationRender, AScreenBoardIsWholePixelsAndCanBeFound) {
  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  boardAsset->setSizing(PhCalibrationBoardSizing::Screen);
  const auto image = boardAsset->acquireImage();
  ASSERT_NE(image, nullptr);
  EXPECT_EQ(image->width(), 1920);
  EXPECT_EQ(image->height(), 1080);
  const PhCalibrationBoard board = boardAsset->getBoard();
  const PhBoardDetection found = server->detectBoard(*image, board);
  ASSERT_EQ(static_cast<int>(found.ids.size()), board.pointCount());
  EXPECT_NEAR(found.pixels[1].x() - found.pixels[0].x(), 154.0f, 0.1f);
}

// The renderer and the lens model against OpenCV, whole: a board drawn in a
// real scene through a bending camera, solved. What comes out has to be that
// lens, so what is drawn through a calibrated camera lies on what the real one
// saw.
TEST_F(PhCvCalibrationRender, ASceneDrawnThroughALensIsSolvedBackToIt) {
  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  boardAsset->setBoard(makeBoard());
  boardAsset->enable();
  const PhCalibrationBoard board = boardAsset->getBoard();

  // Twice the size of the other lenses here. Nothing smooths the board's edges
  // in this picture, and at this size what that does to a corner is out of the
  // way.
  PhCameraIntrinsics truth = truthLens().resized(2560, 1440);
  truth.distortion = PhLensDistortion::BrownConrady;
  truth.coeffs = {-0.28f, 0.09f, 0.0f, 0.0f, 0.0f};

  PhScene3d scene;
  auto *holder =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Board"));
  auto *card = holder->addChild(std::make_unique<PhNode3d>("Card"));
  card->transform().setRotation(
      PhQuaternionf(PhVector3f(1.0f, 0.0f, 0.0f),
                    -std::numbers::pi_v<float> / 2.0f) *
      PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f), std::numbers::pi_v<float>));
  auto mesh = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(board.width(), board.height()));
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColorMap(PhRef<PhTextureResource>(boardAsset));
  auto meshComponent = std::make_shared<PhMeshComponent3d>();
  meshComponent->setMesh(PhRef<PhMesh3dResource>(mesh));
  card->addComponent(std::move(meshComponent));
  auto cardRenderer = std::make_shared<PhMeshRendererComponent3d>();
  cardRenderer->setMaterialAt(0, material);
  card->addComponent(std::move(cardRenderer));

  auto *eye = scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setPerspective(50.0f, 0.05f, 50.0f);
  camera->setIntrinsics(truth);
  eye->addComponent(camera);
  ASSERT_TRUE(camera->bendsPicture());

  PhScene3dRenderer renderer;
  renderer.setSize(truth.width, truth.height);
  renderer.setClearColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";

  auto provider = phCreateCvCalibrationProvider();
  std::vector<PhCalibrationView> views;
  const PhMatrix4f flip = phSensorOpticalToScene();
  float sumX = 0.0f, sumY = 0.0f, sumSquared = 0.0f, worstCorner = 0.0f;
  int corners = 0;
  for (const PhMatrix4f &pose : coveringPoses(truth, board)) {
    // The pose says where the board is in the camera's optical frame. The
    // camera stays at the origin, so the board's node goes there, mirrored into
    // a scene's axes.
    holder->transform() = PhTransformf(PhMatrix4f(flip * pose * flip));
    ASSERT_TRUE(renderer.render(scene, *camera));
    ASSERT_NE(renderer.image(), nullptr);
    PhImage picture(truth.width, truth.height, PhPixelFormat::RGBA8);
    std::memcpy(picture.data(), renderer.image()->data(), picture.totalBytes());
    const PhBoardDetection detection = provider->detectBoard(picture, board);
    if (detection.ids.size() >= 12)
      views.push_back(viewOf(board, detection));
    // Without a solver in the way: each corner against where this lens says it
    // goes.
    for (size_t i = 0; i < detection.ids.size(); ++i) {
      const PhVector3f corner = board.pointPosition(detection.ids[i]);
      const PhVector4f optical(
          pose * PhVector4f(corner.x(), corner.y(), corner.z(), 1.0f));
      const PhVector2f expected =
          truth.project(PhVector3f(optical.x(), optical.y(), optical.z()));
      const float dx = detection.pixels[i].x() - expected.x();
      const float dy = detection.pixels[i].y() - expected.y();
      sumX += dx;
      sumY += dy;
      sumSquared += dx * dx + dy * dy;
      worstCorner = std::max(worstCorner, std::hypot(dx, dy));
      ++corners;
    }
  }
  ASSERT_GE(views.size(), 12u);
  ASSERT_GT(corners, 0);
  // On average nowhere else: a shift, a half pixel, a wrong scale would show
  // here.
  EXPECT_NEAR(sumX / corners, 0.0f, 0.05f);
  EXPECT_NEAR(sumY / corners, 0.0f, 0.05f);
  EXPECT_LT(std::sqrt(sumSquared / corners), 0.35f);

  PhIntrinsicsOptions options;
  options.model = PhLensModel::Radial3;
  const PhIntrinsicsSolution solution =
      provider->solveIntrinsics(views, truth.width, truth.height, options);
  ASSERT_TRUE(solution.solved) << solution.error;
  EXPECT_LT(solution.rms, 0.5);
  EXPECT_NEAR(solution.intrinsics.fx, truth.fx, truth.fx * 0.005f);
  EXPECT_NEAR(solution.intrinsics.cx, truth.cx, 3.0f);
  // Focal length and distortion can make up for each other a little, however
  // true the pictures, so this is a looser check than the corners above.
  EXPECT_LT(worstDisagreement(truth, solution.intrinsics), 4.0f);
  boardAsset->disable();
}

// To look at: --gtest_also_run_disabled_tests, and PHANTOM_CALIBRATION_DUMP
// names a folder. What the Annotated picture looks like with the board held
// there.
TEST_F(PhCvCalibrationRender, DISABLED_DumpTheAnnotatedPicture) {
  const char *folder = std::getenv("PHANTOM_CALIBRATION_DUMP");
  ASSERT_NE(folder, nullptr);
  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  const auto drawn = boardAsset->acquireImage();
  ASSERT_NE(drawn, nullptr);
  const auto soft = softened(*drawn);
  const PhCalibrationBoard board = boardAsset->getBoard();
  PhCameraIntrinsics k = truthLens();
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {-0.25f, 0.08f, 0.0f, 0.0f, 0.0f};

  auto device = std::make_shared<FakeCamera>();
  auto calibrator = std::make_shared<PhLensCalibratorResource>();
  calibrator->setCamera(PhRef<PhSensorSourceResource>(device));
  calibrator->setBoard(PhRef<PhCalibrationBoardResource>(boardAsset));
  calibrator->enable();
  auto output = calibrator->find<PhCameraSensor>("Annotated");

  const auto showFor = [&](const PhMatrix4f &pose, int milliseconds,
                           const char *name) {
    const auto picture = photograph(*soft, board, k, pose);
    const auto end = std::chrono::steady_clock::now() +
                     std::chrono::milliseconds(milliseconds);
    while (std::chrono::steady_clock::now() < end) {
      PhCameraFrame frame;
      frame.image = picture;
      device->sensor->publish(std::move(frame));
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    ASSERT_NE(output->latest(), nullptr);
    output->latest()->image->save(
        (std::string(folder) + "/" + name + ".png").c_str());
  };
  const PhMatrix4f left = makePose(0.3f, -0.3f, 0.1f, -0.12f, 0.03f, 0.75f);
  showFor(left, 200, "1-new-holding");
  showFor(left, 900, "2-taken");
  showFor(makePose(0.4f, 0.3f, -0.1f, 0.5f, -0.1f, 0.5f), 200, "3-part");
  showFor(makePose(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -2.0f), 200, "4-none");
  calibrator->disable();
}

// The whole loop, as it is used: a camera that moves the board about, views
// taken by themselves, solved, and the lens handed to a scene's camera.
TEST_F(PhCvCalibrationRender, AutoCaptureThroughToACamerasLens) {
  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  boardAsset->setBoard(makeBoard());
  const auto drawn = boardAsset->acquireImage();
  ASSERT_NE(drawn, nullptr);
  const auto boardImage = softened(*drawn);
  const PhCalibrationBoard board = boardAsset->getBoard();

  PhCameraIntrinsics truth = truthLens();
  truth.distortion = PhLensDistortion::BrownConrady;
  truth.coeffs = {-0.25f, 0.08f, 0.0f, 0.0f, 0.0f};

  auto device = std::make_shared<FakeCamera>();
  auto calibrator = std::make_shared<PhLensCalibratorResource>();
  calibrator->setCamera(PhRef<PhSensorSourceResource>(device));
  calibrator->setBoard(PhRef<PhCalibrationBoardResource>(boardAsset));
  calibrator->setModel(PhLensModel::Radial2);
  calibrator->enable();

  // Holds each pose still until it is taken.
  for (const PhMatrix4f &pose : coveringPoses(truth, board)) {
    const auto picture = photograph(*boardImage, board, truth, pose);
    const int before = calibrator->getViewCount();
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (calibrator->getViewCount() == before &&
           std::chrono::steady_clock::now() < deadline) {
      PhCameraFrame frame;
      frame.image = picture;
      device->sensor->publish(std::move(frame));
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
  }
  EXPECT_GE(calibrator->getViewCount(), 10);
  EXPECT_GT(calibrator->getCoverage(), 0.5f);

  ASSERT_TRUE(calibrator->solveAndWait()) << calibrator->getStatus().message;
  EXPECT_LT(calibrator->getRms(), 0.3);
  EXPECT_LT(worstDisagreement(truth, calibrator->getIntrinsics()), 0.75f);

  // The picture it shows is the camera's, with what it found drawn on.
  auto output = calibrator->find<PhCameraSensor>("Annotated");
  ASSERT_NE(output, nullptr);
  ASSERT_NE(output->latest(), nullptr);
  EXPECT_EQ(output->latest()->image->width(), truth.width);

  PhScene3d scene;
  auto *node =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
  auto camera = std::make_shared<PhCameraComponent3d>();
  node->addComponent(camera);
  PhApplyLensCalibrationCommand apply(calibrator.get(), camera.get());
  apply.execute();
  const PhCameraIntrinsics given = camera->getIntrinsics();
  EXPECT_EQ(given.width, truth.width);
  EXPECT_NEAR(given.fx, truth.fx, truth.fx * 0.003f);
  EXPECT_NEAR(given.cx, truth.cx, 2.0f);
  calibrator->disable();
}

// ── Relating a camera to something else ────────────────────────────────────
// Every picture here is made from a truth set beforehand, and solved back to
// it.
namespace {

// A flat surface: a printed board on it at its origin, and on the rest of it
// whatever the projector throws. What a camera sees of that, for each pixel:
// the ray to the surface, then either the board there or the ray back up to the
// projector and what it was showing.
std::shared_ptr<PhImage> photographProjection(
    const PhImage &printedImage, const PhCalibrationBoard &printed,
    const PhImage &thrownImage, const PhCameraIntrinsics &camera,
    const PhCameraIntrinsics &projector, const PhMatrix4f &opticalFromSurface,
    const PhMatrix4f &projectorFromCamera) {
  const PhMatrix4f projectorFromSurface(projectorFromCamera.toEigen() *
                                        opticalFromSurface.toEigen());
  auto image = std::make_shared<PhImage>(camera.width, camera.height,
                                         PhPixelFormat::RGBA8);
  const float bx = printed.width() * 0.5f;
  const float by = printed.height() * 0.5f;
  const float sx = static_cast<float>(printedImage.width()) / printed.width();
  const float sy = static_cast<float>(printedImage.height()) / printed.height();
  const auto sample = [](const PhImage &from, float x, float y,
                         float fallback) {
    if (x < 0.0f || y < 0.0f || x >= from.width() - 1 || y >= from.height() - 1)
      return fallback;
    const int ix = static_cast<int>(x);
    const int iy = static_cast<int>(y);
    const float fx = x - ix;
    const float fy = y - iy;
    const auto at = [&](int px, int py) {
      return static_cast<float>(
          from.data()[(static_cast<size_t>(py) * from.width() + px) * 4]);
    };
    return (at(ix, iy) * (1 - fx) + at(ix + 1, iy) * fx) * (1 - fy) +
           (at(ix, iy + 1) * (1 - fx) + at(ix + 1, iy + 1) * fx) * fy;
  };
  for (int v = 0; v < camera.height; ++v)
    for (int u = 0; u < camera.width; ++u) {
      float value = 90.0f; // a wall the projector does not reach
      PhVector3f place;
      if (phPixelOnPlane(camera, opticalFromSurface, static_cast<float>(u),
                         static_cast<float>(v), place)) {
        if (std::abs(place.x()) <= bx && std::abs(place.y()) <= by) {
          value = sample(printedImage, (place.x() + bx) * sx - 0.5f,
                         (place.y() + by) * sy - 0.5f, 255.0f);
        } else {
          const Eigen::Vector4f seen =
              projectorFromSurface.toEigen() *
              Eigen::Vector4f(place.x(), place.y(), 0.0f, 1.0f);
          if (seen.z() > 0.0f) {
            const PhVector2f pixel =
                projector.project(PhVector3f(seen.x(), seen.y(), seen.z()));
            value = sample(thrownImage, pixel.x(), pixel.y(), 90.0f);
          }
        }
      }
      uint8_t *p =
          image->data() + (static_cast<size_t>(v) * camera.width + u) * 4;
      p[0] = p[1] = p[2] = static_cast<uint8_t>(value + 0.5f);
      p[3] = 255;
    }
  return image;
}

void publishUntilSeen(FakeCamera &camera, PhBoardCalibratorResource &calibrator,
                      const std::shared_ptr<PhImage> &picture) {
  const uint64_t before = calibrator.getPicturesSeen();
  PhCameraFrame frame;
  frame.image = picture;
  camera.sensor->publish(std::move(frame));
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (calibrator.getPicturesSeen() == before &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
}

// The lens handed over the way an asset has it: as a solved Lens Calibrator.
std::shared_ptr<PhLensCalibratorResource>
solvedLens(const PhCameraIntrinsics &truth) {
  auto lens = std::make_shared<PhLensCalibratorResource>();
  lens->setIntrinsics(truth);
  return lens;
}

} // namespace

TEST_F(PhCvCalibrationRender, AProjectorIsCalibratedThroughACamera) {
  PhCameraIntrinsics camera;
  camera.width = 1280;
  camera.height = 720;
  camera.fx = camera.fy = 880.0f;
  camera.cx = 639.5f;
  camera.cy = 359.5f;

  // The truth: a projector off to the right, its lens shifted up, as they are.
  PhCameraIntrinsics projector;
  projector.width = 1280;
  projector.height = 800;
  projector.fx = projector.fy = 1500.0f;
  projector.cx = 639.5f;
  projector.cy = 720.0f;
  const PhMatrix4f projectorFromCamera =
      makePose(0.05f, -0.28f, 0.02f, -0.45f, 0.12f, 0.08f);

  auto printedAsset = std::make_shared<PhCalibrationBoardResource>();
  printedAsset->setBoard(makeBoard());
  auto thrownAsset = std::make_shared<PhCalibrationBoardResource>();
  thrownAsset->setSizing(PhCalibrationBoardSizing::Screen);
  thrownAsset->setScreenWidth(projector.width);
  thrownAsset->setScreenHeight(projector.height);
  thrownAsset->setColumns(10);
  thrownAsset->setRows(7);
  thrownAsset->setDictionary(PhArucoDictionary::Dict6x6_100);
  const auto printedImage = softened(*printedAsset->acquireImage());
  const auto thrownImage = softened(*thrownAsset->acquireImage());

  auto device = std::make_shared<FakeCamera>();
  auto calibrator = std::make_shared<PhProjectorCalibratorResource>();
  calibrator->setCamera(PhRef<PhSensorSourceResource>(device));
  calibrator->setLensCalibrator(
      PhRef<PhLensCalibratorResource>(solvedLens(camera)));
  calibrator->setPrintedBoard(PhRef<PhCalibrationBoardResource>(printedAsset));
  calibrator->setProjectedBoard(PhRef<PhCalibrationBoardResource>(thrownAsset));
  calibrator->enable();

  // A flat surface moved about in front of both. The printed board is at its
  // origin, off to the left of where the projector lands.
  int taken = 0;
  for (const PhMatrix4f &surface :
       {makePose(0.25f, 0.2f, 0.0f, -0.34f, 0.02f, 1.35f),
        makePose(-0.3f, 0.15f, 0.05f, -0.32f, 0.0f, 1.45f),
        makePose(0.1f, -0.25f, -0.05f, -0.3f, -0.02f, 1.3f),
        makePose(0.35f, -0.1f, 0.03f, -0.36f, 0.05f, 1.5f),
        makePose(-0.15f, 0.35f, -0.03f, -0.33f, 0.0f, 1.55f),
        makePose(-0.35f, -0.2f, 0.02f, -0.3f, -0.05f, 1.4f),
        makePose(0.2f, 0.35f, 0.08f, -0.38f, 0.03f, 1.6f),
        makePose(0.0f, 0.1f, 0.0f, -0.35f, 0.0f, 1.25f)}) {
    publishUntilSeen(*device, *calibrator,
                     photographProjection(
                         *printedImage, printedAsset->getBoard(), *thrownImage,
                         camera, projector, surface, projectorFromCamera));
    taken += calibrator->capture();
  }
  EXPECT_GE(taken, 5) << calibrator->getStatus().message;
  ASSERT_TRUE(calibrator->solve()) << calibrator->getStatus().message;
  EXPECT_LT(calibrator->getRms(), 1.0);

  const PhCameraIntrinsics found = calibrator->getIntrinsics();
  EXPECT_NEAR(found.fx, projector.fx, projector.fx * 0.01f);
  EXPECT_NEAR(found.fy, projector.fy, projector.fy * 0.01f);
  EXPECT_NEAR(found.cx, projector.cx, 5.0f);
  EXPECT_NEAR(found.cy, projector.cy, 5.0f) << "the lens shift";
  const PhMatrix4f relation = calibrator->getOpticalFromCamera();
  for (int r = 0; r < 3; ++r)
    EXPECT_NEAR(relation(r, 3), projectorFromCamera(r, 3), 0.01f) << r;

  // What counts: it throws a place on the surface to the pixel it really does.
  const PhMatrix4f surface = makePose(0.1f, 0.2f, 0.0f, -0.3f, 0.0f, 1.4f);
  for (const PhVector3f &place :
       {PhVector3f(0.4f, 0.0f, 0.0f), PhVector3f(0.6f, 0.15f, 0.0f),
        PhVector3f(0.5f, -0.15f, 0.0f)}) {
    const Eigen::Vector4f inCamera =
        surface.toEigen() * Eigen::Vector4f(place.x(), place.y(), 0.0f, 1.0f);
    const Eigen::Vector4f trulyAt = projectorFromCamera.toEigen() * inCamera;
    const Eigen::Vector4f foundAt = relation.toEigen() * inCamera;
    const PhVector2f wanted =
        projector.project(PhVector3f(trulyAt.x(), trulyAt.y(), trulyAt.z()));
    const PhVector2f got =
        found.project(PhVector3f(foundAt.x(), foundAt.y(), foundAt.z()));
    EXPECT_LT(std::hypot(got.x() - wanted.x(), got.y() - wanted.y()), 1.0f);
  }

  // Handed to a scene: the projector is where the camera says.
  PhScene3d scene;
  auto cameraNodeOwned = std::make_unique<PhNode3d>("Camera");
  auto *cameraNode = cameraNodeOwned.get();
  cameraNode->transform().setPosition(PhVector3f(1.0f, 2.0f, -3.0f));
  scene.getRootNode()->addChild(std::move(cameraNodeOwned));
  auto cameraComponent = std::make_shared<PhCameraComponent3d>();
  calibrator->getLensCalibrator()->setAppliedTo(cameraComponent->getId());
  cameraNode->addComponent(cameraComponent);
  auto *projectorNode =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Projector"));
  auto projectorComponent = std::make_shared<PhProjectorComponent3d>();
  projectorNode->addComponent(projectorComponent);
  PhApplyProjectorCalibrationCommand apply(calibrator.get(),
                                           projectorComponent.get());
  apply.execute();
  EXPECT_NEAR(projectorComponent->getIntrinsics().fx, found.fx, 1.0f);
  // A mark in front of the camera: both say the same of where it is. The
  // camera's optical frame is the node's, mirrored.
  const PhMatrix4f inProjector(projectorNode->getWorldMatrix().inverse() *
                               cameraNode->getWorldMatrix());
  const PhMatrix4f mirror = phSensorOpticalToScene();
  const PhMatrix4f expected(mirror * relation * mirror);
  for (int r = 0; r < 3; ++r)
    EXPECT_NEAR(inProjector(r, 3), expected(r, 3), 1e-3f) << r;
  apply.undo();
  EXPECT_EQ(projectorNode->transform().position(), PhVector3f::Zero());
  calibrator->disable();
}

// A projector's lens bends as a camera's does, and is measured the same way:
// solved with its bending, a place on the surface is thrown to the pixel it
// really is, out to the corners; taken as straight, it is not.
TEST_F(PhCvCalibrationRender, AProjectorsLensIsMeasuredWithItsBending) {
  PhCameraIntrinsics camera;
  camera.width = 1280;
  camera.height = 720;
  camera.fx = camera.fy = 880.0f;
  camera.cx = 639.5f;
  camera.cy = 359.5f;

  PhCameraIntrinsics projector;
  projector.width = 1280;
  projector.height = 800;
  projector.fx = projector.fy = 1500.0f;
  projector.cx = 639.5f;
  projector.cy = 720.0f;
  projector.distortion = PhLensDistortion::BrownConrady;
  projector.coeffs = {-0.15f, 0.03f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  const PhMatrix4f projectorFromCamera =
      makePose(0.05f, -0.28f, 0.02f, -0.45f, 0.12f, 0.08f);

  auto printedAsset = std::make_shared<PhCalibrationBoardResource>();
  printedAsset->setBoard(makeBoard());
  auto thrownAsset = std::make_shared<PhCalibrationBoardResource>();
  thrownAsset->setSizing(PhCalibrationBoardSizing::Screen);
  thrownAsset->setScreenWidth(projector.width);
  thrownAsset->setScreenHeight(projector.height);
  thrownAsset->setColumns(10);
  thrownAsset->setRows(7);
  thrownAsset->setDictionary(PhArucoDictionary::Dict6x6_100);
  const auto printedImage = softened(*printedAsset->acquireImage());
  const auto thrownImage = softened(*thrownAsset->acquireImage());

  auto device = std::make_shared<FakeCamera>();
  auto calibrator = std::make_shared<PhProjectorCalibratorResource>();
  calibrator->setCamera(PhRef<PhSensorSourceResource>(device));
  calibrator->setLensCalibrator(
      PhRef<PhLensCalibratorResource>(solvedLens(camera)));
  calibrator->setPrintedBoard(PhRef<PhCalibrationBoardResource>(printedAsset));
  calibrator->setProjectedBoard(PhRef<PhCalibrationBoardResource>(thrownAsset));
  calibrator->enable();
  for (const PhMatrix4f &surface :
       {makePose(0.25f, 0.2f, 0.0f, -0.34f, 0.02f, 1.35f),
        makePose(-0.3f, 0.15f, 0.05f, -0.32f, 0.0f, 1.45f),
        makePose(0.1f, -0.25f, -0.05f, -0.3f, -0.02f, 1.3f),
        makePose(0.35f, -0.1f, 0.03f, -0.36f, 0.05f, 1.5f),
        makePose(-0.15f, 0.35f, -0.03f, -0.33f, 0.0f, 1.55f),
        makePose(-0.35f, -0.2f, 0.02f, -0.3f, -0.05f, 1.4f),
        makePose(0.2f, 0.35f, 0.08f, -0.38f, 0.03f, 1.6f),
        makePose(0.0f, 0.1f, 0.0f, -0.35f, 0.0f, 1.25f),
        makePose(0.3f, 0.05f, -0.06f, -0.4f, 0.04f, 1.7f),
        makePose(-0.2f, -0.3f, 0.06f, -0.28f, -0.04f, 1.2f)}) {
    publishUntilSeen(*device, *calibrator,
                     photographProjection(
                         *printedImage, printedAsset->getBoard(), *thrownImage,
                         camera, projector, surface, projectorFromCamera));
    calibrator->capture();
  }
  ASSERT_GE(calibrator->getViewCount(), 6) << calibrator->getStatus().message;

  // How far from where it really lands each place is thrown, worst of a
  // spread over the surface.
  const auto worstThrow = [&] {
    const PhCameraIntrinsics found = calibrator->getIntrinsics();
    const PhMatrix4f relation = calibrator->getOpticalFromCamera();
    const PhMatrix4f surface = makePose(0.1f, 0.2f, 0.0f, -0.3f, 0.0f, 1.4f);
    float worst = 0.0f;
    for (float x = 0.25f; x <= 0.85f; x += 0.1f)
      for (float y = -0.3f; y <= 0.3f; y += 0.1f) {
        const Eigen::Vector4f inCamera =
            surface.toEigen() * Eigen::Vector4f(x, y, 0.0f, 1.0f);
        const Eigen::Vector4f trulyAt =
            projectorFromCamera.toEigen() * inCamera;
        const Eigen::Vector4f foundAt = relation.toEigen() * inCamera;
        const PhVector2f wanted = projector.project(
            PhVector3f(trulyAt.x(), trulyAt.y(), trulyAt.z()));
        if (wanted.x() < 0 || wanted.y() < 0 || wanted.x() > projector.width ||
            wanted.y() > projector.height)
          continue;
        const PhVector2f got =
            found.project(PhVector3f(foundAt.x(), foundAt.y(), foundAt.z()));
        worst = std::max(
            worst, std::hypot(got.x() - wanted.x(), got.y() - wanted.y()));
      }
    return worst;
  };

  calibrator->setSolveDistortion(false);
  ASSERT_TRUE(calibrator->solve()) << calibrator->getStatus().message;
  const float straight = worstThrow();
  calibrator->setSolveDistortion(true);
  ASSERT_TRUE(calibrator->solve()) << calibrator->getStatus().message;
  const float bent = worstThrow();
  const PhCameraIntrinsics found = calibrator->getIntrinsics();
  std::cout << "straight: worst " << straight << " px; with its bending: worst "
            << bent << " px, k1 " << found.coeffs[0] << " k2 "
            << found.coeffs[1] << ", " << calibrator->getRms() << " px rms\n";
  EXPECT_EQ(found.distortion, PhLensDistortion::BrownConrady);
  EXPECT_NEAR(found.coeffs[0], projector.coeffs[0], 0.03f);
  EXPECT_LT(bent, 1.0f);
  EXPECT_GT(straight, 3.0f * bent);

  // Handed to the projector, its light is bent by it.
  auto projectorComponent = std::make_shared<PhProjectorComponent3d>();
  projectorComponent->setIntrinsics(found);
  PhProjectorLensBend bend;
  projectorComponent->getLightMatrix(&bend);
  EXPECT_TRUE(bend.bends);

  // Each view's error is told, and the worst can go.
  const auto errors = calibrator->getViewErrors();
  ASSERT_EQ(errors.size(), static_cast<size_t>(calibrator->getViewCount()));
  for (double error : errors)
    EXPECT_LT(error, 1.0);
  const int before = calibrator->getViewCount();
  calibrator->removeWorstView();
  EXPECT_EQ(calibrator->getViewCount(), before - 1);
  EXPECT_TRUE(calibrator->hasSolution()) << calibrator->getStatus().message;
  calibrator->disable();
}

// Boards start out alike, and nothing else would notice: the printed markers
// read as thrown ones give an answer, and it is wrong.
TEST_F(PhCvCalibrationRender, TwoBoardsAlikeAreRefused) {
  auto printed = std::make_shared<PhCalibrationBoardResource>();
  auto thrown = std::make_shared<PhCalibrationBoardResource>();
  thrown->setSizing(PhCalibrationBoardSizing::Screen);
  PhProjectorCalibratorResource calibrator;
  calibrator.setPrintedBoard(PhRef<PhCalibrationBoardResource>(printed));
  calibrator.setProjectedBoard(PhRef<PhCalibrationBoardResource>(thrown));
  EXPECT_FALSE(calibrator.capture());
  EXPECT_NE(calibrator.getStatus().message.find("dictionary"),
            std::string::npos)
      << calibrator.getStatus().message;

  thrown->setDictionary(PhArucoDictionary::Dict6x6_100);
  thrown->setSizing(PhCalibrationBoardSizing::Paper);
  EXPECT_FALSE(calibrator.capture());
  EXPECT_NE(calibrator.getStatus().message.find("Screen"), std::string::npos)
      << calibrator.getStatus().message;
}

TEST_F(PhCvCalibrationRender, TheProjectedBoardKnowsItsPixels) {
  PhCalibrationBoardResource asset;
  asset.setSizing(PhCalibrationBoardSizing::Screen);
  asset.setScreenWidth(1280);
  asset.setScreenHeight(800);
  asset.setColumns(10);
  asset.setRows(7);
  // The picture itself is the check: what the detector finds on it is what the
  // asset says it drew.
  const auto image = softened(*asset.acquireImage());
  const PhBoardDetection found = server->detectBoard(*image, asset.getBoard());
  ASSERT_GE(found.ids.size(), 40u);
  for (size_t i = 0; i < found.ids.size(); ++i) {
    PhVector2f pixel;
    ASSERT_TRUE(asset.screenPixelOfPoint(found.ids[i], pixel));
    EXPECT_NEAR(pixel.x(), found.pixels[i].x(), 0.3f) << found.ids[i];
    EXPECT_NEAR(pixel.y(), found.pixels[i].y(), 0.3f) << found.ids[i];
  }
  PhCalibrationBoardResource paper;
  PhVector2f ignored;
  EXPECT_FALSE(paper.screenPixelOfPoint(0, ignored));
}

TEST_F(PhCvCalibrationRender, ACameraIsFoundOnWhatCarriesIt) {
  const PhCameraIntrinsics lens = truthLens();
  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  boardAsset->setBoard(makeBoard());
  const auto boardImage = softened(*boardAsset->acquireImage());
  const PhCalibrationBoard board = boardAsset->getBoard();

  auto device = std::make_shared<FakeCamera>();
  auto calibrator = std::make_shared<PhHandEyeCalibratorResource>();
  calibrator->setCamera(PhRef<PhSensorSourceResource>(device));
  calibrator->setLensCalibrator(
      PhRef<PhLensCalibratorResource>(solvedLens(lens)));
  calibrator->setBoard(PhRef<PhCalibrationBoardResource>(boardAsset));
  calibrator->enable();

  // The truth, in the scene's axes: a camera 12 cm forward and 6 cm up of the
  // head's reference, a little turned; a board somewhere in the studio.
  const PhMatrix4f mirror = phSensorOpticalToScene();
  const PhMatrix4f cameraInCarrier =
      PhTransformf(PhVector3f(0.03f, 0.06f, 0.12f),
                   PhQuaternionf(Eigen::Quaternionf(
                       Eigen::AngleAxisf(0.08f, Eigen::Vector3f::UnitX()))))
          .toMatrix();
  const PhMatrix4f boardWorld =
      PhTransformf(PhVector3f(0.0f, 1.2f, 2.0f)).toMatrix();

  // The head pans and tilts and rolls, and the pedestal moves.
  int taken = 0;
  for (const auto &[pan, tilt, roll, x, y] :
       {std::tuple{0.0f, 0.0f, 0.0f, 0.0f, 1.2f},
        std::tuple{0.25f, 0.1f, 0.0f, -0.5f, 1.25f},
        std::tuple{-0.25f, -0.1f, 0.05f, 0.5f, 1.15f},
        std::tuple{0.1f, 0.2f, -0.2f, -0.15f, 1.0f},
        std::tuple{-0.15f, -0.2f, 0.25f, 0.2f, 1.4f},
        std::tuple{0.2f, -0.15f, 0.2f, -0.35f, 1.3f},
        std::tuple{-0.2f, 0.15f, -0.25f, 0.35f, 1.05f}}) {
    const PhVector3f carrierAt(x, y, 0.0f);
    const PhQuaternionf carrierTurn =
        PhQuaternionf::fromEulerYXZ(PhVector3f(tilt, pan, roll));
    const PhMatrix4f carrierWorld =
        PhTransformf(carrierAt, carrierTurn).toMatrix();
    // The camera's node, then its optical frame and the board's are both that
    // node's, mirrored.
    const PhMatrix4f opticalFromBoard(
        mirror *
        PhMatrix4f((carrierWorld * cameraInCarrier).inverse() * boardWorld) *
        mirror);
    publishUntilSeen(*device, *calibrator,
                     photograph(*boardImage, board, lens, opticalFromBoard));
    taken += calibrator->captureAt(carrierAt, carrierTurn);
  }
  EXPECT_GE(taken, 6) << calibrator->getStatus().message;
  ASSERT_TRUE(calibrator->solve()) << calibrator->getStatus().message;
  EXPECT_LT(calibrator->getRms(), 0.5);

  const PhMatrix4f found = calibrator->getCameraInCarrier();
  for (int r = 0; r < 3; ++r)
    EXPECT_NEAR(found(r, 3), cameraInCarrier(r, 3), 0.005f) << r;
  const PhMatrix4f boardFound = calibrator->getBoardInBase();
  for (int r = 0; r < 3; ++r)
    EXPECT_NEAR(boardFound(r, 3), boardWorld(r, 3), 0.01f) << r;

  // On a child of what follows the carrier, it lands in the right place.
  PhNode3d world{"World"};
  PhNode3d *carrier = world.createChild("Carrier");
  carrier->transform().setPosition(PhVector3f(5.0f, 1.0f, 0.0f));
  PhNode3d *cameraNode = carrier->createChild("Camera");
  auto camera = std::make_shared<PhCameraComponent3d>();
  cameraNode->addComponent(camera);
  PhPlaceCameraOnCarrierCommand place(calibrator.get(), camera.get());
  place.execute();
  for (int r = 0; r < 3; ++r)
    EXPECT_NEAR(cameraNode->transform().position()(r), cameraInCarrier(r, 3),
                0.005f);
  place.undo();
  EXPECT_EQ(cameraNode->transform().position(), PhVector3f::Zero());

  // On the node that follows it, it would be overwritten every step: refused.
  auto tracked = std::make_shared<PhTrackedPoseComponent3d>();
  cameraNode->addComponent(tracked);
  PhPlaceCameraOnCarrierCommand refused(calibrator.get(), camera.get());
  refused.execute();
  EXPECT_EQ(cameraNode->transform().position(), PhVector3f::Zero());
  calibrator->disable();
}

// A head has no roll: pan and tilt are all it can say, and they are enough.
TEST_F(PhCvCalibrationRender, PanAndTiltAloneFindTheCamera) {
  const PhCameraIntrinsics lens = truthLens();
  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  boardAsset->setBoard(makeBoard());
  const auto boardImage = softened(*boardAsset->acquireImage());
  auto device = std::make_shared<FakeCamera>();
  auto calibrator = std::make_shared<PhHandEyeCalibratorResource>();
  calibrator->setCamera(PhRef<PhSensorSourceResource>(device));
  calibrator->setLensCalibrator(
      PhRef<PhLensCalibratorResource>(solvedLens(lens)));
  calibrator->setBoard(PhRef<PhCalibrationBoardResource>(boardAsset));
  calibrator->enable();

  const PhMatrix4f mirror = phSensorOpticalToScene();
  const PhMatrix4f cameraInCarrier =
      PhTransformf(PhVector3f(0.02f, 0.08f, 0.15f)).toMatrix();
  // In the room, a metre and a half ahead of the head.
  const PhMatrix4f boardWorld =
      PhTransformf(PhVector3f(0.0f, 1.3f, 1.5f)).toMatrix();
  const PhVector3f headAt(0.0f, 1.2f, 0.0f);
  int taken = 0;
  for (const auto &[pan, tilt] :
       {std::pair{0.0f, 0.0f}, std::pair{0.1f, 0.05f}, std::pair{-0.1f, -0.05f},
        std::pair{0.1f, -0.08f}, std::pair{-0.1f, 0.08f}, std::pair{0.0f, 0.1f},
        std::pair{0.12f, 0.0f}, std::pair{-0.12f, 0.0f},
        std::pair{0.0f, -0.1f}}) {
    const PhQuaternionf turn =
        PhQuaternionf::fromEulerYXZ(PhVector3f(tilt, pan, 0.0f));
    const PhMatrix4f carrierWorld = PhTransformf(headAt, turn).toMatrix();
    const PhMatrix4f opticalFromBoard(
        mirror *
        PhMatrix4f((carrierWorld * cameraInCarrier).inverse() * boardWorld) *
        mirror);
    publishUntilSeen(*device, *calibrator,
                     photograph(*boardImage, boardAsset->getBoard(), lens,
                                opticalFromBoard));
    taken += calibrator->captureAt(headAt, turn);
  }
  EXPECT_EQ(taken, 9) << calibrator->getStatus().message;
  ASSERT_TRUE(calibrator->solve()) << calibrator->getStatus().message;
  EXPECT_LT(calibrator->getRms(), 0.5);
  const PhMatrix4f found = calibrator->getCameraInCarrier();
  for (int r = 0; r < 3; ++r)
    EXPECT_NEAR(found(r, 3), cameraInCarrier(r, 3), 0.01f) << r;

  // A pan alone is refused, and says what is missing.
  auto panOnly = std::make_shared<PhHandEyeCalibratorResource>();
  panOnly->setCamera(PhRef<PhSensorSourceResource>(device));
  panOnly->setLensCalibrator(PhRef<PhLensCalibratorResource>(solvedLens(lens)));
  panOnly->setBoard(PhRef<PhCalibrationBoardResource>(boardAsset));
  panOnly->enable();
  for (const float pan : {0.0f, 0.1f, -0.1f, 0.05f}) {
    const PhQuaternionf turn =
        PhQuaternionf::fromEulerYXZ(PhVector3f(0.0f, pan, 0.0f));
    const PhMatrix4f carrierWorld = PhTransformf(headAt, turn).toMatrix();
    const PhMatrix4f opticalFromBoard(
        mirror *
        PhMatrix4f((carrierWorld * cameraInCarrier).inverse() * boardWorld) *
        mirror);
    publishUntilSeen(*device, *panOnly,
                     photograph(*boardImage, boardAsset->getBoard(), lens,
                                opticalFromBoard));
    panOnly->captureAt(headAt, turn);
  }
  EXPECT_FALSE(panOnly->solve());
  EXPECT_NE(panOnly->getStatus().message.find("two different axes"),
            std::string::npos)
      << panOnly->getStatus().message;
  panOnly->disable();
  calibrator->disable();
}

// Somebody bumped the board between two views: nothing fails, but what is left
// over says so. Without this the number would be no use to go by.
TEST_F(PhCvCalibrationRender, ABumpedBoardShowsInWhatIsLeftOver) {
  const PhCameraIntrinsics lens = truthLens();
  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  boardAsset->setBoard(makeBoard());
  const auto boardImage = softened(*boardAsset->acquireImage());
  const PhMatrix4f mirror = phSensorOpticalToScene();
  const PhMatrix4f cameraInCarrier =
      PhTransformf(PhVector3f(0.03f, 0.06f, 0.12f)).toMatrix();
  const PhVector3f headAt(0.0f, 1.2f, 0.0f);

  const auto leftOver = [&](float bump) {
    auto device = std::make_shared<FakeCamera>();
    auto calibrator = std::make_shared<PhHandEyeCalibratorResource>();
    calibrator->setCamera(PhRef<PhSensorSourceResource>(device));
    calibrator->setLensCalibrator(
        PhRef<PhLensCalibratorResource>(solvedLens(lens)));
    calibrator->setBoard(PhRef<PhCalibrationBoardResource>(boardAsset));
    calibrator->enable();
    int view = 0;
    for (const auto &[pan, tilt] :
         {std::pair{0.0f, 0.0f}, std::pair{0.1f, 0.05f},
          std::pair{-0.1f, -0.05f}, std::pair{0.1f, -0.08f},
          std::pair{-0.1f, 0.08f}, std::pair{0.0f, 0.1f}}) {
      const PhMatrix4f boardWorld =
          PhTransformf(PhVector3f(view++ < 3 ? 0.0f : bump, 1.3f, 1.5f))
              .toMatrix();
      const PhQuaternionf turn =
          PhQuaternionf::fromEulerYXZ(PhVector3f(tilt, pan, 0.0f));
      const PhMatrix4f opticalFromBoard(
          mirror *
          PhMatrix4f((PhTransformf(headAt, turn).toMatrix() * cameraInCarrier)
                         .inverse() *
                     boardWorld) *
          mirror);
      publishUntilSeen(*device, *calibrator,
                       photograph(*boardImage, boardAsset->getBoard(), lens,
                                  opticalFromBoard));
      calibrator->captureAt(headAt, turn);
    }
    EXPECT_TRUE(calibrator->solve()) << calibrator->getStatus().message;
    const double rms = calibrator->getRms();
    calibrator->disable();
    return rms;
  };
  const double still = leftOver(0.0f);
  const double bumped = leftOver(0.05f);
  EXPECT_LT(still, 0.5);
  EXPECT_GT(bumped, 2.0) << "a 5 cm bump left only " << bumped << " px";
}

namespace {

class FakeScanner final : public PhSensorSourceResource {
public:
  std::shared_ptr<PhPointCloudSensor> sensor =
      std::make_shared<PhPointCloudSensor>("Points");
  FakeScanner() {
    setSensors({sensor});
    sensor->setToDevice(phSensorScannerToOptical());
  }
};

} // namespace

TEST_F(PhCvCalibrationRender, AScannerIsFoundFromTheFaceOfABoard) {
  const PhCameraIntrinsics lens = truthLens();
  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  boardAsset->setBoard(makeBoard());
  const auto boardImage = softened(*boardAsset->acquireImage());
  const PhCalibrationBoard board = boardAsset->getBoard();

  auto device = std::make_shared<FakeCamera>();
  auto scanner = std::make_shared<FakeScanner>();
  auto calibrator = std::make_shared<PhLidarCameraCalibratorResource>();
  calibrator->setCamera(PhRef<PhSensorSourceResource>(device));
  calibrator->setLensCalibrator(
      PhRef<PhLensCalibratorResource>(solvedLens(lens)));
  calibrator->setBoard(PhRef<PhCalibrationBoardResource>(boardAsset));
  calibrator->setScanner(PhRef<PhSensorSourceResource>(scanner));
  calibrator->setRegionMin(PhVector3f(0.2f, -2.0f, -2.0f));
  calibrator->setRegionMax(PhVector3f(5.0f, 2.0f, 2.0f));
  calibrator->setTolerance(0.01f);
  calibrator->enable();

  // The truth: the scanner (x forward, y left, z up) 15 cm above the camera and
  // a little turned, as a rig has them.
  const PhMatrix4f deviceFromCameraOptical =
      makePose(0.03f, -0.05f, 0.02f, 0.02f, 0.15f, -0.04f);
  const PhMatrix4f scannerFromCamera(phSensorScannerToOptical().inverse() *
                                     deviceFromCameraOptical);

  std::mt19937 random(2);
  std::uniform_real_distribution<float> rangeNoise(-0.004f, 0.004f);
  std::uniform_real_distribution<float> scatter(-3.0f, 3.0f);
  int taken = 0;
  for (const PhMatrix4f &boardPose :
       {makePose(0.4f, 0.1f, 0.0f, 0.0f, 0.05f, 0.75f),
        makePose(-0.4f, 0.2f, 0.05f, 0.05f, -0.05f, 0.8f),
        makePose(0.1f, 0.5f, -0.05f, -0.05f, 0.0f, 0.7f),
        makePose(0.1f, -0.5f, 0.05f, 0.05f, 0.0f, 0.85f),
        makePose(0.5f, -0.3f, 0.1f, 0.0f, 0.05f, 0.9f),
        makePose(-0.5f, -0.3f, -0.1f, -0.03f, -0.05f, 0.8f),
        makePose(-0.3f, 0.5f, 0.1f, 0.0f, 0.0f, 0.75f)}) {
    // What the scanner returns off the board, and from all over the room.
    std::vector<PhPointCloud::Point> points;
    const PhMatrix4f scannerFromBoard(scannerFromCamera.toEigen() *
                                      boardPose.toEigen());
    for (float y = -0.13f; y <= 0.13f; y += 0.02f)
      for (float x = -0.19f; x <= 0.19f; x += 0.02f) {
        const Eigen::Vector4f p =
            scannerFromBoard.toEigen() *
            Eigen::Vector4f(x, y, rangeNoise(random), 1.0f);
        PhPointCloud::Point point;
        point.position = PhVector3f(p.x(), p.y(), p.z());
        points.push_back(point);
      }
    for (int i = 0; i < 100; ++i) {
      PhPointCloud::Point point;
      point.position =
          PhVector3f(scatter(random), scatter(random), scatter(random));
      points.push_back(point);
    }
    auto cloud = std::make_shared<PhPointCloud>();
    cloud->setPoints(points);
    PhPointCloudFrame frame;
    frame.points = cloud;
    scanner->sensor->publish(std::move(frame));

    publishUntilSeen(*device, *calibrator,
                     photograph(*boardImage, board, lens, boardPose));
    taken += calibrator->capture();
  }
  EXPECT_GE(taken, 6) << calibrator->getStatus().message;
  ASSERT_TRUE(calibrator->solve()) << calibrator->getStatus().message;
  EXPECT_LT(calibrator->getRms(), 0.01);

  // What counts: a point the scanner sees lands on the pixel the camera sees
  // it.
  const PhMatrix4f cameraFromScanner = calibrator->getCameraFromScanner();
  const PhMatrix4f trueCameraFromScanner(scannerFromCamera.inverse());
  for (const Eigen::Vector4f &inScanner :
       {Eigen::Vector4f(1.5f, 0.2f, -0.3f, 1.0f),
        Eigen::Vector4f(2.5f, -0.4f, 0.1f, 1.0f),
        Eigen::Vector4f(4.0f, 0.5f, 0.4f, 1.0f)}) {
    const Eigen::Vector4f truly = trueCameraFromScanner.toEigen() * inScanner;
    const Eigen::Vector4f found = cameraFromScanner.toEigen() * inScanner;
    const PhVector2f wanted =
        lens.project(PhVector3f(truly.x(), truly.y(), truly.z()));
    const PhVector2f got =
        lens.project(PhVector3f(found.x(), found.y(), found.z()));
    EXPECT_LT(std::hypot(got.x() - wanted.x(), got.y() - wanted.y()), 1.5f);
  }

  // Handed to a scene: the node stands for the device frame.
  PhScene3d scene;
  auto cameraNodeOwned = std::make_unique<PhNode3d>("Camera");
  auto *cameraNode = cameraNodeOwned.get();
  cameraNode->transform().setPosition(PhVector3f(0.0f, 1.0f, 0.0f));
  scene.getRootNode()->addChild(std::move(cameraNodeOwned));
  auto cameraComponent = std::make_shared<PhCameraComponent3d>();
  calibrator->getLensCalibrator()->setAppliedTo(cameraComponent->getId());
  cameraNode->addComponent(cameraComponent);
  auto *scannerNode =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Scanner"));
  auto sensor = std::make_shared<PhSensorComponent3d>();
  scannerNode->addComponent(sensor);
  PhPlaceScannerFromCalibratorCommand place(calibrator.get(), sensor.get());
  place.execute();
  const PhMatrix4f mirror = phSensorOpticalToScene();
  const PhMatrix4f deviceInWorld = scannerNode->getWorldMatrix();
  const PhMatrix4f expected(cameraNode->getWorldMatrix() * mirror *
                            PhMatrix4f(deviceFromCameraOptical.inverse()) *
                            mirror);
  for (int r = 0; r < 3; ++r)
    EXPECT_NEAR(deviceInWorld(r, 3), expected(r, 3), 0.01f) << r;
  // And by the road the sensor draws its points: through the node, then seen by
  // the camera, a point lands on the pixel it truly does.
  const Eigen::Matrix4f drawn = deviceInWorld.toEigen() * mirror.toEigen() *
                                scanner->sensor->toDevice().toEigen();
  const Eigen::Matrix4f opticalFromWorld =
      mirror.toEigen() * cameraNode->getWorldMatrix().toEigen().inverse();
  for (const Eigen::Vector4f &inScanner :
       {Eigen::Vector4f(1.5f, 0.2f, -0.3f, 1.0f),
        Eigen::Vector4f(3.0f, -0.4f, 0.1f, 1.0f)}) {
    const Eigen::Vector4f seen = opticalFromWorld * drawn * inScanner;
    const Eigen::Vector4f truly = trueCameraFromScanner.toEigen() * inScanner;
    const PhVector2f got =
        lens.project(PhVector3f(seen.x(), seen.y(), seen.z()));
    const PhVector2f wanted =
        lens.project(PhVector3f(truly.x(), truly.y(), truly.z()));
    EXPECT_LT(std::hypot(got.x() - wanted.x(), got.y() - wanted.y()), 1.5f);
  }
  calibrator->disable();
}

// Point Align with the lens known: places on one flat wall are enough.
TEST_F(PhCvCalibrationRender, PointsOnAWallPlaceACameraOfKnownLens) {
  const PhCameraIntrinsics lens = truthLens();
  PhScene3d scene;
  auto *node =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
  auto camera = std::make_shared<PhCameraComponent3d>();
  node->addComponent(camera);
  camera->setIntrinsics(lens);
  auto align = std::make_shared<PhPointAlignResource>();
  align->setWidth(lens.width);
  align->setHeight(lens.height);

  const PhMatrix4f pose = makePose(0.2f, -0.3f, 0.05f, 0.4f, -0.2f, 3.0f);
  for (const PhVector3f &wall :
       {PhVector3f(-1.0f, 0.5f, 1.0f), PhVector3f(1.0f, 0.5f, 1.0f),
        PhVector3f(1.0f, -0.5f, 1.0f), PhVector3f(-1.0f, -0.5f, 1.0f),
        PhVector3f(0.0f, 0.2f, 1.0f)}) {
    const Eigen::Vector4f seen =
        pose.toEigen() * Eigen::Vector4f(wall.x(), -wall.y(), wall.z(), 1.0f);
    align->setCursor(lens.project(PhVector3f(seen.x(), seen.y(), seen.z())));
    align->setCursorPosition(wall);
    align->addPoint();
  }
  PhPlaceFromPointsCommand place(align.get(), camera.get());
  place.execute();
  EXPECT_NE(align->getStatus().message.find("Placed from 5 points"),
            std::string::npos)
      << align->getStatus().message;
  const PhMatrix4f expected =
      phCameraWorldFromPose(pose, PhMatrix4f::Identity());
  const PhMatrix4f got = node->getWorldMatrix();
  for (int r = 0; r < 3; ++r)
    EXPECT_NEAR(got(r, 3), expected(r, 3), 0.01f) << r;
}

// ── A zoom lens swept on a tripod ──────────────────────────────────────────
namespace {

class FakeEncoder final : public PhSensorSourceResource {
public:
  std::shared_ptr<PhLensEncoderSensor> sensor =
      std::make_shared<PhLensEncoderSensor>("Lens");
  FakeEncoder() { setSensors({sensor}); }
};

// A lens that does all a zoom does: 4x, its centre wandering, its bending going
// from barrel to almost nothing, and the point it sees from sliding 15 cm
// forward.
PhCameraIntrinsics zoomLensAt(float zoom) {
  PhCameraIntrinsics k;
  k.width = 1280;
  k.height = 720;
  k.fx = 900.0f * std::pow(4.0f, zoom);
  k.fy = k.fx * 1.002f;
  k.cx = 645.0f + 18.0f * zoom;
  k.cy = 352.0f - 12.0f * zoom;
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs.fill(0.0f);
  k.coeffs[0] = -0.22f + 0.2f * zoom;
  k.coeffs[1] = 0.05f * (1.0f - zoom);
  return k;
}
float zoomNodalAt(float zoom) { return 0.15f * zoom; }

PhCalibrationBoard wideBoard() {
  PhCalibrationBoard board;
  board.columns = 12;
  board.rows = 8;
  board.spacing = 0.09f;
  board.markerLength = 0.07f;
  return board;
}

struct ZoomSweepRig {
  PhCalibrationServer *server = nullptr;
  std::shared_ptr<PhCalibrationBoardResource> asset;
  std::shared_ptr<PhImage> boardImage;
  std::shared_ptr<FakeCamera> camera = std::make_shared<FakeCamera>();
  std::shared_ptr<FakeEncoder> encoder = std::make_shared<FakeEncoder>();
  std::shared_ptr<PhLensResource> lens = std::make_shared<PhLensResource>();
  std::shared_ptr<PhLensCalibratorResource> known;
  std::shared_ptr<PhZoomSweepCalibratorResource> sweep =
      std::make_shared<PhZoomSweepCalibratorResource>();
  PhMatrix4f pose = makePose(0.4f, -0.5f, 0.05f, 0.0f, 0.0f, 2.6f);

  explicit ZoomSweepRig(PhCalibrationServer *calibration)
      : server(calibration) {
    asset = std::make_shared<PhCalibrationBoardResource>();
    asset->setBoard(wideBoard());
    // Sharp enough for the long end, where it is drawn 2000 pixels across.
    boardImage = softened(*server->drawBoard(asset->getBoard(), 180), 2.0);
    known = solvedLens(zoomLensAt(0.0f));
    known->setLensZoom(0.0f);
    known->setLensFocus(0.5f);
    sweep->setCamera(PhRef<PhSensorSourceResource>(camera));
    sweep->setEncoder(PhRef<PhSensorSourceResource>(encoder));
    sweep->setBoard(PhRef<PhCalibrationBoardResource>(asset));
    sweep->setLensCalibrator(PhRef<PhLensCalibratorResource>(known));
    sweep->setLens(PhRef<PhLensResource>(lens));
    sweep->setRestSeconds(0.0f);
    sweep->setStopSpacing(0.05f);
    sweep->enable();
  }
  ~ZoomSweepRig() { sweep->disable(); }

  // The camera at this ring: nothing moved but the lens.
  std::shared_ptr<PhImage>
  pictureAt(float zoom, const PhMatrix4f &movedBy = PhMatrix4f::Identity()) {
    PhMatrix4f slid = PhMatrix4f::Identity();
    slid(2, 3) = -zoomNodalAt(zoom);
    const PhMatrix4f opticalFromBoard(movedBy.toEigen() * slid.toEigen() *
                                      pose.toEigen());
    return photograph(*boardImage, asset->getBoard(), zoomLensAt(zoom),
                      opticalFromBoard);
  }

  void stopAt(float zoom, const PhMatrix4f &movedBy = PhMatrix4f::Identity()) {
    PhLensEncoderFrame ring;
    ring.zoom = zoom;
    ring.focus = 0.5f;
    encoder->sensor->publish(std::move(ring));
    publishUntilSeen(*camera, *sweep, pictureAt(zoom, movedBy));
  }
};

} // namespace

TEST_F(PhCvCalibrationRender, TurningAZoomRingFillsTheLensTable) {
  ZoomSweepRig rig(server);
  constexpr int kStops = 11;
  for (int i = 0; i < kStops; ++i) {
    const float zoom = static_cast<float>(i) / (kStops - 1);
    rig.stopAt(zoom);
    // Twice: a resting ring is seen before it counts, and the corners of this
    // very picture are what is to be taken.
    rig.stopAt(zoom);
  }
  EXPECT_EQ(rig.sweep->getViewCount(), kStops)
      << rig.sweep->getStatus().message;
  ASSERT_TRUE(rig.sweep->solve()) << rig.sweep->getStatus().message;
  std::cout << rig.sweep->getSolution() << "\n";
  EXPECT_EQ(rig.sweep->getStopsSolved(), kStops);
  EXPECT_EQ(rig.sweep->getStopsLeftOut(), 0);
  EXPECT_EQ(rig.lens->getPointCount(), kStops);

  const PhLensTable table = rig.lens->getTable();
  // What counts: at stops and between them, what a place in the room falls on
  // -- on the board's plane, and a metre nearer, which is where a longer lens
  // and a nearer eye stop looking alike.
  double worstOnBoard = 0.0;
  double worstOffBoard = 0.0;
  double worstFocal = 0.0;
  double worstNodal = 0.0;
  const Eigen::Matrix4f pose = rig.pose.toEigen();
  for (const float zoom :
       {0.0f, 0.1f, 0.25f, 0.5f, 0.55f, 0.75f, 0.85f, 1.0f}) {
    const PhLensState state = table.evaluate(zoom, 0.5f, 0.0f);
    ASSERT_TRUE(state.intrinsics.isValid());
    const PhCameraIntrinsics truth = zoomLensAt(zoom);
    worstFocal = std::max<double>(
        worstFocal, std::abs(state.intrinsics.fx - truth.fx) / truth.fx);
    worstNodal = std::max<double>(
        worstNodal, std::abs(state.nodalOffset - zoomNodalAt(zoom)));
    const auto seenBy = [&](const PhCameraIntrinsics &lens, float nodal,
                            const Eigen::Vector3f &inBase) {
      return lens.project(
          PhVector3f(inBase.x(), inBase.y(), inBase.z() - nodal));
    };
    for (const float x : {-0.3f, 0.0f, 0.3f})
      for (const float y : {-0.2f, 0.0f, 0.2f}) {
        const Eigen::Vector4f board = pose * Eigen::Vector4f(x, y, 0.0f, 1.0f);
        const Eigen::Vector3f on = board.head<3>();
        const PhVector2f wanted = seenBy(truth, zoomNodalAt(zoom), on);
        const PhVector2f got = seenBy(state.intrinsics, state.nodalOffset, on);
        if (wanted.x() < 0.0f || wanted.x() >= 1280.0f || wanted.y() < 0.0f ||
            wanted.y() >= 720.0f)
          continue;
        worstOnBoard =
            std::max<double>(worstOnBoard, std::hypot(wanted.x() - got.x(),
                                                      wanted.y() - got.y()));
        const Eigen::Vector3f nearer = on - Eigen::Vector3f(0, 0, 1.0f);
        const PhVector2f wantedNear = seenBy(truth, zoomNodalAt(zoom), nearer);
        const PhVector2f gotNear =
            seenBy(state.intrinsics, state.nodalOffset, nearer);
        if (wantedNear.x() < 0.0f || wantedNear.x() >= 1280.0f ||
            wantedNear.y() < 0.0f || wantedNear.y() >= 720.0f)
          continue;
        worstOffBoard = std::max<double>(
            worstOffBoard, std::hypot(wantedNear.x() - gotNear.x(),
                                      wantedNear.y() - gotNear.y()));
      }
  }
  std::cout << "focal " << worstFocal * 100.0 << "%, nodal " << worstNodal * 1e3
            << " mm, on the board " << worstOnBoard << " px, a metre nearer "
            << worstOffBoard << " px\n";
  EXPECT_LT(worstOnBoard, 1.5);
  EXPECT_LT(worstOffBoard, 6.0);
  EXPECT_LT(worstFocal, 0.01);
}

// Somebody leaned on the tripod. The stops after it fit nothing, and do not go
// into the table to spoil it.
TEST_F(PhCvCalibrationRender, ASweepLeavesOutStopsWhereTheCameraMoved) {
  ZoomSweepRig rig(server);
  for (const float zoom : {0.0f, 0.2f, 0.4f})
    rig.stopAt(zoom);
  const PhMatrix4f bumped = makePose(0.0f, 0.03f, 0.0f, 0.02f, 0.0f, 0.0f);
  rig.stopAt(0.6f, bumped);
  rig.stopAt(0.8f, bumped);
  ASSERT_EQ(rig.sweep->getViewCount(), 5) << rig.sweep->getStatus().message;
  ASSERT_TRUE(rig.sweep->solve()) << rig.sweep->getStatus().message;
  std::cout << rig.sweep->getSolution() << "\n";
  EXPECT_EQ(rig.sweep->getStopsLeftOut(), 2);
  EXPECT_EQ(rig.lens->getPointCount(), 3);
  EXPECT_NE(rig.sweep->getSolution().find("did the camera"), std::string::npos);
}

TEST_F(PhCvCalibrationRender, ASweepSaysWhatItNeeds) {
  ZoomSweepRig rig(server);
  // Nothing taken yet.
  EXPECT_FALSE(rig.sweep->solve());
  EXPECT_NE(rig.sweep->getStatus().message.find("at least 2"),
            std::string::npos);
  // No stop near where the lens is known.
  rig.stopAt(0.5f);
  rig.stopAt(0.7f);
  EXPECT_FALSE(rig.sweep->solve());
  EXPECT_NE(rig.sweep->getStatus().message.find("take one there"),
            std::string::npos)
      << rig.sweep->getStatus().message;
  // No Lens Calibrator at all.
  rig.sweep->setLensCalibrator({});
  EXPECT_FALSE(rig.sweep->solve());
  EXPECT_NE(rig.sweep->getStatus().message.find("Lens Calibrator"),
            std::string::npos);
  // Stops survive the asset, nested views and all.
  PhZoomSweepCalibratorResource back;
  ASSERT_TRUE(PhReflectionArchive::load(
      &back, back.getTypeInfo(),
      PhReflectionArchive::save(rig.sweep.get(), rig.sweep->getTypeInfo())));
  EXPECT_EQ(back.getViews(), rig.sweep->getViews());
  EXPECT_EQ(back.getViewCount(), 2);
}

// Every pattern, through the same lens: what was found has to be the point it
// says it is, however the board is turned. A grid found the wrong way round
// still solves a lens, so this is the only place that would show it.
namespace {

PhCalibrationBoard patternBoard(PhBoardPattern pattern, int columns, int rows) {
  PhCalibrationBoard board;
  board.pattern = pattern;
  board.columns = columns;
  board.rows = rows;
  board.spacing = 0.03f;
  board.circleDiameter = 0.015f;
  board.markerLength = 0.0225f;
  return board;
}

PhCameraIntrinsics bendingLens() {
  PhCameraIntrinsics k = truthLens();
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {-0.18f, 0.05f, 0.0008f, -0.0006f, 0.0f, 0.0f, 0.0f, 0.0f};
  return k;
}

float worstPointError(const PhBoardDetection &found,
                      const PhCalibrationBoard &board,
                      const PhCameraIntrinsics &k, const PhMatrix4f &pose) {
  float worst = 0.0f;
  for (size_t i = 0; i < found.ids.size(); ++i) {
    const PhVector3f p = board.pointPosition(found.ids[i]);
    const PhVector4f seen(pose * PhVector4f(p.x(), p.y(), p.z(), 1.0f));
    const PhVector2f expected =
        k.project(PhVector3f(seen.x(), seen.y(), seen.z()));
    worst = std::max(worst, std::hypot(expected.x() - found.pixels[i].x(),
                                       expected.y() - found.pixels[i].y()));
  }
  return worst;
}

struct PatternCase {
  const char *name;
  PhCalibrationBoard board;
  float tolerance; // pixels
};

std::vector<PatternCase> patternCases() {
  return {
      {"Chessboard", patternBoard(PhBoardPattern::Chessboard, 11, 8), 0.35f},
      {"Circles", patternBoard(PhBoardPattern::Circles, 9, 6), 0.8f},
      {"AsymmetricCircles",
       patternBoard(PhBoardPattern::AsymmetricCircles, 5, 9), 0.8f},
  };
}

} // namespace

TEST(PhCvBoardPatterns, EveryPointIsThePointItSaysAtAnyTurn) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCameraIntrinsics k = bendingLens();
  for (const PatternCase &c : patternCases()) {
    const auto drawn = provider->drawBoard(c.board, 48);
    ASSERT_NE(drawn, nullptr) << c.name;
    const auto image = softened(*drawn);
    std::vector<float> turns = {0.0f, 0.4f, -0.4f, 0.9f};
    if (c.board.hasWayUp())
      turns.insert(turns.end(), {1.6f, -1.6f, 3.1f, 2.4f, -2.4f});
    for (const float turn : turns) {
      // Rodrigues of a roll, then a tilt.
      const PhMatrix4f roll = makePose(0, 0, turn, 0, 0, 0);
      const PhMatrix4f tilt = makePose(0.3f, -0.25f, 0, 0.02f, -0.01f, 0.55f);
      const PhMatrix4f pose(tilt * roll);
      const auto picture = photograph(*image, c.board, k, pose);
      const PhBoardDetection found = provider->detectBoard(*picture, c.board);
      ASSERT_EQ(static_cast<int>(found.ids.size()), c.board.pointCount())
          << c.name << " at " << turn;
      const float worst = worstPointError(found, c.board, k, pose);
      EXPECT_LT(worst, c.tolerance) << c.name << " at " << turn;
    }
  }
}

// A board that looks the same upside down is taken the way up it is nearest to,
// so a view of it held roughly upright is right, and always the same.
TEST(PhCvBoardPatterns, ABoardWithoutAWayUpIsTakenTheWayUpItIsNearest) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCameraIntrinsics k = truthLens();
  const PhCalibrationBoard even =
      patternBoard(PhBoardPattern::Chessboard, 10, 8);
  EXPECT_FALSE(even.hasWayUp());
  const auto image = softened(*provider->drawBoard(even, 48));
  for (const float turn : {0.0f, 0.5f, -0.5f}) {
    const PhMatrix4f pose(makePose(0.2f, 0.2f, 0, 0, 0, 0.55f) *
                          makePose(0, 0, turn, 0, 0, 0));
    const PhBoardDetection found =
        provider->detectBoard(*photograph(*image, even, k, pose), even);
    ASSERT_EQ(static_cast<int>(found.ids.size()), even.pointCount());
    EXPECT_LT(worstPointError(found, even, k, pose), 0.35f) << turn;
  }
}

// Part of a board without ids is no board at all.
TEST(PhCvBoardPatterns, PartOfABoardWithoutIdsIsNotFound) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCameraIntrinsics k = truthLens();
  for (const PatternCase &c : patternCases()) {
    EXPECT_FALSE(c.board.isFoundInPart());
    const auto image = softened(*provider->drawBoard(c.board, 48));
    const auto picture = photograph(*image, c.board, k,
                                    makePose(0, 0, 0, 0.5f * 0.75f, 0, 0.5f));
    EXPECT_TRUE(provider->detectBoard(*picture, c.board).ids.empty()) << c.name;
  }
}

// A lens from each: the part that the whole of this asks for.
TEST(PhCvBoardPatterns, EveryPatternSolvesTheLens) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCameraIntrinsics truth = bendingLens();
  for (const PatternCase &c : patternCases()) {
    const auto image = softened(*provider->drawBoard(c.board, 48));
    std::vector<PhCalibrationView> views;
    float tilt = 0.35f;
    for (const float v : {0.32f, 0.5f, 0.68f})
      for (const float u : {0.3f, 0.5f, 0.7f}) {
        const PhVector3f at =
            truth.deproject(u * truth.width, v * truth.height, 0.75f);
        for (const float turn : {tilt, -tilt}) {
          const PhMatrix4f pose =
              makePose(turn, -0.7f * turn, 0.1f, at.x(), at.y(), at.z());
          const PhBoardDetection found = provider->detectBoard(
              *photograph(*image, c.board, truth, pose), c.board);
          if (!found.ids.empty())
            views.push_back(viewOf(c.board, found));
        }
        tilt = -tilt;
      }
    ASSERT_GE(views.size(), 12u) << c.name;
    PhIntrinsicsOptions options;
    options.model = PhLensModel::Radial2;
    const PhIntrinsicsSolution solution =
        provider->solveIntrinsics(views, truth.width, truth.height, options);
    ASSERT_TRUE(solution.solved) << c.name << ": " << solution.error;
    const float apart = worstDisagreement(solution.intrinsics, truth, 0.15f);
    EXPECT_LT(solution.rms, 0.5) << c.name;
    EXPECT_LT(apart, 2.0f) << c.name;
    EXPECT_NEAR(solution.intrinsics.fx, truth.fx, 0.01f * truth.fx) << c.name;
  }
}

// A position, which is where a board found the wrong way round would show: the
// camera behind a board held upside down.
TEST(PhCvBoardPatterns, APoseFromAnUpsideDownBoardIsTheRightOne) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCameraIntrinsics k = bendingLens();
  for (const PatternCase &c : patternCases()) {
    if (!c.board.hasWayUp())
      continue;
    const auto image = softened(*provider->drawBoard(c.board, 48));
    const PhMatrix4f pose(makePose(0.25f, 0.2f, 0, 0.02f, 0, 0.55f) *
                          makePose(0, 0, 3.0f, 0, 0, 0));
    const PhBoardDetection found =
        provider->detectBoard(*photograph(*image, c.board, k, pose), c.board);
    ASSERT_EQ(static_cast<int>(found.ids.size()), c.board.pointCount())
        << c.name;
    const PhPoseSolution solved =
        provider->solvePose(k, viewOf(c.board, found));
    ASSERT_TRUE(solved.solved) << c.name;
    EXPECT_NEAR(solved.opticalFromObject(2, 3), pose(2, 3), 0.005f) << c.name;
    EXPECT_NEAR(solved.opticalFromObject(0, 0), pose(0, 0), 0.02f) << c.name;
    EXPECT_NEAR(solved.opticalFromObject(1, 1), pose(1, 1), 0.02f) << c.name;
  }
}

// What a chessboard OpenCV calls 10 x 7, of 24 mm squares, is here. It is what
// had been printed in the older tool this replaces.
TEST(PhCvBoardPatterns, AChessboardCountsItsSquaresNotItsCorners) {
  PhCalibrationBoard board = patternBoard(PhBoardPattern::Chessboard, 11, 8);
  board.spacing = 0.024f;
  EXPECT_EQ(board.pointColumns(), 10);
  EXPECT_EQ(board.pointRows(), 7);
  EXPECT_TRUE(board.hasWayUp());
  auto provider = phCreateCvCalibrationProvider();
  const PhCameraIntrinsics k = truthLens();
  const auto image = softened(*provider->drawBoard(board, 64));
  EXPECT_EQ(image->width(), 13 * 64);
  EXPECT_EQ(image->height(), 10 * 64);
  const PhMatrix4f pose = makePose(0, 0, 0, 0, 0, 0.5f);
  const PhBoardDetection found =
      provider->detectBoard(*photograph(*image, board, k, pose), board);
  ASSERT_EQ(found.ids.size(), 70u);
  // The nearest corner to the top left is the first, at 24 mm steps.
  EXPECT_NEAR(found.pixels[1].x() - found.pixels[0].x(), 900.0f * 0.048f, 0.5f);
  EXPECT_LT(worstPointError(found, board, k, pose), 0.35f);
}

// What a projector throws: light circles on dark. Looked for as what they are,
// and not found by looking for the other kind.
TEST(PhCvBoardPatterns, LightCirclesAreFoundOnDark) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCameraIntrinsics k = bendingLens();
  for (const PhBoardPattern pattern :
       {PhBoardPattern::Circles, PhBoardPattern::AsymmetricCircles}) {
    PhCalibrationBoard board =
        patternBoard(pattern, pattern == PhBoardPattern::Circles ? 9 : 5,
                     pattern == PhBoardPattern::Circles ? 6 : 9);
    board.lightOnDark = true;
    const auto image = provider->drawBoard(board, 48);
    ASSERT_NE(image, nullptr);
    // Between the circles it is dark, and in the middle of the first, light.
    EXPECT_EQ(image->data()[0], 0);
    EXPECT_EQ(image->data()[(24 * image->width() + 24) * 4], 255);

    const PhMatrix4f pose = makePose(0.3f, -0.25f, 0, 0.02f, -0.01f, 0.55f);
    const auto picture = photograph(*softened(*image), board, k, pose);
    const PhBoardDetection found = provider->detectBoard(*picture, board);
    ASSERT_EQ(static_cast<int>(found.ids.size()), board.pointCount());
    EXPECT_LT(worstPointError(found, board, k, pose), 0.8f);
    if (board.hasWayUp()) {
      const PhMatrix4f upsideDown(pose * makePose(0, 0, 3.1f, 0, 0, 0));
      const auto turned = photograph(*softened(*image), board, k, upsideDown);
      const PhBoardDetection again = provider->detectBoard(*turned, board);
      ASSERT_EQ(static_cast<int>(again.ids.size()), board.pointCount());
      EXPECT_LT(worstPointError(again, board, k, upsideDown), 0.8f);
    }
  }
}

// Two boards in one picture are refused only when they would be mixed up.
TEST(PhCvBoardPatterns, TwoPatternsCanShareAPicture) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCalibrationBoard charuco =
      patternBoard(PhBoardPattern::ChArUco, 8, 6);
  const PhCalibrationBoard chess =
      patternBoard(PhBoardPattern::Chessboard, 8, 5);
  EXPECT_FALSE(phBoardsConfusable(charuco, chess));
  PhCalibrationBoard other = chess;
  other.columns = 9;
  EXPECT_TRUE(phBoardsConfusable(chess, other));
  // A ChArUco board is not read as a chessboard, nor the reverse.
  const auto chessImage = softened(*provider->drawBoard(chess, 48));
  const auto charucoImage = softened(*provider->drawBoard(charuco, 48));
  EXPECT_TRUE(provider->detectBoard(*chessImage, charuco).ids.empty());
  EXPECT_TRUE(provider->detectBoard(*charucoImage, chess).ids.empty());
}

// A camera's picture rather than a drawing: out of focus, grainy and flat.
TEST(PhCvBoardPatterns, ABlurredGrainyBoardIsStillFound) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCameraIntrinsics k = bendingLens();
  for (const PatternCase &c : patternCases()) {
    const PhMatrix4f pose(makePose(0.3f, -0.24f, 0, 0.02f, -0.01f, 0.55f) *
                          makePose(0, 0, 0.3f, 0, 0, 0));
    const auto sharp = photograph(*softened(*provider->drawBoard(c.board, 48)),
                                  c.board, k, pose);
    // Grain is what decides it, so one draw of it proves little.
    for (uint64_t draw = 1; draw <= 8; ++draw) {
      cv::setRNGSeed(static_cast<int>(draw));
      cv::Mat picture = PhCv::toMat(*sharp).clone();
      cv::GaussianBlur(picture, picture, cv::Size(), 2.0);
      cv::Mat values;
      picture.convertTo(values, CV_32FC4);
      values = values * 0.35 + cv::Scalar(30, 30, 30, 0);
      cv::Mat grain(values.size(), values.type());
      cv::randn(grain, cv::Scalar::all(0), cv::Scalar(8, 8, 8, 0));
      values += grain;
      values.convertTo(picture, CV_8UC4);
      const PhBoardDetection found =
          provider->detectBoard(*PhCv::toImage(picture), c.board);
      ASSERT_EQ(static_cast<int>(found.ids.size()), c.board.pointCount())
          << c.name << ", draw " << draw;
      EXPECT_LT(worstPointError(found, c.board, k, pose), 1.2f)
          << c.name << ", draw " << draw;
    }
  }
}

// Grain on a white wall is thousands of blobs. Looking for a grid among them
// took seconds a frame, with the live view standing still.
TEST(PhCvBoardPatterns, APictureOfNoBoardIsNotSearchedForLong) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCalibrationBoard board = patternBoard(PhBoardPattern::Circles, 9, 6);
  cv::Mat grain(360, 640, CV_8UC4);
  cv::randu(grain, cv::Scalar::all(0), cv::Scalar::all(255));
  const auto started = std::chrono::steady_clock::now();
  EXPECT_TRUE(provider->detectBoard(*PhCv::toImage(grain), board).ids.empty());
  EXPECT_LT(
      std::chrono::duration<double>(std::chrono::steady_clock::now() - started)
          .count(),
      3.0);
}

// The engine's undistort against OpenCV's, pixel by pixel: the same lens has to
// send every pixel to the same place, for every model.
TEST(PhCvUndistort, AgreesWithOpenCV) {
  cv::Mat picture(360, 640, CV_8UC3);
  cv::randu(picture, cv::Scalar::all(0), cv::Scalar::all(255));
  cv::GaussianBlur(picture, picture, cv::Size(), 3.0);
  // Back to the full range after smoothing, so a pixel off would show.
  cv::normalize(picture, picture, 0, 255, cv::NORM_MINMAX);
  const auto image = PhCv::toImage(picture);

  PhCameraIntrinsics k = bendingLens();
  k = k.resized(640, 360);
  for (const auto coefficients :
       {std::array<float, 8>{-0.18f, 0.05f, 0.0008f, -0.0006f, 0, 0, 0, 0},
        std::array<float, 8>{-0.3f, 0.1f, 0.0005f, 0.0005f, 0.01f, 0.05f, 0.01f,
                             0.0f}}) {
    k.coeffs = coefficients;
    cv::Mat expected;
    cv::undistort(picture, expected, cv::Mat(PhCv::cameraMatrix(k)),
                  PhCv::distortionCoeffs(k));
    PhUndistorter undistorter;
    const auto out = undistorter.apply(*image, k, PhUndistortFit::SameLens);
    ASSERT_NE(out, nullptr);
    double sum = 0.0;
    int worst = 0;
    size_t counted = 0;
    for (int y = 8; y < k.height - 8; ++y)
      for (int x = 8; x < k.width - 8; ++x) {
        const uint8_t *ours = out->data() + (y * k.width + x) * 3;
        const cv::Vec3b theirs = expected.at<cv::Vec3b>(y, x);
        for (int c = 0; c < 3; ++c) {
          const int d = std::abs(static_cast<int>(ours[c]) - theirs[c]);
          sum += d;
          worst = std::max(worst, d);
          ++counted;
        }
      }
    const double mean = sum / static_cast<double>(counted);
    EXPECT_LT(mean, 1.0);
    EXPECT_LE(worst, 8);
  }
}

// Printed, every pattern comes out the size it says: a PDF made into a picture
// at a known resolution, the points found in it and measured, in the middle of
// the sheet.
TEST_F(PhCvCalibrationRender, EveryPatternPrintsTheSizeItSays) {
  if (std::system("pdftoppm -v > /dev/null 2>&1") != 0)
    GTEST_SKIP() << "pdftoppm is not installed";
  auto *server = PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
  ASSERT_NE(server, nullptr);
  const auto folder =
      std::filesystem::temp_directory_path() /
      ("phantom-patterns-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(folder);

  constexpr int kDpi = 200;
  const float pixelsPerMetre = kDpi / 0.0254f;
  for (const PatternCase &c : patternCases()) {
    PhCalibrationBoardResource asset;
    asset.setPattern(c.board.pattern);
    asset.setColumns(c.board.columns);
    asset.setRows(c.board.rows);
    const std::filesystem::path pdf = folder / (std::string(c.name) + ".pdf");
    asset.setExportPath(pdf.string());
    ASSERT_TRUE(asset.exportImage()) << c.name;
    const PhCalibrationBoard board = asset.getBoard();
    ASSERT_TRUE(board.isValid()) << c.name;

    const std::filesystem::path out = folder / c.name;
    const std::string command = "pdftoppm -png -singlefile -r " +
                                std::to_string(kDpi) + " \"" + pdf.string() +
                                "\" \"" + out.string() + "\"";
    ASSERT_EQ(std::system(command.c_str()), 0) << c.name;
    PhImage page((out.string() + ".png").c_str());
    ASSERT_TRUE(page.isValid()) << c.name;

    const PhBoardDetection found = server->detectBoard(page, board);
    ASSERT_EQ(static_cast<int>(found.ids.size()), board.pointCount()) << c.name;
    const PhVector2f middle(0.5f * (page.width() - 1.0f),
                            0.5f * (page.height() - 1.0f));
    for (size_t i = 0; i < found.ids.size(); ++i) {
      const PhVector3f at = board.pointPosition(found.ids[i]);
      EXPECT_NEAR(found.pixels[i].x(), middle.x() + at.x() * pixelsPerMetre,
                  1.5f)
          << c.name << " " << found.ids[i];
      EXPECT_NEAR(found.pixels[i].y(), middle.y() + at.y() * pixelsPerMetre,
                  1.5f)
          << c.name << " " << found.ids[i];
    }
  }
  std::filesystem::remove_all(folder);
}

// A flat surface, moved about in a room with a projector and a camera whose
// truth the test knows: a board printed on it, lit by whatever the Test Pattern
// shows now. Read off the camera, solved by way of the scans.
namespace {

class ScannedRoom final : public PhSensorSourceResource {
public:
  ScannedRoom(std::shared_ptr<PhTestPatternResource> pattern,
              std::shared_ptr<const PhImage> printedImage,
              PhCalibrationBoard printed, PhCameraIntrinsics camera,
              PhCameraIntrinsics projector, PhMatrix4f projectorFromCamera)
      : _pattern(std::move(pattern)), _printedImage(std::move(printedImage)),
        _printed(printed), _camera(camera), _projector(projector),
        _projectorFromCamera(projectorFromCamera) {
    setSensors({sensor});
  }
  ~ScannedRoom() override { stop(); }

  void setSurface(const PhMatrix4f &opticalFromSurface) {
    std::lock_guard lock(_mutex);
    _surface = opticalFromSurface;
  }

  void onEnable() override {
    // A camera with no delay of its own: a picture it was in the middle of when
    // the pattern changed is taken again. PhStructuredLightTest has the delays.
    _thread = std::jthread([this](std::stop_token stop) {
      while (!stop.stop_requested()) {
        const auto shown = _pattern->acquireImage();
        PhCameraFrame frame = photographNow(*shown);
        if (_pattern->acquireImage() == shown)
          sensor->publish(std::move(frame));
      }
    });
  }
  void onDisable() override { stop(); }
  std::shared_ptr<PhCameraSensor> sensor =
      std::make_shared<PhCameraSensor>("Color");

private:
  void stop() {
    if (_thread.joinable()) {
      _thread.request_stop();
      _thread.join();
    }
  }

  PhCameraFrame photographNow(const PhImage &shown) {
    PhMatrix4f surface;
    {
      std::lock_guard lock(_mutex);
      surface = _surface;
    }
    const PhMatrix4f projectorFromSurface(_projectorFromCamera.toEigen() *
                                          surface.toEigen());
    auto image = std::make_shared<PhImage>(_camera.width, _camera.height,
                                           PhPixelFormat::RGBA8);
    const float bx = 0.5f * _printed.width();
    const float by = 0.5f * _printed.height();
    const float sx =
        static_cast<float>(_printedImage->width()) / _printed.width();
    const float sy =
        static_cast<float>(_printedImage->height()) / _printed.height();
    for (int v = 0; v < _camera.height; ++v)
      for (int u = 0; u < _camera.width; ++u) {
        float value = 10.0f;
        PhVector3f place;
        if (phPixelOnPlane(_camera, surface, static_cast<float>(u),
                           static_cast<float>(v), place)) {
          float albedo = 0.85f;
          if (std::abs(place.x()) <= bx && std::abs(place.y()) <= by) {
            const int ix = std::clamp(static_cast<int>((place.x() + bx) * sx),
                                      0, _printedImage->width() - 1);
            const int iy = std::clamp(static_cast<int>((place.y() + by) * sy),
                                      0, _printedImage->height() - 1);
            albedo =
                0.08f + 0.8f *
                            _printedImage->data()[(static_cast<size_t>(iy) *
                                                       _printedImage->width() +
                                                   ix) *
                                                  4] /
                            255.0f;
          }
          const Eigen::Vector4f seen =
              projectorFromSurface.toEigen() *
              Eigen::Vector4f(place.x(), place.y(), 0.0f, 1.0f);
          float light = 0.0f;
          if (seen.z() > 0.0f) {
            const PhVector2f pixel =
                _projector.project(PhVector3f(seen.x(), seen.y(), seen.z()));
            const int px = static_cast<int>(std::lround(pixel.x()));
            const int py = static_cast<int>(std::lround(pixel.y()));
            if (px >= 0 && py >= 0 && px < shown.width() && py < shown.height())
              light =
                  shown.data()[(static_cast<size_t>(py) * shown.width() + px) *
                               4] /
                  255.0f;
          }
          value = 10.0f + albedo * (20.0f + 200.0f * light);
        }
        uint8_t *p =
            image->data() + (static_cast<size_t>(v) * _camera.width + u) * 4;
        p[0] = p[1] = p[2] = static_cast<uint8_t>(value + 0.5f);
        p[3] = 255;
      }
    PhCameraFrame frame;
    frame.image = image;
    return frame;
  }

  std::shared_ptr<PhTestPatternResource> _pattern;
  std::shared_ptr<const PhImage> _printedImage;
  PhCalibrationBoard _printed;
  PhCameraIntrinsics _camera;
  PhCameraIntrinsics _projector;
  PhMatrix4f _projectorFromCamera;
  std::mutex _mutex;
  PhMatrix4f _surface = PhMatrix4f::Identity();
  std::jthread _thread;
};

// A surface tilted so, with its middle where this projector pixel falls at this
// far from the camera.
PhMatrix4f surfaceUnder(const PhCameraIntrinsics &projector,
                        const PhMatrix4f &projectorFromCamera, float u, float v,
                        float depth, float tiltX, float tiltY) {
  const PhVector3f ray = projector.deproject(u, v, depth);
  const Eigen::Vector4f inCamera =
      projectorFromCamera.inverse().toEigen() *
      Eigen::Vector4f(ray.x(), ray.y(), ray.z(), 1.0f);
  return makePose(tiltX, tiltY, 0.05f, inCamera.x(), inCamera.y(),
                  inCamera.z());
}

} // namespace

TEST_F(PhCvCalibrationRender, AProjectorIsCalibratedByScanningIt) {
  PhCameraIntrinsics camera;
  camera.width = 960;
  camera.height = 540;
  camera.fx = camera.fy = 660.0f;
  camera.cx = 479.5f;
  camera.cy = 269.5f;

  PhCameraIntrinsics projector;
  projector.width = 1280;
  projector.height = 800;
  projector.fx = projector.fy = 1500.0f;
  projector.cx = 639.5f;
  projector.cy = 720.0f;
  // Off to one side and turned towards what the camera is looking at, so the
  // two share a wall at about this far.
  PhMatrix4f projectorFromCamera = makePose(0.05f, -0.28f, 0.02f, 0, 0, 0);
  {
    const PhVector3f middle = projector.deproject(640.0f, 400.0f, 1.4f);
    const Eigen::Vector4f turned =
        projectorFromCamera.toEigen() * Eigen::Vector4f(0.0f, 0.0f, 1.4f, 1.0f);
    projectorFromCamera(0, 3) = middle.x() - turned.x();
    projectorFromCamera(1, 3) = middle.y() - turned.y();
    projectorFromCamera(2, 3) = middle.z() - turned.z();
  }

  auto printedAsset = std::make_shared<PhCalibrationBoardResource>();
  PhCalibrationBoard printed = makeBoard();
  printed.spacing = 0.06f;
  printed.markerLength = 0.045f;
  printedAsset->setBoard(printed);
  const std::shared_ptr<const PhImage> printedImage =
      softened(*printedAsset->acquireImage());

  auto pattern = std::make_shared<PhTestPatternResource>();
  pattern->setWidth(projector.width);
  pattern->setHeight(projector.height);
  auto room = std::make_shared<ScannedRoom>(
      pattern, printedImage, printed, camera, projector, projectorFromCamera);
  auto scanner = std::make_shared<PhStructuredLightResource>();
  scanner->setCamera(PhRef<PhSensorSourceResource>(room));
  scanner->setPattern(PhRef<PhTestPatternResource>(pattern));
  scanner->setSettle(0.001f);
  scanner->setFramesPerStep(1);

  auto calibrator = std::make_shared<PhProjectorCalibratorResource>();
  calibrator->setLensCalibrator(
      PhRef<PhLensCalibratorResource>(solvedLens(camera)));
  calibrator->setPrintedBoard(PhRef<PhCalibrationBoardResource>(printedAsset));
  calibrator->setStructuredLight(PhRef<PhStructuredLightResource>(scanner));
  calibrator->enable();

  int taken = 0;
  for (const auto &[u, v, depth, tiltX, tiltY] :
       std::vector<std::tuple<float, float, float, float, float>>{
           {640.0f, 400.0f, 1.3f, 0.3f, 0.25f},
           {380.0f, 260.0f, 1.2f, -0.3f, 0.2f},
           {900.0f, 260.0f, 1.4f, 0.25f, -0.3f},
           {380.0f, 540.0f, 1.45f, -0.25f, -0.25f},
           {900.0f, 540.0f, 1.25f, 0.35f, 0.1f},
           {640.0f, 220.0f, 1.5f, -0.1f, 0.35f}}) {
    const PhMatrix4f surface =
        surfaceUnder(projector, projectorFromCamera, u, v, depth, tiltX, tiltY);
    room->setSurface(surface);
    const PhVector2f middle =
        camera.project(PhVector3f(surface(0, 3), surface(1, 3), surface(2, 3)));
    std::cout << "the board's middle is at " << middle.x() << "," << middle.y()
              << " in the camera\n";
    const int before = calibrator->getViewCount();
    ASSERT_TRUE(calibrator->scanView()) << calibrator->getStatus().message;
    while (scanner->isScanning())
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    taken += calibrator->getViewCount() - before;
    std::cout << calibrator->getStatus().message << "\n";
  }
  EXPECT_GE(taken, 5) << calibrator->getStatus().message;
  ASSERT_TRUE(calibrator->solve()) << calibrator->getStatus().message;
  EXPECT_LT(calibrator->getRms(), 0.5) << calibrator->getStatus().message;

  const PhCameraIntrinsics found = calibrator->getIntrinsics();
  const PhMatrix4f relation = calibrator->getOpticalFromCamera();
  std::cout << "rms " << calibrator->getRms() << " fx " << found.fx << " fy "
            << found.fy << " cx " << found.cx << " cy " << found.cy << " t "
            << relation(0, 3) << " " << relation(1, 3) << " " << relation(2, 3)
            << "\n";
  EXPECT_NEAR(found.fx, projector.fx, projector.fx * 0.003f);
  EXPECT_NEAR(found.fy, projector.fy, projector.fy * 0.003f);
  EXPECT_NEAR(found.cx, projector.cx, 3.0f);
  EXPECT_NEAR(found.cy, projector.cy, 3.0f) << "the lens shift";
  for (int r = 0; r < 3; ++r)
    EXPECT_NEAR(relation(r, 3), projectorFromCamera(r, 3), 0.005f) << r;

  // Saved and opened again it solves the same.
  PhProjectorCalibratorResource back;
  PhReflectionArchive::load(
      &back, back.getTypeInfo(),
      PhReflectionArchive::save(calibrator.get(), calibrator->getTypeInfo()));
  EXPECT_EQ(back.getViews(), calibrator->getViews());
  EXPECT_FALSE(back.getViews().front().scanned.empty());

  calibrator->disable();
}

// A room this test knows the truth of: a curved wall, in a scene as a mesh and
// here as a formula, so what the code finds by casting rays at the mesh is held
// to what the wall really is. A scan of it is the real thing: the pattern
// through a table of which projector pixel each camera pixel sees.
namespace {

constexpr float kWallRadius = 3.0f;
constexpr float kWallHalfTurn = 1.05f; // radians either side of +z
constexpr float kWallHeight = 2.2f;    // from y = 0

// The wall's texture: u along the arc left to right as you face it (+x), v down
// from the top.
PhVector3f wallAt(float u, float v) {
  const float turn = (u - 0.5f) * 2.0f * kWallHalfTurn;
  return PhVector3f(kWallRadius * std::sin(turn), (1.0f - v) * kWallHeight,
                    kWallRadius * std::cos(turn));
}

std::shared_ptr<PhMesh3dResource> wallMesh() {
  constexpr int kAcross = 120;
  constexpr int kDown = 20;
  using Vertex = PhMesh3d::Vertex;
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  for (int row = 0; row <= kDown; ++row)
    for (int column = 0; column <= kAcross; ++column) {
      Vertex vertex{};
      const float u = static_cast<float>(column) / kAcross;
      const float v = static_cast<float>(row) / kDown;
      vertex.position = wallAt(u, v);
      vertex.normal = PhVector3f(0, 0, -1);
      vertex.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
      vertex.texCoord = PhVector2f(u, v);
      vertices.push_back(vertex);
    }
  for (int row = 0; row < kDown; ++row)
    for (int column = 0; column < kAcross; ++column) {
      const uint32_t a = row * (kAcross + 1) + column;
      const uint32_t b = a + 1;
      const uint32_t c = a + kAcross + 1;
      const uint32_t d = c + 1;
      indices.insert(indices.end(), {a, b, c, b, d, c});
    }
  auto geometry = std::make_shared<PhMesh3d>();
  geometry->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(Vertex)),
      static_cast<uint32_t>(vertices.size()));
  geometry->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  return std::make_shared<PhMesh3dResource>(geometry);
}

// Where a ray from inside meets the wall, or nothing.
bool hitWall(const PhVector3f &from, const PhVector3f &along, PhVector3f &hit) {
  const float a = along.x() * along.x() + along.z() * along.z();
  const float b = 2.0f * (from.x() * along.x() + from.z() * along.z());
  const float c =
      from.x() * from.x() + from.z() * from.z() - kWallRadius * kWallRadius;
  const float inside = b * b - 4.0f * a * c;
  if (a <= 0.0f || inside < 0.0f)
    return false;
  const float t = (-b + std::sqrt(inside)) / (2.0f * a);
  if (t <= 0.0f)
    return false;
  hit = PhVector3f(from + t * along);
  return std::abs(std::atan2(hit.x(), hit.z())) <= kWallHalfTurn &&
         hit.y() >= 0.0f && hit.y() <= kWallHeight;
}

// A scene position, through a projector that is at `eye`, to its pixel.
PhVector2f throughProjector(const PhCameraIntrinsics &lens,
                            const PhMatrix4f &eyeInverse, const PhVector3f &p) {
  const PhVector4f local(eyeInverse * PhVector4f(p.x(), p.y(), p.z(), 1.0f));
  return lens.project(PhVector3f(local.x(), -local.y(), local.z()));
}

using RayOf = std::function<bool(float x, float y, PhVector3f &direction)>;

// A camera seeing the wall by the projector's light: a table of which projector
// pixel each sample of each camera pixel falls on, and the pattern read through
// it, a whole picture at a time.
class WallRoom final : public PhSensorSourceResource {
public:
  WallRoom(std::shared_ptr<PhTestPatternResource> pattern, int width,
           int height, PhVector3f origin, const RayOf &ray,
           const PhCameraIntrinsics &projector, const PhMatrix4f &eyeInverse)
      : _pattern(std::move(pattern)), _width(width), _height(height) {
    setSensors({sensor});
    constexpr int kInside = 2;
    _table.resize(static_cast<size_t>(width) * height * kInside * kInside, -1);
    size_t at = 0;
    const int stride = projector.width;
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x)
        for (int sy = 0; sy < kInside; ++sy)
          for (int sx = 0; sx < kInside; ++sx, ++at) {
            PhVector3f along;
            PhVector3f hit;
            if (!ray(x - 0.25f + 0.5f * sx, y - 0.25f + 0.5f * sy, along) ||
                !hitWall(origin, along, hit))
              continue;
            const PhVector4f local(eyeInverse *
                                   PhVector4f(hit.x(), hit.y(), hit.z(), 1.0f));
            if (local.z() <= 0.0f)
              continue;
            const PhVector2f pixel =
                throughProjector(projector, eyeInverse, hit);
            const int px = static_cast<int>(std::lround(pixel.x()));
            const int py = static_cast<int>(std::lround(pixel.y()));
            if (px >= 0 && py >= 0 && px < projector.width &&
                py < projector.height)
              _table[at] = py * stride + px;
          }
  }
  ~WallRoom() override { stop(); }

  void onEnable() override {
    _thread = std::jthread([this](std::stop_token stop) {
      while (!stop.stop_requested()) {
        const auto shown = _pattern->acquireImage();
        auto image =
            std::make_shared<PhImage>(_width, _height, PhPixelFormat::R8);
        uint8_t *out = image->data();
        const uint8_t *in = shown->data();
        size_t at = 0;
        for (int i = 0; i < _width * _height; ++i) {
          int light = 0;
          for (int s = 0; s < 4; ++s, ++at)
            if (_table[at] >= 0)
              light += in[static_cast<size_t>(_table[at]) * 4];
          out[i] = static_cast<uint8_t>(10 + light * 200 / (4 * 255));
        }
        if (_pattern->acquireImage() == shown) {
          PhCameraFrame frame;
          frame.image = image;
          sensor->publish(std::move(frame));
        }
      }
    });
  }
  void onDisable() override { stop(); }

  std::shared_ptr<PhCameraSensor> sensor =
      std::make_shared<PhCameraSensor>("Color");

private:
  void stop() {
    if (_thread.joinable()) {
      _thread.request_stop();
      _thread.join();
    }
  }
  std::shared_ptr<PhTestPatternResource> _pattern;
  int _width;
  int _height;
  std::vector<int> _table;
  std::jthread _thread;
};

struct WallRig {
  PhScene3d scene;
  std::shared_ptr<PhMesh3dResource> mesh = wallMesh();
  PhNode3d *wall = nullptr;
  PhNode3d *projectorNode = nullptr;
  PhProjectorComponent3d *projector = nullptr;
  PhCameraIntrinsics truthLens;
  PhMatrix4f truthEye = PhMatrix4f::Identity();
  PhMatrix4f truthInverse = PhMatrix4f::Identity();
  std::shared_ptr<PhTestPatternResource> pattern =
      std::make_shared<PhTestPatternResource>();
  std::shared_ptr<PhStructuredLightResource> scanner =
      std::make_shared<PhStructuredLightResource>();
  std::shared_ptr<WallRoom> room;

  WallRig() {
    wall = scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Wall"));
    auto meshComponent = std::make_shared<PhMeshComponent3d>();
    meshComponent->setMesh(PhRef<PhMesh3dResource>(mesh));
    wall->addComponent(std::move(meshComponent));

    // The truth: off to one side and above, looking at the wall, the lens
    // shifted as a projector's is.
    truthLens.width = 1280;
    truthLens.height = 800;
    truthLens.fx = truthLens.fy = 1100.0f;
    truthLens.cx = 650.0f;
    truthLens.cy = 620.0f;
    PhTransformf place;
    place.setPosition(PhVector3f(0.5f, 0.6f, -0.3f));
    place.lookAt(PhVector3f(-0.1f, 1.45f, 3.0f));
    truthEye = place.toMatrix();
    truthInverse = PhMatrix4f(truthEye.inverse());

    pattern->setWidth(truthLens.width);
    pattern->setHeight(truthLens.height);
    scanner->setPattern(PhRef<PhTestPatternResource>(pattern));
    scanner->setSettle(0.001f);
    scanner->setFramesPerStep(1);

    // The projector in the scene: its lens is known, and it starts elsewhere.
    projectorNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Projector"));
    auto component = std::make_shared<PhProjectorComponent3d>();
    projector = component.get();
    projectorNode->addComponent(std::move(component));
    projector->setIntrinsics(truthLens);
    projectorNode->transform().setPosition(PhVector3f(-1.0f, 0.2f, 0.4f));
  }

  void scanThrough(int width, int height, const PhVector3f &origin,
                   const RayOf &ray) {
    room = std::make_shared<WallRoom>(pattern, width, height, origin, ray,
                                      truthLens, truthInverse);
    scanner->setCamera(PhRef<PhSensorSourceResource>(room));
    ASSERT_TRUE(scanner->scanAndWait()) << scanner->getStatus().message;
    std::cout << scanner->getStatus().message << "\n";
  }

  // The camera, facing the wall from the middle of the room.
  PhNode3d *scanWithACamera() {
    PhCameraIntrinsics k;
    k.width = 960;
    k.height = 540;
    k.fx = k.fy = 520.0f;
    k.cx = 480.0f;
    k.cy = 270.0f;
    const PhVector3f origin(0.0f, 1.1f, 0.0f);
    scanThrough(k.width, k.height, origin,
                [k](float x, float y, PhVector3f &direction) {
                  const PhVector3f ray = k.deproject(x, y, 1.0f);
                  direction = PhVector3f(ray.x(), -ray.y(), ray.z());
                  return true;
                });
    auto *node =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    node->transform().setPosition(origin);
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setIntrinsics(k);
    node->addComponent(std::move(camera));
    scanner->setScanCamera(node->getId());
    return node;
  }

  // Worst a place on the wall is from where the projector really lights it.
  float worstFromTheTruth() const {
    const PhCameraIntrinsics found = projector->getIntrinsics();
    const PhMatrix4f eyeInverse(projector->getEyeMatrix().inverse());
    float worst = 0.0f;
    for (float v : {0.2f, 0.5f, 0.8f})
      for (float u : {0.35f, 0.5f, 0.65f}) {
        const PhVector3f place = wallAt(u, v);
        const PhVector2f want =
            throughProjector(truthLens, truthInverse, place);
        const PhVector2f got = throughProjector(found, eyeInverse, place);
        worst =
            std::max(worst, std::hypot(want.x() - got.x(), want.y() - got.y()));
      }
    return worst;
  }
};

} // namespace

TEST_F(PhCvCalibrationRender, AProjectorIsPlacedByAScanOfAModel) {
  WallRig rig;
  rig.scanWithACamera();
  const PhVector3f before = rig.projectorNode->transform().position();
  EXPECT_GT(rig.worstFromTheTruth(), 100.0f);

  PhPlaceProjectorFromScanCommand place(rig.scanner.get(), rig.projector);
  place.execute();
  const PhMatrix4f eye = rig.projector->getEyeMatrix();
  const float off =
      std::hypot(eye(0, 3) - rig.truthEye(0, 3), eye(1, 3) - rig.truthEye(1, 3),
                 eye(2, 3) - rig.truthEye(2, 3));
  std::cout << "off by " << off * 1000.0f << " mm, " << rig.worstFromTheTruth()
            << " px\n";
  EXPECT_LT(off, 0.01f);
  EXPECT_LT(rig.worstFromTheTruth(), 0.5f);

  place.undo();
  EXPECT_NEAR((rig.projectorNode->transform().position() - before).norm(), 0.0f,
              1e-5f);
}

// The model is never quite the room: something in it that is not there sends
// its rays to the wrong places. A pose from all of them is wrong, and from
// those that agree is not.
TEST_F(PhCvCalibrationRender, WhatTheModelGetsWrongIsLeftOut) {
  WallRig rig;
  PhNode3d *cameraNode = rig.scanWithACamera();

  auto ball = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(0.45f, 24, 16));
  auto *thing =
      rig.scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Pillar"));
  thing->transform().setPosition(PhVector3f(0.15f, 1.25f, 1.7f));
  auto meshComponent = std::make_shared<PhMeshComponent3d>();
  meshComponent->setMesh(PhRef<PhMesh3dResource>(ball));
  thing->addComponent(std::move(meshComponent));

  const PhScanTrace trace =
      phTraceScan(rig.scene, *cameraNode, rig.scanner->getSamples(), 3000);
  PhCalibrationView view;
  for (const PhScanHit &hit : trace.hits) {
    view.objectPoints.emplace_back(hit.world.x(), -hit.world.y(),
                                   hit.world.z());
    view.imagePoints.push_back(hit.projector);
  }
  const auto worstPixel = [&](const PhMatrix4f &pose) {
    float worst = 0.0f;
    for (float v : {0.2f, 0.8f})
      for (float u : {0.35f, 0.65f}) {
        const PhVector3f p = wallAt(u, v);
        const PhVector4f seen(pose * PhVector4f(p.x(), -p.y(), p.z(), 1.0f));
        const PhVector2f got =
            rig.truthLens.project(PhVector3f(seen.x(), seen.y(), seen.z()));
        const PhVector2f want =
            throughProjector(rig.truthLens, rig.truthInverse, p);
        worst =
            std::max(worst, std::hypot(want.x() - got.x(), want.y() - got.y()));
      }
    return worst;
  };
  const PhPoseSolution everything = server->solvePose(rig.truthLens, view);
  ASSERT_TRUE(everything.solved);
  const PhPoseSolution agreeing =
      server->solvePoseAllowingStrays(rig.truthLens, view);
  ASSERT_TRUE(agreeing.solved) << agreeing.error;
  std::cout << "of " << view.objectPoints.size() << ", " << agreeing.inliers
            << " agree. All: " << worstPixel(everything.opticalFromObject)
            << " px. Agreeing: " << worstPixel(agreeing.opticalFromObject)
            << " px\n";
  EXPECT_GT(worstPixel(everything.opticalFromObject), 5.0f);
  EXPECT_LT(worstPixel(agreeing.opticalFromObject), 1.0f);
  EXPECT_LT(agreeing.inliers, view.objectPoints.size());
}

TEST_F(PhCvCalibrationRender, TheLensCanBeWorkedOutFromAModelWithDepth) {
  WallRig rig;
  rig.scanWithACamera();
  // What it starts out believing is nowhere near.
  PhCameraIntrinsics wrong = rig.truthLens;
  wrong.fx = wrong.fy = 700.0f;
  wrong.cx = 640.0f;
  wrong.cy = 400.0f;
  rig.projector->setIntrinsics(wrong);
  rig.scanner->setScanSolvesLens(true);

  PhPlaceProjectorFromScanCommand place(rig.scanner.get(), rig.projector);
  place.execute();
  const PhCameraIntrinsics found = rig.projector->getIntrinsics();
  std::cout << "fx " << found.fx << " fy " << found.fy << " cx " << found.cx
            << " cy " << found.cy << ", " << rig.worstFromTheTruth() << " px\n";
  EXPECT_NEAR(found.fx, rig.truthLens.fx, 0.02f * rig.truthLens.fx);
  EXPECT_NEAR(found.cy, rig.truthLens.cy, 12.0f);
  EXPECT_LT(rig.worstFromTheTruth(), 1.0f);
  place.undo();
  EXPECT_NEAR(rig.projector->getIntrinsics().fx, 700.0f, 1e-3f);
}

// A flat wall says nothing of a lens: it has to say so, not make one up.
TEST(PhCvBoardPatterns, AFlatWallCannotSayWhatTheLensIs) {
  std::vector<PhVector3f> objects;
  std::vector<PhVector2f> pixels;
  PhCameraIntrinsics k = truthLens();
  for (int y = 0; y < 20; ++y)
    for (int x = 0; x < 30; ++x) {
      const PhVector3f p(0.1f * x - 1.5f, 0.1f * y - 1.0f, 3.0f);
      objects.push_back(p);
      pixels.push_back(k.project(p));
    }
  const PhProjectionSolution solution =
      phSolveProjectionAllowingStrays(objects, pixels, k.width, k.height);
  EXPECT_FALSE(solution.solved);
  EXPECT_FALSE(solution.error.empty());
}

// A 360 degree camera in the middle of the room. Its node can be turned any
// way.
TEST_F(PhCvCalibrationRender, AProjectorIsPlacedThroughA360DegreeCamera) {
  WallRig rig;
  const PhVector3f origin(0.05f, 1.15f, -0.1f);
  // Turned half way round about y, so the middle of its picture faces the wall.
  const float pi = std::numbers::pi_v<float>;
  rig.scanThrough(
      1280, 640, origin, [pi](float x, float y, PhVector3f &direction) {
        const float phi = ((x + 0.5f) / 1280.0f - 0.5f) * 2.0f * pi;
        const float theta = (y + 0.5f) / 640.0f * pi;
        const PhVector3f inNode(-std::sin(theta) * std::sin(phi),
                                std::cos(theta),
                                -std::sin(theta) * std::cos(phi));
        // The node's half turn about y.
        direction = PhVector3f(-inNode.x(), inNode.y(), -inNode.z());
        return true;
      });
  auto *node =
      rig.scene.getRootNode()->addChild(std::make_unique<PhNode3d>("360"));
  node->transform().setPosition(origin);
  node->transform().setRotation(PhQuaternionf(0.0f, 0.0f, 1.0f, 0.0f));
  auto camera = std::make_shared<PhPanoramicCameraComponent3d>();
  camera->setLayout(PhEnvironmentLayout::Equirectangular);
  node->addComponent(std::move(camera));
  rig.scanner->setScanCamera(node->getId());

  PhPlaceProjectorFromScanCommand place(rig.scanner.get(), rig.projector);
  place.execute();
  std::cout << rig.worstFromTheTruth() << " px\n";
  EXPECT_LT(rig.worstFromTheTruth(), 1.5f);
}

// The picture lies on the model by its own texture coordinates, however anyone
// looks at it: each point of the picture has to come out of the projector at
// the pixel that lights that place on the wall.
TEST_F(PhCvCalibrationRender, AWarpIsFittedToAModelsTexture) {
  WallRig rig;
  rig.scanWithACamera();

  PhBakeScanToUvCommand bake(rig.scanner.get(), rig.projector);
  bake.execute();
  const auto points = rig.scanner->getSurfacePoints();
  ASSERT_GT(points.size() / 4, 2000u);

  PhSceneComposite mapping;
  auto *canvas =
      mapping.getRootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  canvas->setSize(PhVector2f(1280.0f, 800.0f));
  auto *layer = canvas->addChild(std::make_unique<PhLayer>("Layer"));
  layer->setSize(PhVector2f(1280.0f, 800.0f));
  auto warp = std::make_shared<PhWarpLayerComponent>();
  auto *warpComponent = warp.get();
  layer->addComponent(std::move(warp));
  rig.scanner->setWarpFit(PhWarpScanFit::ModelUv);

  PhFitWarpToScanCommand fit(rig.scanner.get(), warpComponent);
  fit.execute();
  ASSERT_EQ(warpComponent->getGrid().x(), 17);

  // Compared where the projector lights the wall and the camera sees it.
  float worst = 0.0f;
  int compared = 0;
  const PhWarp2d warped = warpComponent->getWarp();
  for (float s = 0.3f; s <= 0.71f; s += 0.05f)
    for (float t = 0.2f; t <= 0.81f; t += 0.05f) {
      const PhVector3f place = wallAt(s, 1.0f - t);
      const PhVector2f want =
          throughProjector(rig.truthLens, rig.truthInverse, place);
      if (want.x() < 20.0f || want.y() < 20.0f || want.x() > 1260.0f ||
          want.y() > 780.0f)
        continue;
      const PhVector2f at = warped.evaluate(s, t);
      const PhVector2f got(at.x() * 1280.0f - 0.5f,
                           (1.0f - at.y()) * 800.0f - 0.5f);
      worst =
          std::max(worst, std::hypot(want.x() - got.x(), want.y() - got.y()));
      ++compared;
    }
  std::cout << compared << " compared, worst " << worst << " px\n";
  EXPECT_GT(compared, 30);
  EXPECT_LT(worst, 2.0f);

  bake.undo();
  EXPECT_TRUE(rig.scanner->getSurfacePoints().empty());
}

// ── Several cameras, one board ─────────────────────────────────────────────
namespace {

PhCameraIntrinsics smallLens(float shift) {
  PhCameraIntrinsics k;
  k.width = 1280;
  k.height = 720;
  k.fx = 920.0f;
  k.fy = 924.0f;
  k.cx = 644.0f + shift;
  k.cy = 356.0f;
  return k;
}

// Publishes each camera's picture until what was started on another thread
// is done, so that it takes pictures sent after it asked.
void showUntilDone(const std::vector<std::shared_ptr<FakeCamera>> &cameras,
                   const std::vector<std::shared_ptr<PhImage>> &pictures,
                   const std::atomic<bool> &done) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!done && std::chrono::steady_clock::now() < deadline) {
    for (size_t c = 0; c < cameras.size(); ++c) {
      PhCameraFrame frame;
      frame.image = pictures[c];
      cameras[c]->sensor->publish(std::move(frame));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
}

} // namespace

// Three cameras in a row, the third turned away so it never sees the board
// with the first: it is joined through the second. Solved together, each is
// where it is, to a millimetre.
TEST_F(PhCvCalibrationRender, CamerasThatSawABoardTogetherArePlaced) {
  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  boardAsset->setBoard(makeBoard());
  const auto boardImage = softened(*boardAsset->acquireImage());
  const PhCalibrationBoard board = boardAsset->getBoard();

  const std::vector<PhCameraIntrinsics> lenses = {
      smallLens(0.0f), smallLens(-6.0f), smallLens(4.0f)};
  // Optical frame of the first -> each's: the second 32 cm to the right and
  // turned a little right, the third 62 cm along and turned well away.
  const auto standing = [](float x, float y, float z, float yaw) {
    return PhMatrix4f(makePose(0.0f, yaw, 0.0f, x, y, z).inverse());
  };
  const std::vector<PhMatrix4f> truth = {PhMatrix4f::Identity(),
                                         standing(0.32f, 0.01f, 0.0f, 0.25f),
                                         standing(0.62f, 0.02f, 0.05f, 0.85f)};

  std::vector<std::shared_ptr<FakeCamera>> cameras;
  std::vector<std::shared_ptr<PhSensorSourceResource>> devices;
  std::vector<std::shared_ptr<PhLensCalibratorResource>> lensAssets;
  for (const auto &lens : lenses) {
    cameras.push_back(std::make_shared<FakeCamera>());
    devices.push_back(cameras.back());
    lensAssets.push_back(solvedLens(lens));
  }
  auto calibrator = std::make_shared<PhMultiCameraCalibratorResource>();
  calibrator->setCameras(devices);
  calibrator->setLenses(lensAssets);
  calibrator->setBoard(PhRef<PhCalibrationBoardResource>(boardAsset));

  // Where the board is held, in the first camera's frame: where the first
  // two see it, then off to the right where the second and third do.
  const std::vector<PhMatrix4f> places = {
      makePose(-0.35f, 0.0f, 0.01f, 0.19f, -0.07f, 1.04f),
      makePose(0.41f, -0.09f, 0.06f, 0.17f, 0.02f, 1.05f),
      makePose(0.25f, -0.32f, 0.08f, 0.4f, 0.02f, 0.94f),
      makePose(0.23f, 0.44f, -0.16f, 0.29f, 0.06f, 0.92f),
      makePose(-0.32f, 0.28f, -0.08f, 0.37f, -0.02f, 0.94f),
      makePose(-0.09f, 0.2f, -0.12f, 0.39f, -0.04f, 0.97f),
      makePose(0.11f, 0.7f, 0.19f, 1.18f, -0.07f, 1.19f),
      makePose(0.15f, 0.75f, 0.01f, 1.09f, -0.03f, 1.04f),
      makePose(0.28f, 0.89f, -0.1f, 1.22f, 0.07f, 1.1f),
      makePose(-0.1f, 0.47f, 0.09f, 1.18f, 0.03f, 1.06f),
      makePose(0.0f, 0.7f, 0.02f, 1.15f, 0.06f, 1.16f),
      makePose(0.25f, 0.72f, 0.09f, 1.18f, 0.0f, 1.06f)};
  int withFirstAndThird = 0;
  for (const PhMatrix4f &place : places) {
    std::vector<std::shared_ptr<PhImage>> pictures;
    for (size_t c = 0; c < lenses.size(); ++c)
      pictures.push_back(
          photograph(*boardImage, board, lenses[c],
                     PhMatrix4f(truth[c].toEigen() * place.toEigen())));
    std::atomic<bool> done{false};
    ASSERT_TRUE(calibrator->capture([&](bool) { done = true; }));
    showUntilDone(cameras, pictures, done);
    const auto views = calibrator->getViews();
    if (!views.empty() && views.size() > 0 &&
        views.back().cameras.size() == 3 &&
        !views.back().cameras[0].ids.empty() &&
        !views.back().cameras[2].ids.empty())
      ++withFirstAndThird;
  }
  ASSERT_GE(calibrator->getViewCount(), 10) << calibrator->getStatus().message;
  EXPECT_EQ(withFirstAndThird, 0) << "the third should not see with the first";

  ASSERT_TRUE(calibrator->solve()) << calibrator->getStatus().message;
  std::cout << calibrator->getSolution() << "\n";
  EXPECT_LT(calibrator->getRms(), 0.5);
  for (size_t c = 1; c < truth.size(); ++c) {
    const PhMatrix4f found = calibrator->getFromFirst(static_cast<int>(c));
    for (int r = 0; r < 3; ++r)
      EXPECT_NEAR(found(r, 3), truth[c](r, 3), 0.002f) << c << " " << r;
    const Eigen::Matrix3f turn =
        found.toEigen().topLeftCorner<3, 3>() *
        truth[c].toEigen().topLeftCorner<3, 3>().transpose();
    EXPECT_LT(Eigen::AngleAxisf(turn).angle(), 0.002f) << c;
    std::cout << "camera " << c + 1 << ": "
              << (found.toEigen().topRightCorner<3, 1>() -
                  truth[c].toEigen().topRightCorner<3, 1>())
                         .norm() *
                     1000.0f
              << " mm, " << Eigen::AngleAxisf(turn).angle() * 57.2958f
              << " deg off\n";
  }
  ASSERT_EQ(calibrator->getViewErrors().size(),
            static_cast<size_t>(calibrator->getViewCount()));

  // Kept with the project: what was solved comes back.
  auto back = std::make_shared<PhMultiCameraCalibratorResource>();
  PhReflectionArchive::load(
      back.get(), back->getTypeInfo(),
      PhReflectionArchive::save(calibrator.get(), calibrator->getTypeInfo()));
  EXPECT_TRUE(back->hasSolution());
  EXPECT_EQ(back->getViewCount(), calibrator->getViewCount());

  // Handed to a scene: the third camera is put where it is from the first.
  PhScene3d scene;
  std::vector<PhCameraComponent3d *> components;
  std::vector<PhNode3d *> nodes;
  for (size_t c = 0; c < lenses.size(); ++c) {
    auto *node = scene.getRootNode()->addChild(
        std::make_unique<PhNode3d>("Camera " + std::to_string(c + 1)));
    auto component = std::make_shared<PhCameraComponent3d>();
    lensAssets[c]->setAppliedTo(component->getId());
    components.push_back(component.get());
    nodes.push_back(node);
    node->addComponent(std::move(component));
  }
  nodes[0]->transform().setPosition(PhVector3f(1.0f, 1.5f, -2.0f));
  PhPlaceCameraFromGroupCommand place(calibrator.get(), components[2]);
  place.execute();
  const PhMatrix4f mirror = phSensorOpticalToScene();
  const PhMatrix4f relation(nodes[0]->getWorldMatrix().inverse() *
                            nodes[2]->getWorldMatrix());
  const PhMatrix4f expected(mirror * PhMatrix4f(truth[2].inverse()) * mirror);
  for (int r = 0; r < 3; ++r)
    EXPECT_NEAR(relation(r, 3), expected(r, 3), 0.003f) << r;
  place.undo();
  EXPECT_EQ(nodes[2]->transform().position(), PhVector3f::Zero());
  // The first is what the others are placed from.
  PhPlaceCameraFromGroupCommand first(calibrator.get(), components[0]);
  first.execute();
  EXPECT_EQ(nodes[0]->transform().position(), PhVector3f(1.0f, 1.5f, -2.0f));

  // The worst place goes, and it solves again without it.
  const int before = calibrator->getViewCount();
  calibrator->removeWorstView();
  EXPECT_EQ(calibrator->getViewCount(), before - 1);
  EXPECT_TRUE(calibrator->hasSolution());
}

TEST_F(PhCvCalibrationRender, AMultiCameraCalibratorSaysWhatIsMissing) {
  PhMultiCameraCalibratorResource calibrator;
  EXPECT_FALSE(calibrator.captureAndWait());
  EXPECT_NE(calibrator.getStatus().message.find("board"), std::string::npos)
      << calibrator.getStatus().message;
  EXPECT_FALSE(calibrator.solve());
  calibrator.removeWorstView();
  EXPECT_NE(calibrator.getStatus().message.find("Solve first"),
            std::string::npos)
      << calibrator.getStatus().message;
}

// ── Features, two views ────────────────────────────────────────────────────
namespace {

// Blocks of colour scattered on white: what a feature finder holds on to.
std::shared_ptr<PhImage> scatteredTexture(int seed) {
  cv::Mat texture(560, 800, CV_8UC4, cv::Scalar(255, 255, 255, 255));
  std::mt19937 random(static_cast<unsigned>(seed));
  std::uniform_int_distribution<int> x(0, 780), y(0, 540), size(6, 40),
      level(0, 230);
  for (int i = 0; i < 700; ++i) {
    const cv::Point corner(x(random), y(random));
    cv::rectangle(texture, corner,
                  corner + cv::Point(size(random), size(random)),
                  cv::Scalar(level(random), level(random), level(random), 255),
                  cv::FILLED);
  }
  return softened(*PhCv::toImage(texture), 0.8);
}

// Two textured walls at different depths and angles, as a camera at `pose`
// (first camera -> this one) sees them: the nearer where they overlap.
std::shared_ptr<PhImage>
twoWalls(const PhCameraIntrinsics &k, const PhMatrix4f &pose,
         const std::vector<PhMatrix4f> &walls,
         const std::vector<std::shared_ptr<PhImage>> &textures,
         const PhCalibrationBoard &size) {
  std::shared_ptr<PhImage> out;
  for (size_t w = 0; w < walls.size(); ++w) {
    const auto picture = photograph(
        *textures[w], size, k, PhMatrix4f(pose.toEigen() * walls[w].toEigen()));
    if (!out) {
      out = picture;
      continue;
    }
    for (size_t i = 0; i < out->totalBytes(); ++i)
      out->data()[i] = std::min(out->data()[i], picture->data()[i]);
  }
  return out;
}

} // namespace

// Two pictures of a room: matched by how they look, then sorted by the geometry
// they share. What is kept is right by the room's true geometry.
TEST_F(PhCvCalibrationRender, FeaturesMatchedAcrossTwoViewsGiveTheirGeometry) {
  const PhCameraIntrinsics k = truthLens();
  PhCalibrationBoard size;
  size.columns = 10;
  size.rows = 7;
  size.spacing = 0.2f; // a 2 m x 1.4 m wall
  const std::vector<PhMatrix4f> walls = {
      makePose(0.0f, 0.35f, 0.0f, -0.5f, 0.0f, 3.0f),
      makePose(0.05f, -0.4f, 0.02f, 0.7f, 0.1f, 4.0f)};
  const std::vector<std::shared_ptr<PhImage>> textures = {scatteredTexture(1),
                                                          scatteredTexture(2)};
  const PhMatrix4f second = makePose(0.01f, -0.1f, 0.0f, -0.35f, 0.0f, 0.05f);
  const auto first = twoWalls(k, PhMatrix4f::Identity(), walls, textures, size);
  const auto other = twoWalls(k, second, walls, textures, size);

  PhMatchFeaturesNode match;
  match.findInput("first")->setValue(PhVariant(first));
  match.findInput("second")->setValue(PhVariant(other));
  ASSERT_TRUE(match.prepareJob());
  match.runJob();
  match.publishResult();
  ASSERT_EQ(match.findOutput("error")->value().toString(), "");
  const auto matches = match.findOutput("matches")->value().getAs<PhTensor>();
  ASSERT_NE(matches, nullptr);
  EXPECT_NE(match.findOutput("image")->value().getAs<PhImage>(), nullptr);

  PhFundamentalMatrixNode fit;
  fit.findInput("matches")->setValue(PhVariant(matches));
  fit.process();
  ASSERT_EQ(fit.findOutput("error")->value().toString(), "");
  const auto inliers = fit.findOutput("inliers")->value().getAs<PhTensor>();
  ASSERT_NE(inliers, nullptr);

  // The truth: K^-T [t]x R K^-1.
  Eigen::Matrix3f K;
  K << k.fx, 0, k.cx, 0, k.fy, k.cy, 0, 0, 1;
  const Eigen::Matrix4f m = second.toEigen();
  const Eigen::Vector3f t = m.topRightCorner<3, 1>();
  Eigen::Matrix3f cross;
  cross << 0, -t.z(), t.y(), t.z(), 0, -t.x(), -t.y(), t.x(), 0;
  const Eigen::Matrix3f truth =
      K.inverse().transpose() * cross * m.topLeftCorner<3, 3>() * K.inverse();
  int right = 0;
  for (int64_t i = 0; i < inliers->dim(0); ++i) {
    const float *row = inliers->floatData() + 4 * i;
    const Eigen::Vector3f line = truth * Eigen::Vector3f(row[0], row[1], 1.0f);
    const float off =
        std::abs(line.dot(Eigen::Vector3f(row[2], row[3], 1.0f))) /
        std::hypot(line.x(), line.y());
    right += off < 1.5f;
  }
  std::cout << matches->dim(0) << " matched, " << inliers->dim(0) << " kept, "
            << right << " right by the room, "
            << fit.findOutput("rms")->value().toDouble() << " px\n";
  EXPECT_GT(inliers->dim(0), 100);
  EXPECT_GE(right, inliers->dim(0) * 95 / 100);
  EXPECT_FALSE(fit.findOutput("flat")->value().toBool());
}

// Corners of a chessboard drawn in, found to a fraction of a pixel.
TEST(PhCvCornersNode, FindsTheCornersOfAChessboard) {
  constexpr int kCell = 40;
  cv::Mat board(8 * kCell + 80, 10 * kCell + 80, CV_8UC4,
                cv::Scalar(255, 255, 255, 255));
  for (int r = 0; r < 8; ++r)
    for (int c = 0; c < 10; ++c)
      if ((r + c) % 2)
        cv::rectangle(
            board, cv::Point(40 + c * kCell, 40 + r * kCell),
            cv::Point(40 + (c + 1) * kCell - 1, 40 + (r + 1) * kCell - 1),
            cv::Scalar(0, 0, 0, 255), cv::FILLED);
  const auto picture = softened(*PhCv::toImage(board), 1.0);

  for (const auto method :
       {PhCvCornerMethod::Harris, PhCvCornerMethod::ShiTomasi}) {
    PhCvCornersNode node;
    node.setMethod(method);
    node.setMinDistance(10.0f);
    node.findInput("image")->setValue(PhVariant(picture));
    node.process();
    const auto corners = node.findOutput("corners")->value().getAs<PhTensor>();
    ASSERT_NE(corners, nullptr);
    int found = 0;
    double worst = 0.0;
    for (int r = 1; r < 8; ++r)
      for (int c = 1; c < 10; ++c) {
        // The corner between four cells: half a pixel before the next cell's
        // first pixel.
        const float x = 40.0f + c * kCell - 0.5f;
        const float y = 40.0f + r * kCell - 0.5f;
        double nearest = 1e9;
        for (int64_t i = 0; i < corners->dim(0); ++i)
          nearest = std::min<double>(
              nearest, std::hypot(corners->floatData()[3 * i] - x,
                                  corners->floatData()[3 * i + 1] - y));
        if (nearest < 2.0) {
          ++found;
          worst = std::max(worst, nearest);
        }
      }
    std::cout << (method == PhCvCornerMethod::Harris ? "Harris" : "Shi-Tomasi")
              << ": " << found << " of 63 corners, worst " << worst << " px, "
              << corners->dim(0) << " in all\n";
    EXPECT_EQ(found, 63);
    EXPECT_LT(worst, 0.3);
    EXPECT_NE(node.findOutput("image")->value().getAs<PhImage>(), nullptr);
  }

  // A mask, half the picture's size, white on its left: only the corners
  // there (the inner columns 1..4, of the 9) are looked for.
  PhCvCornersNode masked;
  masked.setMinDistance(10.0f);
  auto mask = std::make_shared<PhImage>(
      picture->width() / 2, picture->height() / 2, PhPixelFormat::RGBA8);
  for (int y = 0; y < mask->height(); ++y)
    for (int x = 0; x < mask->width(); ++x) {
      uint8_t *p =
          mask->data() + (static_cast<size_t>(y) * mask->width() + x) * 4;
      p[0] = p[1] = p[2] = x < (40 + 4 * kCell + kCell / 2) / 2 ? 255 : 0;
      p[3] = 255;
    }
  masked.findInput("image")->setValue(PhVariant(picture));
  masked.findInput("mask")->setValue(PhVariant(mask));
  masked.process();
  const auto inside = masked.findOutput("corners")->value().getAs<PhTensor>();
  ASSERT_NE(inside, nullptr);
  for (int64_t i = 0; i < inside->dim(0); ++i)
    EXPECT_LT(inside->floatData()[3 * i], 40.0f + 4 * kCell + kCell / 2);
  int inner = 0;
  for (int r = 1; r < 8; ++r)
    for (int c = 1; c <= 4; ++c)
      for (int64_t i = 0; i < inside->dim(0); ++i)
        if (std::hypot(inside->floatData()[3 * i] - (40.0f + c * kCell - 0.5f),
                       inside->floatData()[3 * i + 1] -
                           (40.0f + r * kCell - 0.5f)) < 0.5) {
          ++inner;
          break;
        }
  EXPECT_EQ(inner, 4 * 7);
}
