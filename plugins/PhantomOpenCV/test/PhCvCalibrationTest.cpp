#include "PhCvCalibration.hpp"
#include "PhCvImage.hpp"
#include <PhApplyCalibrationCommand.hpp>
#include <PhCalibrationBoardComponent3d.hpp>
#include <PhCalibrationBoardResource.hpp>
#include <PhCalibrationServer.hpp>
#include <PhCameraComponent3d.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhLensCalibratorResource.hpp>
#include <PhMesh3dResource.hpp>
#include <PhMeshComponent3d.hpp>
#include <PhMeshRendererComponent3d.hpp>
#include <PhNode3d.hpp>
#include <PhPostProcessChain.hpp>
#include <PhPrimitiveMesh3d.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dRenderer.hpp>
#include <PhSensor.hpp>
#include <PhSensors.hpp>
#include <PhTransform.hpp>
#include <PhUnlitMaterial3dResource.hpp>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <numbers>
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <thread>
#include <vector>

// Calibrating, whole: a board drawn by the provider, seen through a camera
// whose answer is known, found in the picture and solved back to that answer.
// The pictures are made with the engine's own camera model, so solving them
// proves the model and OpenCV agree on what a lens is, as well as the plumbing.
namespace {

PhCalibrationBoard makeBoard() {
  PhCalibrationBoard board;
  board.squaresX = 10;
  board.squaresY = 7;
  board.squareLength = 0.04f;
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
    view.objectPoints.push_back(board.cornerPosition(detection.ids[i]));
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
  ASSERT_EQ(static_cast<int>(detection.ids.size()), board.cornerCount());
  for (size_t i = 0; i < detection.ids.size(); ++i) {
    const PhVector2f expected = k.project(
        board.cornerPosition(detection.ids[i]) + PhVector3f(0.0f, 0.0f, 1.0f));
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
  ASSERT_LT(static_cast<int>(detection.ids.size()), board.cornerCount());
  for (size_t i = 0; i < detection.ids.size(); ++i) {
    const PhVector3f corner = board.cornerPosition(detection.ids[i]);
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

class FakeCamera final : public PhDeviceResource {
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
    server = PhEngine::getInstance().getSubsystem<PhCalibrationServer>();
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
  auto *holder = new PhNode3d("Board");
  scene.getRootNode()->addChild(holder);
  holder->transform().setPosition(PhVector3f(0.5f, 0.0f, 1.0f));
  holder->transform().setRotation(PhQuaternionf(
      PhVector3f(1.0f, 0.0f, 0.0f), std::numbers::pi_v<float> / 2.0f));
  auto marker = std::make_shared<PhCalibrationBoardComponent3d>();
  marker->setBoard(PhSharedRef<PhCalibrationBoardResource>(boardAsset));
  holder->addComponent(marker);

  auto *card = new PhNode3d("Card");
  holder->addChild(card);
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
  material->setBaseColorMap(PhSharedRef<PhTextureResource>(boardAsset));
  auto meshComponent = std::make_shared<PhMeshComponent3d>();
  meshComponent->setMesh(PhSharedRef<PhMesh3dResource>(mesh));
  card->addComponent(std::move(meshComponent));
  auto cardRenderer = std::make_shared<PhMeshRendererComponent3d>();
  cardRenderer->setMaterialAt(0, material);
  card->addComponent(std::move(cardRenderer));

  // The camera looks down at it from where we say, off to the side.
  auto *eye = new PhNode3d("Eye");
  scene.getRootNode()->addChild(eye);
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
  calibrator->setCamera(PhSharedRef<PhDeviceResource>(device));
  calibrator->setBoard(PhSharedRef<PhCalibrationBoardResource>(boardAsset));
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
  ASSERT_GT(calibrator->getCornersInView(), board.cornerCount() / 2)
      << "the board was not found in the rendered picture";

  // Lost, then placed from what it sees.
  eye->transform().setPosition(PhVector3f(5.0f, 5.0f, 5.0f));
  eye->transform().setRotation(PhQuaternionf());
  camera->setCalibrator(PhSharedRef<PhLensCalibratorResource>(calibrator));
  PhPlaceCameraFromBoardCommand place(camera.get());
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
  EXPECT_NEAR(board.squareLength, 0.027f, 1e-6f); // A4 landscape, 10 x 7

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
  ASSERT_EQ(static_cast<int>(found.ids.size()), board.cornerCount());
  const float expected = 27.0f / 25.4f * kDpi;
  for (size_t i = 0; i + 1 < found.ids.size(); ++i)
    if (found.ids[i + 1] == found.ids[i] + 1 &&
        found.ids[i] % (board.squaresX - 1) != board.squaresX - 2)
      EXPECT_NEAR(found.pixels[i + 1].x() - found.pixels[i].x(), expected,
                  0.5f);
  // The whole board end to end, where an error would add up.
  const size_t last = found.ids.size() - 1;
  EXPECT_NEAR(found.pixels[last].x() - found.pixels[0].x(),
              expected * (board.squaresX - 2), 1.0f);
  EXPECT_NEAR(found.pixels[last].y() - found.pixels[0].y(),
              expected * (board.squaresY - 2), 1.0f);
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
  ASSERT_EQ(static_cast<int>(found.ids.size()), board.cornerCount());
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
  auto *holder = new PhNode3d("Board");
  scene.getRootNode()->addChild(holder);
  auto *card = new PhNode3d("Card");
  holder->addChild(card);
  card->transform().setRotation(
      PhQuaternionf(PhVector3f(1.0f, 0.0f, 0.0f),
                    -std::numbers::pi_v<float> / 2.0f) *
      PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f), std::numbers::pi_v<float>));
  auto mesh = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(board.width(), board.height()));
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColorMap(PhSharedRef<PhTextureResource>(boardAsset));
  auto meshComponent = std::make_shared<PhMeshComponent3d>();
  meshComponent->setMesh(PhSharedRef<PhMesh3dResource>(mesh));
  card->addComponent(std::move(meshComponent));
  auto cardRenderer = std::make_shared<PhMeshRendererComponent3d>();
  cardRenderer->setMaterialAt(0, material);
  card->addComponent(std::move(cardRenderer));

  auto *eye = new PhNode3d("Eye");
  scene.getRootNode()->addChild(eye);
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
      const PhVector3f corner = board.cornerPosition(detection.ids[i]);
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
  calibrator->setCamera(PhSharedRef<PhDeviceResource>(device));
  calibrator->setBoard(PhSharedRef<PhCalibrationBoardResource>(boardAsset));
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
  calibrator->setCamera(PhSharedRef<PhDeviceResource>(device));
  calibrator->setBoard(PhSharedRef<PhCalibrationBoardResource>(boardAsset));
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

  ASSERT_TRUE(calibrator->solveAndWait()) << calibrator->getStatus();
  EXPECT_LT(calibrator->getRms(), 0.3);
  EXPECT_LT(worstDisagreement(truth, calibrator->getIntrinsics()), 0.75f);

  // The picture it shows is the camera's, with what it found drawn on.
  auto output = calibrator->find<PhCameraSensor>("Annotated");
  ASSERT_NE(output, nullptr);
  ASSERT_NE(output->latest(), nullptr);
  EXPECT_EQ(output->latest()->image->width(), truth.width);

  PhScene3d scene;
  auto *node = new PhNode3d("Camera");
  scene.getRootNode()->addChild(node);
  auto camera = std::make_shared<PhCameraComponent3d>();
  node->addComponent(camera);
  camera->setCalibrator(PhSharedRef<PhLensCalibratorResource>(calibrator));
  PhApplyLensCalibrationCommand apply(camera.get());
  apply.execute();
  const PhCameraIntrinsics given = camera->getIntrinsics();
  EXPECT_EQ(given.width, truth.width);
  EXPECT_NEAR(given.fx, truth.fx, truth.fx * 0.003f);
  EXPECT_NEAR(given.cx, truth.cx, 2.0f);
  calibrator->disable();
}
