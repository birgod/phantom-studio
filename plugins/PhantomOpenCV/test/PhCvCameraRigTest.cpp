#include <PhEngine.hpp>
#include <calibration/PhCalibrationProvider.hpp>
#include <calibration/PhCameraRig.hpp>
#include <core/PhImage.hpp>
#include <core/PhProviderServer.hpp>
#include <cv/PhPanoramaStitcher.hpp>
#include <device/sensor/PhSensor.hpp>
#include <device/sensor/PhSensors.hpp>
#include <media/PhMediaPlayback.hpp>
#include <os/PhParallel.hpp>
#include <resource/calibration/PhCalibrationBoardResource.hpp>
#include <resource/calibration/PhLensCalibratorResource.hpp>
#include <resource/device/PhCameraRigResource.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include <video/PhVideoFrame.hpp>
#include "PhCvCalibration.hpp"
#include "PhCvImage.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <numbers>
#include <random>
#include <thread>

#include <gtest/gtest.h>
#include <opencv2/imgproc.hpp>

// A rig, whole: cameras that only send pictures, of a world known everywhere,
// through the asset and OpenCV, and what comes out held against that world.
namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// Something with detail everywhere that does not repeat, as a picture of all
// around, the middle ahead, the right to the right, the top above. Directions
// are the rig's: x right, y down, z forward.
class World {
public:
  explicit World(uint32_t seed = 21) {
    _picture = cv::Mat(2048, 4096, CV_8UC3, cv::Scalar(70, 90, 110));
    std::mt19937 random(seed);
    std::uniform_int_distribution<int> x(0, _picture.cols - 1);
    std::uniform_int_distribution<int> y(0, _picture.rows - 1);
    std::uniform_int_distribution<int> size(6, 70);
    std::uniform_int_distribution<int> colour(25, 225);
    for (int i = 0; i < 9000; ++i) {
      const cv::Scalar paint(colour(random), colour(random), colour(random));
      const cv::Point at(x(random), y(random));
      if (i % 2 == 0)
        cv::rectangle(_picture, at, at + cv::Point(size(random), size(random)),
                      paint, cv::FILLED, cv::LINE_AA);
      else
        cv::circle(_picture, at, size(random) / 2, paint, cv::FILLED,
                   cv::LINE_AA);
    }
    cv::GaussianBlur(_picture, _picture, cv::Size(), 1.2);
  }

  void colourAt(const Eigen::Vector3f &direction, uint8_t rgb[3]) const {
    const Eigen::Vector3f d = direction.normalized();
    const float longitude = std::atan2(d.x(), d.z());
    const float latitude = std::asin(std::clamp(-d.y(), -1.0f, 1.0f));
    const float px = (longitude / (2.0f * kPi) + 0.5f) * _picture.cols - 0.5f;
    const float py = (0.5f - latitude / kPi) * _picture.rows - 0.5f;
    const int x0 = static_cast<int>(std::floor(px));
    const int y0 =
        std::clamp(static_cast<int>(std::floor(py)), 0, _picture.rows - 2);
    const float fx = px - static_cast<float>(x0);
    const float fy = std::clamp(py - static_cast<float>(y0), 0.0f, 1.0f);
    const auto wrap = [&](int value) {
      return (value + _picture.cols) % _picture.cols;
    };
    const cv::Vec3b &a = _picture.at<cv::Vec3b>(y0, wrap(x0));
    const cv::Vec3b &b = _picture.at<cv::Vec3b>(y0, wrap(x0 + 1));
    const cv::Vec3b &c = _picture.at<cv::Vec3b>(y0 + 1, wrap(x0));
    const cv::Vec3b &e = _picture.at<cv::Vec3b>(y0 + 1, wrap(x0 + 1));
    for (int i = 0; i < 3; ++i)
      rgb[i] =
          static_cast<uint8_t>((a[i] * (1.0f - fx) + b[i] * fx) * (1.0f - fy) +
                               (c[i] * (1.0f - fx) + e[i] * fx) * fy + 0.5f);
  }

private:
  cv::Mat _picture;
};

const World &theWorld() {
  static const World world;
  return world;
}

PhQuaternionf turned(float yawDegrees, float pitchDegrees) {
  return PhQuaternionf(Eigen::Quaternionf(
      Eigen::AngleAxisf(yawDegrees * kPi / 180.0f, Eigen::Vector3f::UnitY()) *
      Eigen::AngleAxisf(pitchDegrees * kPi / 180.0f,
                        Eigen::Vector3f::UnitX())));
}

std::vector<PhQuaternionf> ringOfEight() {
  std::vector<PhQuaternionf> rotations;
  for (int i = 0; i < 7; ++i)
    rotations.push_back(turned(360.0f * i / 7.0f, 0.0f));
  rotations.push_back(turned(0.0f, -60.0f));
  return rotations;
}

PhCameraIntrinsics barrel() {
  PhCameraIntrinsics lens;
  lens.width = 800;
  lens.height = 600;
  lens.fx = 400.0f;
  lens.fy = 400.0f;
  lens.cx = 399.5f;
  lens.cy = 299.5f;
  lens.distortion = PhLensDistortion::BrownConrady;
  lens.coeffs = {-0.08f, 0.012f, 0.0005f, -0.0007f};
  return lens;
}

PhCameraIntrinsics fisheye() {
  PhCameraIntrinsics lens;
  lens.width = 1000;
  lens.height = 1000;
  lens.fx = 290.0f;
  lens.fy = 290.0f;
  lens.cx = 499.5f;
  lens.cy = 499.5f;
  lens.distortion = PhLensDistortion::KannalaBrandt4;
  lens.coeffs = {0.01f, -0.002f, 0.0003f, -0.00002f};
  return lens;
}

// A camera of the rig, `offset` metres from its middle: with the world on a
// sphere `radius` away, that is parallax. Grain so no two pictures are the
// same.
std::shared_ptr<PhImage> photograph(const PhCameraIntrinsics &lens,
                                    const PhQuaternionf &rotation,
                                    float exposure = 1.0f,
                                    const Eigen::Vector3f &offset = {0, 0, 0},
                                    float radius = 1.0f, uint32_t seed = 1) {
  auto image =
      std::make_shared<PhImage>(lens.width, lens.height, PhPixelFormat::RGB8);
  phParallelRows(lens.width, lens.height, [&](int firstRow, int lastRow) {
    std::mt19937 random(seed + static_cast<uint32_t>(firstRow));
    std::normal_distribution<float> grain(0.0f, 1.5f);
    for (int v = firstRow; v < lastRow; ++v)
      for (int u = 0; u < lens.width; ++u) {
        const Eigen::Vector3f ray =
            rotation.toEigen() *
            lens.rayThrough(static_cast<float>(u), static_cast<float>(v))
                .toEigen();
        Eigen::Vector3f direction = ray;
        if (offset.squaredNorm() > 0.0f) {
          // Where a ray from there meets the sphere, seen from the middle.
          const float along = offset.dot(ray);
          const float t =
              -along +
              std::sqrt(along * along - offset.squaredNorm() + radius * radius);
          direction = offset + ray * t;
        }
        uint8_t rgb[3];
        theWorld().colourAt(direction, rgb);
        uint8_t *out =
            image->data() + (static_cast<size_t>(v) * lens.width + u) * 3;
        for (int c = 0; c < 3; ++c)
          out[c] = static_cast<uint8_t>(std::clamp(
              std::lround(rgb[c] * exposure + grain(random)), 0l, 255l));
      }
  });
  return image;
}

class PictureCamera final : public PhSensorSourceResource {
public:
  PictureCamera(std::shared_ptr<PhImage> picture, PhCameraIntrinsics told)
      : _picture(std::move(picture)), _told(told) {
    setSensors({sensor});
  }
  ~PictureCamera() override { stop(); }

  void stop() {
    if (_thread.joinable()) {
      _thread.request_stop();
      _thread.join();
    }
  }
  void silence() { _silent = true; }
  void show(std::shared_ptr<PhImage> picture) {
    std::lock_guard lock(_mutex);
    _picture = std::move(picture);
  }

  std::shared_ptr<PhCameraSensor> sensor =
      std::make_shared<PhCameraSensor>("Color");

protected:
  void onEnable() override {
    _thread = std::jthread([this](std::stop_token stop) {
      setStreaming(true);
      while (!stop.stop_requested()) {
        if (!_silent) {
          PhCameraFrame frame;
          {
            std::lock_guard lock(_mutex);
            frame.image = _picture;
          }
          frame.intrinsics = _told;
          sensor->publish(std::move(frame));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
      }
    });
  }
  void onDisable() override { stop(); }

private:
  std::mutex _mutex;
  std::shared_ptr<PhImage> _picture;
  PhCameraIntrinsics _told;
  std::jthread _thread;
  std::atomic<bool> _silent{false};
};

struct Rig {
  std::vector<std::shared_ptr<PictureCamera>> cameras;
  std::shared_ptr<PhCameraRigResource> asset =
      std::make_shared<PhCameraRigResource>();
};

Rig rigOf(const std::vector<PhQuaternionf> &rotations,
          const PhCameraIntrinsics &lens,
          const std::vector<float> &exposures = {}, float offset = 0.0f,
          float radius = 1.0f) {
  Rig rig;
  std::vector<std::shared_ptr<PhSensorSourceResource>> devices;
  for (size_t i = 0; i < rotations.size(); ++i) {
    const Eigen::Vector3f where =
        rotations[i].toEigen() * Eigen::Vector3f(0.0f, 0.0f, offset);
    rig.cameras.push_back(std::make_shared<PictureCamera>(
        photograph(lens, rotations[i],
                   i < exposures.size() ? exposures[i] : 1.0f, where, radius,
                   static_cast<uint32_t>(i) * 1000u + 1u),
        lens));
    devices.push_back(rig.cameras.back());
  }
  rig.asset->setCameras(devices);
  return rig;
}

float angleBetween(const PhQuaternionf &a, const PhQuaternionf &b) {
  return a.toEigen().angularDistance(b.toEigen()) * 180.0f / kPi;
}

std::vector<PhQuaternionf> solvedRotations(const PhCameraRigResource &asset) {
  const std::vector<float> flat = asset.getRotations();
  std::vector<PhQuaternionf> rotations;
  for (size_t i = 0; i + 4 <= flat.size(); i += 4)
    rotations.emplace_back(flat[i], flat[i + 1], flat[i + 2], flat[i + 3]);
  return rotations;
}

std::shared_ptr<const PhImage> nextPanorama(PhCameraRigResource &asset,
                                            double seconds = 8.0) {
  auto sensor = asset.find<PhCameraSensor>("Panorama");
  if (!sensor)
    return nullptr;
  const uint64_t from = sensor->frameCount();
  const auto start = std::chrono::steady_clock::now();
  while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
             .count() < seconds) {
    if (sensor->frameCount() > from)
      return sensor->latest()->image;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return nullptr;
}

struct Difference {
  double mean = 0.0;
  int covered = 0;
  int total = 0;
};

// Against the world at each covered place, the panorama being equirectangular.
Difference fromTheWorld(const PhImage &panorama) {
  Difference difference;
  double sum = 0.0;
  for (int v = 0; v < panorama.height(); ++v) {
    const float latitude = (0.5f - (v + 0.5f) / panorama.height()) * kPi;
    for (int u = 0; u < panorama.width(); ++u) {
      ++difference.total;
      const uint8_t *in =
          panorama.data() + (static_cast<size_t>(v) * panorama.width() + u) * 4;
      if (in[3] == 0)
        continue;
      ++difference.covered;
      const float longitude =
          ((u + 0.5f) / panorama.width() - 0.5f) * 2.0f * kPi;
      uint8_t rgb[3];
      theWorld().colourAt(
          Eigen::Vector3f(std::cos(latitude) * std::sin(longitude),
                          -std::sin(latitude),
                          std::cos(latitude) * std::cos(longitude)),
          rgb);
      for (int c = 0; c < 3; ++c)
        sum += std::abs(static_cast<int>(in[c]) - static_cast<int>(rgb[c]));
    }
  }
  difference.mean = sum / std::max(difference.covered * 3, 1);
  return difference;
}

class PhCvCameraRig : public ::testing::Test {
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
    server = PhEngine::getInstance().findSubsystem<PhProviderServer>();
    ASSERT_NE(server, nullptr);
    server->add(phCreateCvCalibrationProvider());
  }
  void TearDown() override {
    if (server)
      server->remove(PhCalibrationProvider::kKind, "opencv");
  }
  PhProviderServer *server = nullptr;
};
bool PhCvCameraRig::_ready = false;

} // namespace

TEST(PhCvRigMatching, PicturesAreComparedInPairs) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCameraIntrinsics lens = barrel();
  const std::vector<PhQuaternionf> rotations = {turned(0.0f, 0.0f),
                                                turned(50.0f, 0.0f)};
  std::vector<std::shared_ptr<const PhImage>> pictures;
  for (const PhQuaternionf &rotation : rotations)
    pictures.push_back(photograph(lens, rotation));
  const std::vector<PhPictureMatches> matches =
      provider->matchPictures(pictures);
  ASSERT_EQ(matches.size(), 1u);
  EXPECT_EQ(matches[0].a, 0);
  EXPECT_EQ(matches[0].b, 1);
  ASSERT_GE(matches[0].inA.size(), 50u);
  // Most are right: the same place through each camera, to a few pixels.
  int right = 0;
  for (size_t i = 0; i < matches[0].inA.size(); ++i) {
    const Eigen::Vector3f world =
        rotations[0].toEigen() *
        lens.rayThrough(matches[0].inA[i].x(), matches[0].inA[i].y()).toEigen();
    PhVector2f there;
    if (lens.projectDirection(PhVector3f(Eigen::Vector3f(
                                  rotations[1].toEigen().conjugate() * world)),
                              there) &&
        (there.toEigen() - matches[0].inB[i].toEigen()).norm() < 3.0f)
      ++right;
  }
  EXPECT_GT(right, static_cast<int>(matches[0].inA.size()) * 8 / 10);
}

TEST(PhCvRigMatching, APictureMissingIsLeftOut) {
  auto provider = phCreateCvCalibrationProvider();
  const PhCameraIntrinsics lens = barrel();
  std::vector<std::shared_ptr<const PhImage>> pictures = {
      photograph(lens, turned(0.0f, 0.0f)), nullptr,
      photograph(lens, turned(50.0f, 0.0f))};
  const auto matches = provider->matchPictures(pictures);
  ASSERT_EQ(matches.size(), 1u);
  EXPECT_EQ(matches[0].a, 0);
  EXPECT_EQ(matches[0].b, 2);
}

TEST_F(PhCvCameraRig, ARigFindsItselfFromWhatItSeesAndShowsTheWorld) {
  const std::vector<PhQuaternionf> truth = ringOfEight();
  Rig rig = rigOf(truth, barrel());
  rig.asset->setOutputHeight(512);

  using Clock = std::chrono::steady_clock;
  auto start = Clock::now();
  ASSERT_TRUE(rig.asset->captureAndWait()) << rig.asset->getStatus().message;
  const double captured =
      std::chrono::duration<double>(Clock::now() - start).count();
  start = Clock::now();
  ASSERT_TRUE(rig.asset->solveAndWait())
      << rig.asset->getStatus().message << "\n"
      << rig.asset->getReport();
  const double solved =
      std::chrono::duration<double>(Clock::now() - start).count();
  std::printf("%s\n%s\nCapture %.2f s, solve %.3f s\n",
              rig.asset->getStatus().message.c_str(),
              rig.asset->getReport().c_str(), captured, solved);

  const std::vector<PhQuaternionf> found = solvedRotations(*rig.asset);
  ASSERT_EQ(found.size(), truth.size());
  // The first camera is the frame, and is where the truth puts it.
  for (size_t c = 0; c < truth.size(); ++c)
    EXPECT_LT(angleBetween(found[c], truth[c]), 0.1f) << c;
  EXPECT_LT(rig.asset->getRmsDegrees(), 0.2f);

  rig.asset->enable();
  const auto panorama = nextPanorama(*rig.asset);
  ASSERT_TRUE(panorama);
  EXPECT_EQ(panorama->width(), 1024);
  const Difference difference = fromTheWorld(*panorama);
  EXPECT_GT(difference.covered, difference.total / 2);
  // Grain of 1.5 levels is averaged rather than removed, and the world has hard
  // edges all through it, so this is not nothing. What it would be with a
  // camera a tenth of a degree out is in AHalfDegreeOutIsSeen.
  EXPECT_LT(difference.mean, 9.0);
  std::printf("Against the world: %.2f levels, %d%% covered\n", difference.mean,
              difference.covered * 100 / difference.total);
  EXPECT_TRUE(rig.asset->isStreaming());
  rig.asset->disable();
  EXPECT_FALSE(rig.asset->isStreaming());
}

TEST_F(PhCvCameraRig, AHalfDegreeOutIsSeen) {
  // What the last test's limit means: the same check fails with a camera wrong.
  const std::vector<PhQuaternionf> truth = {turned(0.0f, 0.0f),
                                            turned(70.0f, 0.0f)};
  const PhCameraIntrinsics lens = barrel();
  std::vector<std::shared_ptr<PhImage>> kept;
  std::vector<const PhImage *> pictures;
  for (const PhQuaternionf &rotation : truth) {
    kept.push_back(photograph(lens, rotation));
    pictures.push_back(kept.back().get());
  }
  PhPanoramaOptions options;
  options.height = 512;
  PhPanoramaStitcher stitcher;
  const auto right =
      stitcher.stitch(pictures, {{lens, truth[0]}, {lens, truth[1]}}, options);
  const auto wrong = stitcher.stitch(
      pictures, {{lens, truth[0]}, {lens, turned(70.5f, 0.0f)}}, options);
  ASSERT_TRUE(right && wrong);
  EXPECT_GT(fromTheWorld(*wrong).mean, fromTheWorld(*right).mean * 1.2);
}

TEST_F(PhCvCameraRig, FisheyesSeeingPastAHemisphereAreSolved) {
  const std::vector<PhQuaternionf> truth = {
      turned(0.0f, 0.0f), turned(120.0f, 0.0f), turned(240.0f, 0.0f)};
  Rig rig = rigOf(truth, fisheye());
  rig.asset->setOutputHeight(512);
  rig.asset->setMaxAngle(100.0f);
  ASSERT_TRUE(rig.asset->captureAndWait()) << rig.asset->getStatus().message;
  ASSERT_TRUE(rig.asset->solveAndWait()) << rig.asset->getStatus().message;
  const std::vector<PhQuaternionf> found = solvedRotations(*rig.asset);
  ASSERT_EQ(found.size(), truth.size());
  for (size_t c = 0; c < truth.size(); ++c)
    EXPECT_LT(angleBetween(found[c], truth[c]), 0.2f) << c;
  rig.asset->enable();
  const auto panorama = nextPanorama(*rig.asset);
  ASSERT_TRUE(panorama);
  const Difference difference = fromTheWorld(*panorama);
  EXPECT_EQ(difference.covered, difference.total);
  EXPECT_LT(difference.mean, 9.0);
  rig.asset->disable();
}

TEST_F(PhCvCameraRig, AChosenLensIsUsedAndACameraWithoutOneIsNamed) {
  // The cameras say nothing of their lenses.
  const std::vector<PhQuaternionf> truth = {turned(0.0f, 0.0f),
                                            turned(60.0f, 0.0f)};
  const PhCameraIntrinsics lens = barrel();
  Rig rig;
  std::vector<std::shared_ptr<PhSensorSourceResource>> devices;
  for (const PhQuaternionf &rotation : truth) {
    rig.cameras.push_back(std::make_shared<PictureCamera>(
        photograph(lens, rotation), PhCameraIntrinsics{}));
    devices.push_back(rig.cameras.back());
  }
  rig.asset->setCameras(devices);
  ASSERT_TRUE(rig.asset->captureAndWait()) << rig.asset->getStatus().message;
  auto calibrator = std::make_shared<PhLensCalibratorResource>();
  calibrator->setIntrinsics(lens);
  // The second has none: a list needs no more entries than there are lenses.
  rig.asset->setLenses({calibrator});
  EXPECT_FALSE(rig.asset->solveAndWait());
  EXPECT_NE(rig.asset->getStatus().message.find("Camera 2"), std::string::npos)
      << rig.asset->getStatus().message;
  EXPECT_FALSE(rig.asset->isSolved());

  rig.asset->setLenses({calibrator, calibrator});
  ASSERT_TRUE(rig.asset->solveAndWait()) << rig.asset->getStatus().message;
  EXPECT_LT(angleBetween(solvedRotations(*rig.asset)[1], truth[1]), 0.1f);
}

TEST_F(PhCvCameraRig, ALensMeasuredOnAnotherGridIsScaledToThePicture) {
  const std::vector<PhQuaternionf> truth = {turned(0.0f, 0.0f),
                                            turned(60.0f, 0.0f)};
  Rig rig = rigOf(truth, barrel());
  ASSERT_TRUE(rig.asset->captureAndWait()) << rig.asset->getStatus().message;
  auto calibrator = std::make_shared<PhLensCalibratorResource>();
  calibrator->setIntrinsics(barrel().resized(1600, 1200));
  rig.asset->setLenses({calibrator, calibrator});
  ASSERT_TRUE(rig.asset->solveAndWait()) << rig.asset->getStatus().message;
  EXPECT_LT(angleBetween(solvedRotations(*rig.asset)[1], truth[1]), 0.1f);
}

TEST_F(PhCvCameraRig, ABoardAcrossANarrowOverlapJoinsTheCameras) {
  // Two cameras over a blank world but for the board, which is all there is to
  // go on, put where both see it.
  PhCalibrationBoard board;
  board.columns = 10;
  board.rows = 7;
  board.spacing = 0.04f;
  board.markerLength = 0.03f;
  const auto drawn = phDrawBoard(board, 60);
  ASSERT_TRUE(drawn);
  const cv::Mat boardMat = PhCv::toMat(*drawn);

  const std::vector<PhQuaternionf> truth = {turned(0.0f, 0.0f),
                                            turned(68.0f, 0.0f)};
  PhCameraIntrinsics lens = barrel();
  const auto seen = [&](const PhQuaternionf &rotation, float yaw, float pitch) {
    // The board square on to the rig at a metre, its size what it is.
    const Eigen::Matrix3f boardTurn =
        turned(yaw, pitch).toEigen().toRotationMatrix();
    auto image = std::make_shared<PhImage>(lens.width, lens.height,
                                           PhPixelFormat::RGBA8);
    image->fill(128, 128, 128, 255);
    const float across = board.columns * board.spacing;
    const float down = board.rows * board.spacing;
    for (int v = 0; v < lens.height; ++v)
      for (int u = 0; u < lens.width; ++u) {
        const Eigen::Vector3f ray =
            boardTurn.transpose() *
            (rotation.toEigen() *
             lens.rayThrough(static_cast<float>(u), static_cast<float>(v))
                 .toEigen());
        if (ray.z() <= 0.0f)
          continue;
        const float x = ray.x() / ray.z() / 0.9f + 0.5f * across;
        const float y = ray.y() / ray.z() / 0.9f + 0.5f * down;
        if (x < 0.0f || y < 0.0f || x >= across || y >= down)
          continue;
        const int bx = std::clamp(static_cast<int>(x / across * boardMat.cols),
                                  0, boardMat.cols - 1);
        const int by = std::clamp(static_cast<int>(y / down * boardMat.rows), 0,
                                  boardMat.rows - 1);
        uint8_t *out =
            image->data() + (static_cast<size_t>(v) * lens.width + u) * 4;
        const uint8_t value = boardMat.channels() == 4
                                  ? boardMat.at<cv::Vec4b>(by, bx)[0]
                                  : boardMat.at<uchar>(by, bx);
        out[0] = out[1] = out[2] = value;
      }
    cv::Mat mat = PhCv::toMat(*image);
    cv::GaussianBlur(mat, mat, cv::Size(), 0.8);
    return image;
  };

  auto boardAsset = std::make_shared<PhCalibrationBoardResource>();
  boardAsset->setBoard(board);
  Rig rig;
  std::vector<std::shared_ptr<PhSensorSourceResource>> devices;
  // Into the overlap and along it, a capture at each. Each place on its own has
  // less of the board in common than there is to go on.
  for (const PhQuaternionf &rotation : truth) {
    rig.cameras.push_back(
        std::make_shared<PictureCamera>(seen(rotation, 34.0f, -20.0f), lens));
    devices.push_back(rig.cameras.back());
  }
  rig.asset->setCameras(devices);
  rig.asset->setBoard(boardAsset);
  for (const float pitch : {-20.0f, 0.0f, 20.0f}) {
    for (size_t c = 0; c < truth.size(); ++c)
      rig.cameras[c]->show(seen(truth[c], 34.0f, pitch));
    ASSERT_TRUE(rig.asset->captureAndWait()) << rig.asset->getStatus().message;
  }
  ASSERT_TRUE(rig.asset->solveAndWait())
      << rig.asset->getStatus().message << "\n"
      << rig.asset->getReport();
  std::printf("Board: %s\n", rig.asset->getReport().c_str());
  EXPECT_LT(angleBetween(solvedRotations(*rig.asset)[1], truth[1]), 0.1f)
      << rig.asset->getReport();
}

TEST_F(PhCvCameraRig, ParallaxIsSaidRatherThanHidden) {
  // Cameras ten centimetres from the rig's middle and a world two metres off.
  // Two cameras can line up at that distance by being turned further apart than
  // they are. A ring of them cannot all do so, which the answer has to show,
  // and it does not tear open to hide it.
  std::vector<PhQuaternionf> truth;
  for (int i = 0; i < 7; ++i)
    truth.push_back(turned(360.0f * i / 7.0f, 0.0f));
  Rig close = rigOf(truth, barrel(), {}, 0.1f, 2.0f);
  close.asset->setOutputHeight(512);
  ASSERT_TRUE(close.asset->captureAndWait())
      << close.asset->getStatus().message;
  ASSERT_TRUE(close.asset->solveAndWait()) << close.asset->getStatus().message;
  std::printf("%s\n%s\n", close.asset->getStatus().message.c_str(),
              close.asset->getReport().c_str());

  Rig far = rigOf(truth, barrel());
  far.asset->setOutputHeight(512);
  ASSERT_TRUE(far.asset->captureAndWait()) << far.asset->getStatus().message;
  ASSERT_TRUE(far.asset->solveAndWait()) << far.asset->getStatus().message;
  std::printf("Parallax: %.3f degrees at 10 cm and 2 m, %.3f with none\n",
              close.asset->getRmsDegrees(), far.asset->getRmsDegrees());
  EXPECT_GT(close.asset->getRmsDegrees(), 1.0f);
  EXPECT_LT(far.asset->getRmsDegrees(), 0.2f);
}

TEST_F(PhCvCameraRig, ACameraThatGoesQuietLeavesTheRestRunning) {
  const std::vector<PhQuaternionf> truth = ringOfEight();
  Rig rig = rigOf(truth, barrel());
  rig.asset->setOutputHeight(256);
  ASSERT_TRUE(rig.asset->captureAndWait()) << rig.asset->getStatus().message;
  ASSERT_TRUE(rig.asset->solveAndWait()) << rig.asset->getStatus().message;
  rig.asset->enable();
  const auto before = nextPanorama(*rig.asset);
  ASSERT_TRUE(before);
  const int whole = fromTheWorld(*before).covered;

  // The first, which it is taking its time from.
  rig.cameras[0]->silence();
  std::this_thread::sleep_for(std::chrono::milliseconds(1300));
  const auto after = nextPanorama(*rig.asset);
  ASSERT_TRUE(after);
  const Difference left = fromTheWorld(*after);
  EXPECT_LT(left.covered, whole);
  EXPECT_GT(left.covered, whole / 2);
  EXPECT_LT(left.mean, 10.0);
  rig.asset->disable();
}

TEST_F(PhCvCameraRig, ExposureIsBroughtTogetherAsItRuns) {
  const std::vector<PhQuaternionf> truth = {
      turned(0.0f, 0.0f), turned(60.0f, 0.0f), turned(120.0f, 0.0f)};
  const std::vector<float> exposures = {1.0f, 0.75f, 1.0f};
  Rig rig = rigOf(truth, barrel(), exposures);
  rig.asset->setOutputHeight(512);
  rig.asset->setMatchExposure(false);
  ASSERT_TRUE(rig.asset->captureAndWait()) << rig.asset->getStatus().message;
  ASSERT_TRUE(rig.asset->solveAndWait()) << rig.asset->getStatus().message;
  // Exposure does not get in the way of finding the cameras.
  EXPECT_LT(angleBetween(solvedRotations(*rig.asset)[2], truth[2]), 0.1f);

  // How bright a part of the picture is against the world, around a camera's
  // middle where that camera has it to itself.
  const auto levelAt = [](const PhImage &panorama, float longitudeDegrees) {
    double seen = 0.0;
    double there = 0.0;
    const int middle =
        static_cast<int>((longitudeDegrees / 360.0f + 0.5f) * panorama.width());
    const int reach = panorama.width() / 36;
    for (int v = panorama.height() * 2 / 5; v < panorama.height() * 3 / 5;
         ++v) {
      const float latitude = (0.5f - (v + 0.5f) / panorama.height()) * kPi;
      for (int u = middle - reach; u <= middle + reach; ++u) {
        const uint8_t *in = panorama.data() +
                            (static_cast<size_t>(v) * panorama.width() + u) * 4;
        const float longitude =
            ((u + 0.5f) / panorama.width() - 0.5f) * 2.0f * kPi;
        uint8_t rgb[3];
        theWorld().colourAt(
            Eigen::Vector3f(std::cos(latitude) * std::sin(longitude),
                            -std::sin(latitude),
                            std::cos(latitude) * std::cos(longitude)),
            rgb);
        for (int c = 0; c < 3; ++c) {
          seen += in[c];
          there += rgb[c];
        }
      }
    }
    return seen / there;
  };

  rig.asset->enable();
  const auto unmatched = nextPanorama(*rig.asset);
  ASSERT_TRUE(unmatched);
  EXPECT_NEAR(levelAt(*unmatched, 60.0f) / levelAt(*unmatched, 0.0f), 0.75,
              0.03);
  rig.asset->setMatchExposure(true);
  // It closes in on it by a share at a time, twice a second.
  std::this_thread::sleep_for(std::chrono::seconds(6));
  const auto matched = nextPanorama(*rig.asset);
  ASSERT_TRUE(matched);
  EXPECT_NEAR(levelAt(*matched, 60.0f) / levelAt(*matched, 0.0f), 1.0, 0.05);
  EXPECT_NEAR(levelAt(*matched, 120.0f) / levelAt(*matched, 0.0f), 1.0, 0.05);
  rig.asset->disable();
}

TEST_F(PhCvCameraRig, ItIsKeptWithTheProjectAndSolvedAgainWithoutTheRig) {
  const std::vector<PhQuaternionf> truth = {turned(0.0f, 0.0f),
                                            turned(60.0f, 0.0f)};
  Rig rig = rigOf(truth, barrel());
  rig.asset->setLayout(PhEnvironmentLayout::Domemaster);
  rig.asset->setOutputHeight(600);
  rig.asset->setMaxAngle(77.0f);
  rig.asset->setSeamSharpness(9.0f);
  rig.asset->setMatchExposure(false);
  rig.asset->setOrientation(PhVector3f(1.0f, 2.0f, 3.0f));
  rig.asset->setTolerance(1.5f);
  ASSERT_TRUE(rig.asset->captureAndWait()) << rig.asset->getStatus().message;
  ASSERT_TRUE(rig.asset->solveAndWait()) << rig.asset->getStatus().message;

  PhCameraRigResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(
      &loaded, loaded.getTypeInfo(),
      PhReflectionArchive::save(rig.asset.get(), rig.asset->getTypeInfo())));
  EXPECT_EQ(loaded.getLayout(), PhEnvironmentLayout::Domemaster);
  EXPECT_EQ(loaded.getOutputHeight(), 600);
  EXPECT_FLOAT_EQ(loaded.getMaxAngle(), 77.0f);
  EXPECT_FLOAT_EQ(loaded.getSeamSharpness(), 9.0f);
  EXPECT_FALSE(loaded.getMatchExposure());
  EXPECT_FLOAT_EQ(loaded.getOrientation().z(), 3.0f);
  EXPECT_FLOAT_EQ(loaded.getTolerance(), 1.5f);
  EXPECT_EQ(loaded.getMatches(), rig.asset->getMatches());
  EXPECT_EQ(loaded.getPictureSizes(), rig.asset->getPictureSizes());
  ASSERT_EQ(loaded.getRotations(), rig.asset->getRotations());
  EXPECT_TRUE(loaded.isSolved());
}

TEST_F(PhCvCameraRig, WithNothingToSolveItSaysSo) {
  PhCameraRigResource asset;
  EXPECT_FALSE(asset.captureAndWait());
  EXPECT_NE(asset.getStatus().message.find("two cameras"), std::string::npos);
  EXPECT_FALSE(asset.solveAndWait());
  EXPECT_NE(asset.getStatus().message.find("captured"), std::string::npos);
  EXPECT_FALSE(asset.isSolved());

  // Cameras looking different ways with nothing between them.
  const std::vector<PhQuaternionf> apart = {turned(0.0f, 0.0f),
                                            turned(180.0f, 0.0f)};
  Rig rig = rigOf(apart, barrel());
  rig.asset->captureAndWait();
  EXPECT_FALSE(rig.asset->solveAndWait());
  EXPECT_FALSE(rig.asset->isSolved());
  EXPECT_FALSE(rig.asset->getStatus().message.empty());
  std::printf("%s\n", rig.asset->getStatus().message.c_str());
}

TEST_F(PhCvCameraRig, BlankPicturesAreSaidToBeBlank) {
  // A lens cap, or a dark room.
  Rig rig;
  std::vector<std::shared_ptr<PhSensorSourceResource>> devices;
  for (int i = 0; i < 2; ++i) {
    auto blank = std::make_shared<PhImage>(320, 240, PhPixelFormat::RGB8);
    blank->fill(0, 0, 0, 255);
    rig.cameras.push_back(std::make_shared<PictureCamera>(blank, barrel()));
    devices.push_back(rig.cameras.back());
  }
  rig.asset->setCameras(devices);
  EXPECT_FALSE(rig.asset->captureAndWait());
  EXPECT_NE(rig.asset->getStatus().message.find("nothing in common"),
            std::string::npos)
      << rig.asset->getStatus().message;
}

TEST_F(PhCvCameraRig, ItIsASourceForAPlayer) {
  EXPECT_TRUE(PhMediaPlayback::isSourceType("CameraRigResource"));
  const std::vector<PhQuaternionf> truth = {turned(0.0f, 0.0f),
                                            turned(60.0f, 0.0f)};
  Rig rig = rigOf(truth, barrel());
  rig.asset->setOutputHeight(128);
  ASSERT_TRUE(rig.asset->captureAndWait()) << rig.asset->getStatus().message;
  ASSERT_TRUE(rig.asset->solveAndWait()) << rig.asset->getStatus().message;
  PhMediaPlayback playback;
  ASSERT_TRUE(playback.setSource(PhRef<PhResource>(rig.asset)));
  playback.setActive(true);
  std::shared_ptr<const PhImage> seen;
  const auto start = std::chrono::steady_clock::now();
  while (!seen &&
         std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
                 .count() < 8.0) {
    const PhVideoFrame frame = playback.acquire();
    if (frame.image)
      seen = frame.image;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  playback.setActive(false);
  ASSERT_TRUE(seen);
  EXPECT_EQ(seen->width(), 256);
  EXPECT_EQ(seen->height(), 128);
}
