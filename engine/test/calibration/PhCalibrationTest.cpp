#include <PhEngine.hpp>
#include <calibration/PhBoardPrint.hpp>
#include <calibration/PhCalibration.hpp>
#include <calibration/PhCalibrationProvider.hpp>
#include <command/PhCommandServer.hpp>
#include <command/PhReflectedCommand.hpp>
#include <command/calibration/PhApplyCalibrationCommand.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhImage.hpp>
#include <core/PhProviderServer.hpp>
#include <device/sensor/PhSensors.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <resource/calibration/PhCalibrationBoardResource.hpp>
#include <resource/calibration/PhLensCalibratorResource.hpp>
#include <resource/calibration/PhLensResource.hpp>
#include <resource/procedure/PhProcedureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

// The engine's half of calibrating, against a provider that answers from a
// script: what is asked, what is kept, and where the answers go. Whether the
// answers are right is PhantomOpenCV's test, which has a real one.
namespace {

class ScriptedProvider final : public PhCalibrationProvider {
public:
  std::string name() const override { return "scripted"; }

  std::shared_ptr<PhImage> drawBoard(const PhCalibrationBoard &board,
                                     int pixelsPerCell) override {
    return std::make_shared<PhImage>(board.cellsAcross() * pixelsPerCell,
                                     board.cellsDown() * pixelsPerCell,
                                     PhPixelFormat::RGBA8);
  }

  // The red channel of the first pixel says where the board is: 0 is nowhere.
  PhBoardDetection detectBoard(const PhImage &image,
                               const PhCalibrationBoard &board) override {
    PhBoardDetection detection;
    const int where = image.data()[0];
    if (where == 0)
      return detection;
    for (int id = 0; id < board.pointCount(); ++id) {
      detection.ids.push_back(id);
      detection.pixels.emplace_back(
          static_cast<float>(where * 4 + id % 7 * 10),
          static_cast<float>(where * 2 + id / 7 * 10));
    }
    return detection;
  }

  PhIntrinsicsSolution
  solveIntrinsics(const std::vector<PhCalibrationView> &views, int width,
                  int height, const PhIntrinsicsOptions &options) override {
    lastViews = views;
    lastOptions = options;
    PhIntrinsicsSolution solution;
    solution.solved = true;
    solution.rms = 0.25;
    solution.intrinsics = PhCameraIntrinsics::fromFovY(width, height, 0.8f);
    solution.intrinsics.distortion = PhLensDistortion::BrownConrady;
    solution.intrinsics.coeffs[0] = 0.1f;
    // The middle view fits worst.
    solution.viewRms.assign(views.size(), 0.1);
    solution.viewRms[views.size() / 2] = 1.0;
    return solution;
  }

  PhPoseSolution solvePose(const PhCameraIntrinsics &,
                           const PhCalibrationView &) override {
    PhPoseSolution solution;
    solution.solved = true;
    solution.opticalFromObject = pose;
    return solution;
  }

  std::vector<PhCalibrationView> lastViews;
  PhIntrinsicsOptions lastOptions;
  PhMatrix4f pose = PhMatrix4f::Identity();
};

class FakeCamera final : public PhSensorSourceResource {
public:
  FakeCamera() { setSensors({sensor}); }

  // A picture with the board at `where`.
  void show(int where) {
    auto image = std::make_shared<PhImage>(64, 48, PhPixelFormat::RGBA8);
    image->data()[0] = static_cast<uint8_t>(where);
    PhCameraFrame frame;
    frame.image = image;
    sensor->publish(std::move(frame));
  }

  std::shared_ptr<PhCameraSensor> sensor =
      std::make_shared<PhCameraSensor>("Color");
};

template <typename Condition>
bool waitFor(Condition condition, int milliseconds = 5000) {
  const auto end = std::chrono::steady_clock::now() +
                   std::chrono::milliseconds(milliseconds);
  while (std::chrono::steady_clock::now() < end) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return false;
}

class PhCalibrationFixture : public ::testing::Test {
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
      GTEST_SKIP() << "engine init failed";
    server = PhEngine::getInstance().findSubsystem<PhProviderServer>();
    ASSERT_NE(server, nullptr);
    // A plugin's may be here already, and the first registered answers.
    for (const std::string &name :
         server->getNames(std::string(PhCalibrationProvider::kKind)))
      server->remove(PhCalibrationProvider::kKind, name);
    provider = std::make_shared<ScriptedProvider>();
    server->add(provider);

    camera = std::make_shared<FakeCamera>();
    board = std::make_shared<PhCalibrationBoardResource>();
    calibrator = std::make_shared<PhLensCalibratorResource>();
    calibrator->setCamera(PhRef<PhSensorSourceResource>(camera));
    calibrator->setBoard(PhRef<PhCalibrationBoardResource>(board));
  }
  void TearDown() override {
    if (!_ready)
      return;
    if (calibrator && calibrator->getEnableCount() > 0)
      calibrator->disable();
    calibrator.reset();
    server->remove(PhCalibrationProvider::kKind, "scripted");
  }

  // Shows the board at `where` until the calibrator has looked at it.
  void showAndWait(int where) {
    const int corners = where == 0 ? 0 : board->getBoard().pointCount();
    camera->show(where);
    ASSERT_TRUE(waitFor([&] {
      camera->show(where);
      return calibrator->getCornersInView() == corners;
    }));
  }

  int lastShown = 0;
  PhProviderServer *server = nullptr;
  std::shared_ptr<ScriptedProvider> provider;
  std::shared_ptr<FakeCamera> camera;
  std::shared_ptr<PhCalibrationBoardResource> board;
  std::shared_ptr<PhLensCalibratorResource> calibrator;
};

bool PhCalibrationFixture::_ready = false;

} // namespace

TEST(PhCalibrationBoard, CornersRunAlongTheRowsAboutTheMiddle) {
  PhCalibrationBoard board;
  board.columns = 5;
  board.rows = 4;
  board.spacing = 0.1f;
  EXPECT_EQ(board.pointCount(), 12);
  EXPECT_FLOAT_EQ(board.width(), 0.5f);

  // The first is one square in from the top left, y down.
  const PhVector3f first = board.pointPosition(0);
  EXPECT_NEAR(first.x(), -0.15f, 1e-6f);
  EXPECT_NEAR(first.y(), -0.1f, 1e-6f);
  // Row 1 starts after the 4 corners of row 0.
  const PhVector3f next = board.pointPosition(4);
  EXPECT_NEAR(next.x(), -0.15f, 1e-6f);
  EXPECT_NEAR(next.y(), 0.0f, 1e-6f);
  // The middle of the board is the origin.
  const PhVector3f last = board.pointPosition(11);
  EXPECT_NEAR(last.x(), 0.15f, 1e-6f);
  EXPECT_NEAR(last.y(), 0.1f, 1e-6f);
  // On a node, y is up.
  EXPECT_NEAR(phBoardPointInNode(board, 0).y(), 0.1f, 1e-6f);
}

TEST(PhCalibrationBoard, OnlyABoardThatCanExistIsValid) {
  PhCalibrationBoard board;
  EXPECT_TRUE(board.isValid());
  board.markerLength = board.spacing;
  EXPECT_FALSE(board.isValid());
  board = {};
  board.columns = 2;
  EXPECT_FALSE(board.isValid());
  // 100 white squares need a dictionary of at least 100 markers.
  board = {};
  board.columns = 20;
  board.rows = 10;
  board.dictionary = PhArucoDictionary::Dict5x5_50;
  EXPECT_FALSE(board.isValid());
  board.dictionary = PhArucoDictionary::Dict5x5_100;
  EXPECT_TRUE(board.isValid());
}

// The optical and scene frames mirror each other, so a camera's node is not the
// inverse of its pose. The check is what the pose is for: a corner of the board
// has to land on the same pixel either way.
TEST(PhCalibration, ACameraPlacedFromAPoseSeesTheBoardTheSame) {
  PhCalibrationBoard board;
  const PhCameraIntrinsics k = PhCameraIntrinsics::fromFovY(640, 480, 1.0f);

  // Turned about y, tipped about x, a little off to the side; the board's own
  // frame and the optical frame are both right handed.
  const float a = 0.3f, b = -0.2f;
  PhMatrix4f pose = PhMatrix4f::Identity();
  pose.block<3, 3>(0, 0) = (Eigen::AngleAxisf(a, Eigen::Vector3f::UnitY()) *
                            Eigen::AngleAxisf(b, Eigen::Vector3f::UnitX()))
                               .toRotationMatrix();
  pose(0, 3) = 0.1f;
  pose(1, 3) = -0.05f;
  pose(2, 3) = 1.2f;

  // The board node anywhere, turned any way.
  PhMatrix4f boardWorld = PhMatrix4f::Identity();
  boardWorld.block<3, 3>(0, 0) =
      Eigen::AngleAxisf(0.7f, Eigen::Vector3f(1.0f, 2.0f, 3.0f).normalized())
          .toRotationMatrix();
  boardWorld(0, 3) = 3.0f;
  boardWorld(1, 3) = 1.0f;
  boardWorld(2, 3) = -2.0f;

  const PhMatrix4f cameraWorld = phCameraWorldFromPose(pose, boardWorld);
  // Still a rotation: no mirror got through.
  const float determinant = cameraWorld.block<3, 3>(0, 0).determinant();
  EXPECT_NEAR(determinant, 1.0f, 1e-4f);

  const PhMatrix4f toCamera(cameraWorld.inverse());
  for (const int id : {0, 6, 20, 34}) {
    const PhVector3f corner = board.pointPosition(id);
    const PhVector4f optical(
        pose * PhVector4f(corner.x(), corner.y(), corner.z(), 1.0f));
    const PhVector2f expected =
        k.project(PhVector3f(optical.x(), optical.y(), optical.z()));

    const PhVector3f onNode = phBoardPointInNode(board, id);
    const PhVector4f world(
        boardWorld * PhVector4f(onNode.x(), onNode.y(), onNode.z(), 1.0f));
    // A camera node's frame: x right, y up, z forward.
    const PhVector4f local(toCamera * world);
    const PhVector2f pixel =
        k.project(PhVector3f(local.x(), -local.y(), local.z()));
    EXPECT_NEAR(pixel.x(), expected.x(), 1e-2f);
    EXPECT_NEAR(pixel.y(), expected.y(), 1e-2f);
  }
}

TEST(PhBoardPrint, APageGivesSquaresOfWholeMillimetres) {
  PhCalibrationBoard board;
  board.columns = 10;
  board.rows = 7;
  // A4 landscape less 10 mm all round: 277 / 10 and 190 / 7.
  PhCalibrationBoard sized =
      phBoardForPaper(board, PhPaperSize::A4, true, 10.0f);
  EXPECT_NEAR(sized.spacing, 0.027f, 1e-6f);
  EXPECT_NEAR(sized.markerLength, 0.02025f, 1e-6f);
  EXPECT_TRUE(sized.isValid());
  // Portrait, the width decides: 190 / 10.
  sized = phBoardForPaper(board, PhPaperSize::A4, false, 10.0f);
  EXPECT_NEAR(sized.spacing, 0.019f, 1e-6f);
  // Larger paper, larger squares: A2 landscape, 574 / 10 and 400 / 7.
  sized = phBoardForPaper(board, PhPaperSize::A2, true, 10.0f);
  EXPECT_NEAR(sized.spacing, 0.057f, 1e-6f);
  // A margin that leaves nothing is not a board.
  sized = phBoardForPaper(board, PhPaperSize::A4, true, 200.0f);
  EXPECT_FALSE(sized.isValid());
}

TEST(PhBoardPrint, AScreenGivesSquaresOfWholePixels) {
  PhCalibrationBoard board;
  board.columns = 10;
  board.rows = 7;
  EXPECT_EQ(phScreenPixelsPerCell(board, 1920, 1080), 154); // 1080 / 7
  const PhCalibrationBoard sized = phBoardForScreen(board, 1920, 1080, 600.0f);
  EXPECT_NEAR(sized.spacing, 154.0f * 0.6f / 1920.0f, 1e-6f);
}

TEST(PhBoardPrint, ABoardGoesInTheMiddleOfAWhitePage) {
  PhImage image(4, 2, PhPixelFormat::RGBA8);
  image.fill(0, 0, 0, 255);
  const auto page = phBoardOnPage(image, 8, 6);
  ASSERT_EQ(page->width(), 8);
  const auto at = [&](int x, int y) {
    return page->data()[(static_cast<size_t>(y) * 8 + x) * 4];
  };
  EXPECT_EQ(at(0, 0), 255);
  EXPECT_EQ(at(1, 2), 255);
  EXPECT_EQ(at(2, 2), 0);
  EXPECT_EQ(at(5, 3), 0);
  EXPECT_EQ(at(6, 3), 255);
  EXPECT_EQ(at(2, 4), 255);
}

// Its numbers are the whole point: the page is the sheet and the picture on it
// is the board's true size, in points.
TEST(PhBoardPrint, APdfSaysItsSizeInPoints) {
  PhCalibrationBoard board;
  board.columns = 10;
  board.rows = 7;
  board = phBoardForPaper(board, PhPaperSize::A4, true, 10.0f);
  PhImage image(1000, 700, PhPixelFormat::RGBA8);
  image.fill(255, 255, 255, 255);
  const std::string pdf =
      phBoardPdf(image, board, phPaperMillimetres(PhPaperSize::A4, true));
  EXPECT_EQ(pdf.rfind("%PDF-1.4", 0), 0u);
  EXPECT_NE(pdf.find("/MediaBox [0 0 841.89 595.28]"), std::string::npos);
  // 270 mm x 189 mm is 765.354 x 535.748 points.
  EXPECT_NE(pdf.find("q 765.35"), std::string::npos);
  EXPECT_NE(pdf.find("/Width 1000 /Height 700"), std::string::npos);
  EXPECT_NE(pdf.find("27.0 mm"), std::string::npos);
  EXPECT_NE(pdf.find("/Interpolate false"), std::string::npos);
  EXPECT_NE(pdf.find("%%EOF"), std::string::npos);
}

TEST(PhBoardView, DistanceIsOverTheCornersBothSaw) {
  PhBoardView a, b;
  a.ids = {1, 2, 3, 4, 5};
  a.pixels = {0, 0, 10, 0, 20, 0, 30, 0, 40, 0};
  b.ids = {5, 4, 3, 2, 9};
  b.pixels = {40, 3, 30, 3, 20, 3, 10, 3, 500, 500};
  EXPECT_FLOAT_EQ(phBoardViewDistance(a, b), 3.0f);
  b.ids = {5, 7, 8, 9, 10};
  EXPECT_LT(phBoardViewDistance(a, b), 0.0f); // too few in common
}

TEST(PhBoardView, ShapeDistanceIgnoresWhereAndHowBig) {
  PhBoardView a, moved, tilted;
  a.ids = moved.ids = tilted.ids = {1, 2, 3, 4};
  a.pixels = {0, 0, 100, 0, 100, 100, 0, 100};
  // The same square elsewhere and twice the size.
  moved.pixels = {500, 500, 700, 500, 700, 700, 500, 700};
  EXPECT_NEAR(phBoardViewShapeDistance(a, moved), 0.0f, 1e-4f);
  // A keystone: its far side has shrunk, about the same centre.
  tilted.pixels = {10, 0, 90, 0, 110, 100, -10, 100};
  EXPECT_GT(phBoardViewShapeDistance(a, tilted), 5.0f);
  // Barely moved, so only the shape can tell these apart.
  EXPECT_LT(phBoardViewDistance(a, tilted), 11.0f);
}

TEST_F(PhCalibrationFixture, WithNoProviderItSaysWhatIsMissing) {
  server->remove(PhCalibrationProvider::kKind, "scripted");
  EXPECT_FALSE(phCalibrationAvailable());
  const auto solution = phSolveIntrinsics({}, 64, 48, {});
  EXPECT_FALSE(solution.solved);
  EXPECT_NE(solution.error.find("OpenCV"), std::string::npos);
  EXPECT_NE(board->getStatus().message.find("OpenCV"), std::string::npos);
  EXPECT_EQ(board->acquireImage(), nullptr);

  calibrator->enable();
  EXPECT_TRUE(waitFor([&] {
    return calibrator->getStatus().message.find("OpenCV") != std::string::npos;
  }));
  calibrator->disable();
}

TEST_F(PhCalibrationFixture, UnregisteringWaitsForTheQuestionUnderWay) {
  class Slow final : public PhCalibrationProvider {
  public:
    explicit Slow(std::atomic<int> &state) : _state(state) {}
    std::string name() const override { return "slow"; }
    std::shared_ptr<PhImage> drawBoard(const PhCalibrationBoard &,
                                       int) override {
      return nullptr;
    }
    PhBoardDetection detectBoard(const PhImage &,
                                 const PhCalibrationBoard &) override {
      return {};
    }
    PhIntrinsicsSolution solveIntrinsics(const std::vector<PhCalibrationView> &,
                                         int, int,
                                         const PhIntrinsicsOptions &) override {
      _state = 1;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      _state = 2;
      return {};
    }
    PhPoseSolution solvePose(const PhCameraIntrinsics &,
                             const PhCalibrationView &) override {
      return {};
    }

  private:
    std::atomic<int> &_state;
  };

  server->remove(PhCalibrationProvider::kKind, "scripted");
  std::atomic<int> state{0};
  server->add(std::make_shared<Slow>(state));
  std::thread asking([&] { phSolveIntrinsics({}, 1, 1, {}); });
  ASSERT_TRUE(waitFor([&] { return state.load() == 1; }));
  server->remove(PhCalibrationProvider::kKind, "slow");
  EXPECT_EQ(state.load(), 2) << "a plugin's code was taken from under a call";
  asking.join();
}

TEST_F(PhCalibrationFixture, TheBoardIsATextureThatRedrawsWhenItChanges) {
  auto first = board->acquireImage();
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(first->width(), 1000);
  EXPECT_EQ(first->height(), 700);
  EXPECT_EQ(board->acquireImage(), first) << "drawn again for nothing";
  board->setColumns(12);
  auto second = board->acquireImage();
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(second->width(), 1200);
}

TEST_F(PhCalibrationFixture, ItCapturesWhatIsInViewAndSaysWhenItCannot) {
  calibrator->setAutoCapture(false);
  calibrator->enable();

  showAndWait(0);
  EXPECT_FALSE(calibrator->capture());
  EXPECT_NE(calibrator->getStatus().message.find("no board"),
            std::string::npos);

  calibrator->setMinCorners(1000);
  showAndWait(10);
  EXPECT_FALSE(calibrator->capture());
  EXPECT_NE(calibrator->getStatus().message.find("corners"), std::string::npos);
  EXPECT_EQ(calibrator->getViewCount(), 0);

  calibrator->setMinCorners(12);
  EXPECT_TRUE(calibrator->capture());
  EXPECT_EQ(calibrator->getViewCount(), 1);
  EXPECT_GT(calibrator->getCoverage(), 0.0f);

  // What it sees it shows, as a sensor anything can read.
  auto output = calibrator->find<PhCameraSensor>("Annotated");
  ASSERT_NE(output, nullptr);
  EXPECT_TRUE(waitFor([&] { return output->latest() != nullptr; }));
  EXPECT_EQ(output->latest()->image->width(), 64);
}

// Looked at with the detection running: it has moved on by the next picture,
// and what was said about the button just pressed has to outlast that.
TEST_F(PhCalibrationFixture, WhyACaptureFailedStaysUpWhileItKeepsLooking) {
  calibrator->setAutoCapture(false);
  calibrator->enable();
  showAndWait(0);
  EXPECT_FALSE(calibrator->capture());
  const auto output = calibrator->find<PhCameraSensor>("Annotated");
  const uint64_t before = output->frameCount();
  ASSERT_TRUE(waitFor([&] {
    camera->show(0);
    return output->frameCount() > before + 3;
  }));
  EXPECT_NE(calibrator->getStatus().message.find("no board"),
            std::string::npos);
}

TEST_F(PhCalibrationFixture, AutoCaptureTakesAStillBoardOnlyWhereItIsNew) {
  calibrator->enable();
  showAndWait(5);
  // Held still, it is taken once however long it stays.
  ASSERT_TRUE(waitFor([&] {
    camera->show(5);
    return calibrator->getViewCount() == 1;
  }));
  const auto end =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(600);
  while (std::chrono::steady_clock::now() < end) {
    camera->show(5);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_EQ(calibrator->getViewCount(), 1);
  // Somewhere new, it is taken again.
  EXPECT_TRUE(waitFor([&] {
    camera->show(40);
    return calibrator->getViewCount() == 2;
  }));
}

TEST_F(PhCalibrationFixture, SolvingAsksForTheBoardsPointsAndKeepsTheAnswer) {
  calibrator->setAutoCapture(false);
  calibrator->setModel(PhLensModel::Rational);
  calibrator->setFixPrincipalPoint(true);
  calibrator->enable();

  EXPECT_FALSE(calibrator->solveAndWait());
  EXPECT_NE(calibrator->getStatus().message.find("at least"),
            std::string::npos);

  for (const int where : {4, 8, 12}) {
    showAndWait(where);
    ASSERT_TRUE(calibrator->capture());
  }
  EXPECT_TRUE(calibrator->solveAndWait());
  EXPECT_TRUE(calibrator->hasSolution());
  EXPECT_DOUBLE_EQ(calibrator->getRms(), 0.25);
  EXPECT_EQ(calibrator->getIntrinsics().width, 64);
  EXPECT_NE(calibrator->getSolution().find("fx"), std::string::npos);

  ASSERT_EQ(provider->lastViews.size(), 3u);
  EXPECT_TRUE(provider->lastOptions.fixPrincipalPoint);
  EXPECT_EQ(provider->lastOptions.model, PhLensModel::Rational);
  const PhCalibrationBoard description = board->getBoard();
  EXPECT_EQ(provider->lastViews[0].objectPoints[3],
            description.pointPosition(3));

  // The worst of the last solution goes, and it is solved again.
  calibrator->removeWorstView();
  EXPECT_EQ(calibrator->getViewCount(), 2);
  EXPECT_TRUE(waitFor([&] { return !calibrator->isSolving(); }));

  calibrator->clearViews();
  EXPECT_EQ(calibrator->getViewCount(), 0);
  EXPECT_FALSE(calibrator->hasSolution());
}

TEST_F(PhCalibrationFixture, ThePictureChangingSizeIsSaid) {
  calibrator->setAutoCapture(false);
  calibrator->enable();
  showAndWait(10);
  ASSERT_TRUE(calibrator->capture());

  auto image = std::make_shared<PhImage>(128, 96, PhPixelFormat::RGBA8);
  image->data()[0] = 10;
  PhCameraFrame frame;
  frame.image = image;
  camera->sensor->publish(std::move(frame));
  ASSERT_TRUE(waitFor([&] {
    auto latest = calibrator->find<PhCameraSensor>("Annotated")->latest();
    return latest && latest->image->width() == 128;
  }));
  EXPECT_FALSE(calibrator->capture());
  EXPECT_NE(calibrator->getStatus().message.find("128x96"), std::string::npos);
}

// Shot once, solved as often as you like: the views come back with the asset.
TEST_F(PhCalibrationFixture, TheViewsAndTheAnswerAreSavedWithTheAsset) {
  calibrator->setAutoCapture(false);
  calibrator->enable();
  for (const int where : {4, 8, 12}) {
    showAndWait(where);
    ASSERT_TRUE(calibrator->capture());
  }
  ASSERT_TRUE(calibrator->solveAndWait());

  const PhArchive saved =
      PhReflectionArchive::save(calibrator.get(), calibrator->getTypeInfo());
  auto loaded = std::make_shared<PhLensCalibratorResource>();
  ASSERT_TRUE(
      PhReflectionArchive::load(loaded.get(), loaded->getTypeInfo(), saved));
  EXPECT_EQ(loaded->getViews(), calibrator->getViews());
  EXPECT_EQ(loaded->getIntrinsics(), calibrator->getIntrinsics());
  EXPECT_DOUBLE_EQ(loaded->getRms(), 0.25);
  EXPECT_TRUE(loaded->hasSolution());
}

TEST_F(PhCalibrationFixture, ACameraTakesTheLensAndGivesItBack) {
  calibrator->setAutoCapture(false);
  calibrator->enable();
  for (const int where : {4, 8, 12}) {
    showAndWait(where);
    ASSERT_TRUE(calibrator->capture());
  }
  ASSERT_TRUE(calibrator->solveAndWait());

  PhScene3d scene;
  auto *node =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
  auto component = std::make_shared<PhCameraComponent3d>();
  node->addComponent(component);
  component->setResolution({1920, 1080});
  component->setFieldOfView(40.0f);
  PhApplyLensCalibrationCommand apply(calibrator.get(), component.get());
  apply.execute();
  EXPECT_EQ(component->getResolution(), PhVector2i(64, 48));
  EXPECT_NEAR(component->getIntrinsics().fy, calibrator->getIntrinsics().fy,
              1e-2f);
  apply.undo();
  EXPECT_EQ(component->getResolution(), PhVector2i(1920, 1080));
  EXPECT_FLOAT_EQ(component->getFieldOfView(), 40.0f);
}

// The calibrator is a procedure: its steps say where it is, and its last step's
// commands are made by name from {procedure, target} and remember the camera.
TEST_F(PhCalibrationFixture, AProcedureGoesStepByStepAndRemembersItsCamera) {
  auto stateOf = [&](const std::string &name) {
    for (const PhProcedureStep &step : calibrator->getSteps())
      if (step.name == name)
        return step.state;
    ADD_FAILURE() << "no step " << name;
    return PhProcedureState::NotReady;
  };
  calibrator->setAutoCapture(false);
  EXPECT_EQ(stateOf("setup"), PhProcedureState::Done);
  EXPECT_EQ(stateOf("capture"), PhProcedureState::Ready);
  EXPECT_EQ(stateOf("solve"), PhProcedureState::NotReady);
  EXPECT_EQ(stateOf("apply"), PhProcedureState::NotReady);

  calibrator->enable();
  for (const int where : {4, 8, 12}) {
    showAndWait(where);
    ASSERT_TRUE(calibrator->capture());
  }
  EXPECT_EQ(stateOf("solve"), PhProcedureState::Ready);
  ASSERT_TRUE(calibrator->solveAndWait());
  EXPECT_EQ(stateOf("solve"), PhProcedureState::Done);
  EXPECT_EQ(stateOf("apply"), PhProcedureState::Ready);

  const auto steps = calibrator->getSteps();
  const PhProcedureStep &apply = steps.back();
  EXPECT_EQ(apply.targetType, "CameraComponent3d");
  ASSERT_FALSE(apply.commands.empty());

  PhScene3d scene;
  auto *node =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
  auto component = std::make_shared<PhCameraComponent3d>();
  node->addComponent(component);
  component->setResolution({1920, 1080});

  // By name, as the editor's step and command_execute make it.
  std::string why;
  auto made = phCreateCommand(
      "ApplyLensCalibrationCommand",
      PhArchive::object({{"args", PhArchive::array({calibrator->getId(),
                                                    component->getId()})}}),
      &why);
  ASSERT_TRUE(made) << why;
  made->execute();
  EXPECT_EQ(component->getResolution(), PhVector2i(64, 48));
  EXPECT_EQ(calibrator->getAppliedTo(), component->getId());
  made->undo();
  EXPECT_EQ(component->getResolution(), PhVector2i(1920, 1080));
  EXPECT_TRUE(calibrator->getAppliedTo().empty());

  // Nothing in the camera says which calibrator: the scene never names a tool.
  EXPECT_EQ(component->getTypeInfo()->getProperty("calibrator"), nullptr);
}

TEST_F(PhCalibrationFixture, ASolutionJoinsALensAtItsPosition) {
  calibrator->setAutoCapture(false);
  // Nothing to add to yet, then nothing to add.
  EXPECT_FALSE(calibrator->addToLens());
  EXPECT_NE(calibrator->getStatus().message.find("lens"), std::string::npos);
  auto lens = std::make_shared<PhLensResource>();
  calibrator->setLens(PhRef<PhLensResource>(lens));
  EXPECT_FALSE(calibrator->addToLens());
  EXPECT_NE(calibrator->getStatus().message.find("Solve"), std::string::npos);

  calibrator->enable();
  for (const int where : {4, 8, 12}) {
    showAndWait(where);
    ASSERT_TRUE(calibrator->capture());
  }
  ASSERT_TRUE(calibrator->solveAndWait());
  calibrator->setLensZoom(0.25f);
  calibrator->setLensFocus(0.75f);
  EXPECT_TRUE(calibrator->addToLens());
  ASSERT_EQ(lens->getPointCount(), 1);
  EXPECT_FLOAT_EQ(lens->getPoints()[0].zoom, 0.25f);
  EXPECT_FLOAT_EQ(lens->getPoints()[0].focus, 0.75f);
  EXPECT_EQ(lens->intrinsicsAt(0.25f, 0.75f).distortion,
            PhLensDistortion::BrownConrady);
  EXPECT_NEAR(lens->intrinsicsAt(0.25f, 0.75f).fy,
              calibrator->getIntrinsics().fy, 1e-2f);

  // Saying where it was measured is what matters: another position, another
  // point.
  calibrator->setLensZoom(0.5f);
  EXPECT_TRUE(calibrator->addToLens());
  EXPECT_EQ(lens->getPointCount(), 2);
}

TEST_F(PhCalibrationFixture, ACameraIsPlacedFromTheBoardAndPutBack) {
  calibrator->setAutoCapture(false);
  calibrator->enable();
  showAndWait(10);
  provider->pose(2, 3) = 2.0f; // the board 2 m in front

  PhScene3d scene;
  auto *node =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
  node->transform().setPosition(PhVector3f(9.0f, 9.0f, 9.0f));
  auto component = std::make_shared<PhCameraComponent3d>();
  node->addComponent(component);
  PhPlaceCameraFromBoardCommand place(calibrator.get(), component.get());
  place.execute();
  // No board in the scene: it stands at the origin, so the camera is 2 m
  // behind it along -z.
  EXPECT_NEAR(node->getWorldMatrix()(2, 3), -2.0f, 1e-5f);
  EXPECT_NEAR(node->getWorldMatrix()(0, 3), 0.0f, 1e-5f);
  place.undo();
  EXPECT_NEAR(node->getWorldMatrix()(0, 3), 9.0f, 1e-5f);
  place.execute();
  EXPECT_NEAR(node->getWorldMatrix()(2, 3), -2.0f, 1e-5f);
}

TEST_F(PhCalibrationFixture, WithNoBoardInViewACameraStaysPut) {
  calibrator->enable();
  showAndWait(0);
  PhScene3d scene;
  auto *node =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
  node->transform().setPosition(PhVector3f(1.0f, 2.0f, 3.0f));
  auto component = std::make_shared<PhCameraComponent3d>();
  node->addComponent(component);
  PhPlaceCameraFromBoardCommand place(calibrator.get(), component.get());
  place.execute();
  EXPECT_NEAR(node->getWorldMatrix()(0, 3), 1.0f, 1e-5f);
  place.undo();
  EXPECT_NEAR(node->getWorldMatrix()(0, 3), 1.0f, 1e-5f);
}

// Every pattern says where its points are from one place, and the sizes that
// follow from a sheet or a screen count what the pattern needs around it.
TEST(PhCalibrationBoard, EachPatternLaysOutItsPoints) {
  PhCalibrationBoard board;
  board.columns = 11;
  board.rows = 8;
  board.spacing = 0.024f;

  // Named by its inner corners elsewhere, 10 x 7.
  board.pattern = PhBoardPattern::Chessboard;
  EXPECT_EQ(board.pointColumns(), 10);
  EXPECT_EQ(board.pointRows(), 7);
  EXPECT_EQ(board.pointCount(), 70);
  EXPECT_EQ(board.cellsAcross(), 13); // a square of white each side
  EXPECT_EQ(board.cellsDown(), 10);
  // The corner between the first four squares.
  EXPECT_NEAR(board.pointPosition(0).x(), -4.5f * 0.024f, 1e-6f);
  EXPECT_NEAR(board.pointPosition(0).y(), -3.0f * 0.024f, 1e-6f);
  EXPECT_NEAR(board.pointPosition(69).x(), 4.5f * 0.024f, 1e-6f);
  EXPECT_NEAR(board.pointPosition(69).y(), 3.0f * 0.024f, 1e-6f);

  board.pattern = PhBoardPattern::Circles;
  EXPECT_EQ(board.pointCount(), 88);
  EXPECT_EQ(board.cellsAcross(), 11);
  EXPECT_NEAR(board.pointPosition(0).x(), -5.0f * 0.024f, 1e-6f);
  EXPECT_NEAR(board.pointPosition(1).x() - board.pointPosition(0).x(), 0.024f,
              1e-6f);
  EXPECT_NEAR(board.pointPosition(87).y(), 3.5f * 0.024f, 1e-6f);

  // Every other row shifted a step, with the circles of a row two steps apart.
  board.pattern = PhBoardPattern::AsymmetricCircles;
  board.columns = 4;
  board.rows = 11;
  EXPECT_EQ(board.pointCount(), 44);
  EXPECT_EQ(board.cellsAcross(), 8);
  EXPECT_NEAR(board.pointPosition(1).x() - board.pointPosition(0).x(),
              2.0f * 0.024f, 1e-6f);
  EXPECT_NEAR(board.pointPosition(4).x() - board.pointPosition(0).x(), 0.024f,
              1e-6f);
  EXPECT_NEAR(board.pointPosition(4).y() - board.pointPosition(0).y(), 0.024f,
              1e-6f);
  // Symmetric about the middle overall, as a picture of it has to be.
  EXPECT_NEAR(board.pointPosition(0).x(), -3.5f * 0.024f, 1e-6f);
  EXPECT_NEAR(board.pointPosition(7).x(), 3.5f * 0.024f, 1e-6f);
}

TEST(PhCalibrationBoard, SaysWhichWayUpItHasAndWhenItCannotExist) {
  PhCalibrationBoard board;
  board.columns = 11;
  board.rows = 8;
  EXPECT_TRUE(board.hasWayUp());
  EXPECT_TRUE(board.isFoundInPart());

  board.pattern = PhBoardPattern::Chessboard;
  EXPECT_TRUE(board.isValid());
  EXPECT_TRUE(board.hasWayUp());
  EXPECT_FALSE(board.isFoundInPart());
  board.columns = 10;
  EXPECT_TRUE(board.isValid());
  EXPECT_FALSE(board.hasWayUp()); // half a turn keeps the colours
  board.rows = 10;
  EXPECT_FALSE(board.isValid()); // and a quarter turn keeps the shape

  board.pattern = PhBoardPattern::Circles;
  board.rows = 7;
  EXPECT_TRUE(board.isValid());
  EXPECT_FALSE(board.hasWayUp());
  board.circleDiameter = board.spacing;
  EXPECT_FALSE(board.isValid());
  board.circleDiameter = 0.5f * board.spacing;

  board.pattern = PhBoardPattern::AsymmetricCircles;
  board.columns = 4;
  board.rows = 11;
  EXPECT_TRUE(board.hasWayUp());
  board.rows = 10;
  EXPECT_FALSE(board.hasWayUp());
  board.columns = 10;
  EXPECT_TRUE(board.isValid()); // as many across as down, and still not square
}

TEST(PhCalibrationBoard, ASheetCountsWhatThePatternNeedsAroundIt) {
  PhCalibrationBoard board;
  board.columns = 11;
  board.rows = 8;
  board.pattern = PhBoardPattern::Chessboard;
  // A4 landscape, 277 x 190 inside the margins: 13 x 10 cells, so 19 mm.
  const PhCalibrationBoard chess =
      phBoardForPaper(board, PhPaperSize::A4, true, 10.0f);
  EXPECT_NEAR(chess.spacing, 0.019f, 1e-6f);
  EXPECT_NEAR(chess.width(), 0.247f, 1e-5f);

  board.pattern = PhBoardPattern::AsymmetricCircles;
  board.columns = 4;
  board.rows = 11;
  // 8 x 11 cells: 17 mm, and circles half of that.
  const PhCalibrationBoard circles =
      phBoardForPaper(board, PhPaperSize::A4, true, 10.0f);
  EXPECT_NEAR(circles.spacing, 0.017f, 1e-6f);
  EXPECT_NEAR(circles.circleDiameter, 0.0085f, 1e-6f);
  EXPECT_TRUE(circles.isValid());

  const PhCalibrationBoard screen = phBoardForScreen(board, 1920, 1080, 600.0f);
  EXPECT_EQ(phScreenPixelsPerCell(screen, 1920, 1080), 98); // 1080 / 11
  EXPECT_NEAR(screen.spacing, 98.0f * 0.6f / 1920.0f, 1e-6f);
}

TEST_F(PhCalibrationFixture, AProjectedPointIsWhereTheScreenShowsIt) {
  board->setPattern(PhBoardPattern::Chessboard);
  board->setColumns(11);
  board->setRows(8);
  board->setSizing(PhCalibrationBoardSizing::Screen);
  board->setScreenWidth(1920);
  board->setScreenHeight(1080);
  const PhCalibrationBoard description = board->getBoard();
  const int cell = phScreenPixelsPerCell(description, 1920, 1080);
  ASSERT_EQ(cell, 108); // 10 cells down
  PhVector2f pixel;
  ASSERT_TRUE(board->screenPixelOfPoint(0, pixel));
  const int left = (1920 - 13 * cell) / 2;
  EXPECT_FLOAT_EQ(pixel.x(), static_cast<float>(left + 2 * cell) - 0.5f);
  EXPECT_FLOAT_EQ(pixel.y(), static_cast<float>(2 * cell) - 0.5f);
  EXPECT_FALSE(board->screenPixelOfPoint(70, pixel));
}

TEST(PhCalibrationBoardAsset, ItsPatternSurvivesAnAsset) {
  PhCalibrationBoardResource asset;
  asset.setPattern(PhBoardPattern::AsymmetricCircles);
  asset.setColumns(4);
  asset.setRows(11);
  asset.setSizing(PhCalibrationBoardSizing::Custom);
  asset.setSpacing(0.02f);
  asset.setCircleDiameter(0.012f);
  PhCalibrationBoardResource back;
  PhReflectionArchive::load(
      &back, back.getTypeInfo(),
      PhReflectionArchive::save(&asset, asset.getTypeInfo()));
  EXPECT_EQ(back.getBoard(), asset.getBoard());
  EXPECT_EQ(back.getBoard().pattern, PhBoardPattern::AsymmetricCircles);
  EXPECT_FLOAT_EQ(back.getBoard().circleDiameter, 0.012f);
}

// With the toggle on the picture is the straight one, and the lens it comes
// with says so. Off, or with nothing solved, it is the annotated one.
TEST_F(PhCalibrationFixture, ShowsTheStraightPictureOnceSolvedWhenAsked) {
  calibrator->enable();
  calibrator->setShowUndistorted(true);
  const auto output = calibrator->find<PhCameraSensor>("Annotated");
  showAndWait(0);
  ASSERT_TRUE(waitFor([&] {
    camera->show(0);
    const auto frame = output->latest();
    return frame && frame->image;
  }));
  EXPECT_FALSE(output->latest()->intrinsics.isValid()); // nothing solved yet

  PhCameraIntrinsics lens = PhCameraIntrinsics::fromFovY(64, 48, 0.8f);
  lens.distortion = PhLensDistortion::BrownConrady;
  lens.coeffs[0] = -0.2f;
  calibrator->setIntrinsics(lens);
  EXPECT_TRUE(waitFor([&] {
    camera->show(0);
    const auto frame = output->latest();
    return frame && frame->intrinsics.isValid() &&
           frame->intrinsics.distortion == PhLensDistortion::None;
  }));
  const auto straight = output->latest();
  ASSERT_NE(straight->image, nullptr);
  EXPECT_EQ(straight->image->width(), 64);

  calibrator->setShowUndistorted(false);
  EXPECT_TRUE(waitFor([&] {
    camera->show(0);
    return !output->latest()->intrinsics.isValid();
  }));
}
