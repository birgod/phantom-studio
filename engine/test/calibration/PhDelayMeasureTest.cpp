#include <PhEngine.hpp>
#include <calibration/PhDelayMeasure.hpp>
#include <command/calibration/PhApplyTrackingDelayCommand.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhImage.hpp>
#include <device/sensor/PhSensors.hpp>
#include <resource/calibration/PhTrackingDelayResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <scene/3d/components/PhTrackedLensComponent3d.hpp>
#include <scene/3d/components/PhTrackedPoseComponent3d.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <numbers>
#include <random>
#include <thread>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

namespace {

// A wall with detail on it, wider than any picture of it: soft, as a lens sees.
struct Wall {
  static constexpr int kSize = 4096;
  std::vector<float> texels;
  explicit Wall(unsigned seed) : texels(size_t(kSize) * kSize) {
    std::mt19937 random(seed);
    std::vector<float> coarse(size_t(kSize / 32) * (kSize / 32));
    std::uniform_real_distribution<float> value(0.0f, 255.0f);
    for (float &c : coarse)
      c = value(random);
    const int n = kSize / 32;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x) {
        const float fx = static_cast<float>(x) / 32.0f;
        const float fy = static_cast<float>(y) / 32.0f;
        const int ix = static_cast<int>(fx);
        const int iy = static_cast<int>(fy);
        const float sx = fx - ix;
        const float sy = fy - iy;
        const auto at = [&](int i, int j) {
          return coarse[size_t((j + n) % n) * n + (i + n) % n];
        };
        texels[size_t(y) * kSize + x] =
            (at(ix, iy) * (1 - sx) + at(ix + 1, iy) * sx) * (1 - sy) +
            (at(ix, iy + 1) * (1 - sx) + at(ix + 1, iy + 1) * sx) * sy;
      }
  }
  float at(float x, float y) const {
    x = std::clamp(x, 0.0f, kSize - 1.001f);
    y = std::clamp(y, 0.0f, kSize - 1.001f);
    const int ix = static_cast<int>(x);
    const int iy = static_cast<int>(y);
    const float sx = x - ix;
    const float sy = y - iy;
    const auto texel = [&](int i, int j) {
      return texels[size_t(j) * kSize + i];
    };
    return (texel(ix, iy) * (1 - sx) + texel(ix + 1, iy) * sx) * (1 - sy) +
           (texel(ix, iy + 1) * (1 - sx) + texel(ix + 1, iy + 1) * sx) * sy;
  }
};

// The camera's motion: no one pans a sine, so no one period fits as well as the
// truth. Radians, seconds.
float panAt(double t) {
  return static_cast<float>(0.12 * std::sin(t * 2.1) +
                            0.07 * std::sin(t * 5.3 + 1.0));
}
float tiltAt(double t) {
  return static_cast<float>(0.05 * std::sin(t * 3.1 + 0.4));
}
// A zoom worked unevenly: ring 0 to 1, the picture growing with it.
float ringAt(double t) {
  return static_cast<float>(0.5 + 0.28 * std::sin(t * 1.7) +
                            0.17 * std::sin(t * 4.3 + 0.7));
}

constexpr int kWidth = 640;
constexpr int kHeight = 360;
constexpr float kFocal = 900.0f;

// What the camera sees at this moment of the camera's motion.
std::shared_ptr<PhImage> pictureAt(const Wall &wall, float pan, float tilt,
                                   float zoom = 1.0f) {
  auto image = std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGBA8);
  uint8_t *out = image->data();
  // Turning right moves the content left, looking down moves it up.
  const float offsetX = Wall::kSize / 2.0f + kFocal * pan;
  const float offsetY = Wall::kSize / 2.0f + kFocal * tilt;
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      const float sample =
          wall.at(offsetX + (static_cast<float>(x) - kWidth / 2.0f) / zoom,
                  offsetY + (static_cast<float>(y) - kHeight / 2.0f) / zoom);
      uint8_t *p = out + (size_t(y) * kWidth + x) * 4;
      p[0] = p[1] = p[2] = static_cast<uint8_t>(sample);
      p[3] = 255;
    }
  return image;
}

struct Recording {
  std::vector<PhPictureStep> steps;
  std::vector<PhTurnSample> turns;
  std::vector<PhRingSample> rings;
};

// Ten seconds of a camera at 50 fps and a tracker at 60 Hz. A picture of the
// moment t arrives at t + picturePath; the tracker's reading of it at t +
// trackerPath.
Recording recordPan(const Wall &wall, double delay, unsigned seed = 1,
                    float frameRate = 50.0f, double seconds = 8.0) {
  Recording run;
  PhPictureMotionMeter meter;
  std::mt19937 random(seed);
  std::normal_distribution<float> jitter(0.0f, 0.0001f);
  const double picturePath = 0.05 + delay;
  const double trackerPath = 0.05;
  for (int i = 0; i * (1.0 / 60.0) < seconds + 1.0; ++i) {
    const double t = i / 60.0;
    PhTurnSample sample;
    sample.timeNs = static_cast<int64_t>((t + trackerPath) * 1e9);
    sample.rotation = PhQuaternionf(Eigen::Quaternionf(
        Eigen::AngleAxisf(panAt(t) + jitter(random), Eigen::Vector3f::UnitY()) *
        Eigen::AngleAxisf(tiltAt(t) + jitter(random),
                          Eigen::Vector3f::UnitX())));
    run.turns.push_back(sample);
  }
  for (int i = 0; i < static_cast<int>(seconds * frameRate); ++i) {
    const double t = 0.5 + i / frameRate;
    const auto picture = pictureAt(wall, panAt(t), tiltAt(t));
    PhPictureStep step;
    if (meter.add(*picture, static_cast<int64_t>((t + picturePath) * 1e9),
                  step))
      run.steps.push_back(step);
  }
  return run;
}

} // namespace

TEST(PhPictureMotionMeter, ReadsAShiftToAFractionOfAPixel) {
  const Wall wall(3);
  PhPictureMotionMeter meter;
  PhPictureStep step;
  EXPECT_FALSE(meter.add(*pictureAt(wall, 0.0f, 0.0f), 0, step));
  // 1.7 px of the picture to the left, 0.6 px up.
  ASSERT_TRUE(
      meter.add(*pictureAt(wall, 1.7f / kFocal, 0.6f / kFocal), 20, step));
  EXPECT_NEAR(step.x, -1.7f, 0.2f);
  EXPECT_NEAR(step.y, -0.6f, 0.2f);
  EXPECT_NEAR(step.scale, 0.0f, 0.002f);
  EXPECT_EQ(step.fromNs, 0);
  EXPECT_EQ(step.toNs, 20);
  // A blank wall has nothing to follow.
  auto blank = std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGBA8);
  PhPictureMotionMeter blankMeter;
  EXPECT_FALSE(blankMeter.add(*blank, 0, step));
  EXPECT_FALSE(blankMeter.add(*blank, 20, step));
}

TEST(PhPictureMotionMeter, AZoomIsTheHalvesShiftingApart) {
  const Wall wall(4);
  PhPictureMotionMeter meter;
  PhPictureStep step;
  meter.add(*pictureAt(wall, 0.0f, 0.0f, 1.0f), 0, step);
  ASSERT_TRUE(meter.add(*pictureAt(wall, 0.0f, 0.0f, 1.01f), 20, step));
  EXPECT_NEAR(step.x, 0.0f, 0.5f);
  EXPECT_NEAR(step.scale, 0.01f, 0.003f);
}

// The answer, whatever the truth is: nothing, a little, several frames, more
// than the frame rate would round to.
TEST(PhDelayMeasure, FindsHowLateTheTrackerIs) {
  const Wall wall(5);
  for (const double truth : {0.0, 0.0125, 0.0833, 0.15, 0.31}) {
    const Recording run = recordPan(wall, truth);
    const PhDelaySolution found =
        phMeasurePoseDelay(run.steps, run.turns, -0.1, 0.5);
    ASSERT_TRUE(found.solved) << found.error;
    std::cout << "truth " << truth * 1e3 << " ms: " << found.seconds * 1e3
              << " ms, match " << found.match << "\n";
    EXPECT_NEAR(found.seconds, truth, 0.003);
    EXPECT_GT(found.match, 0.9);
  }
}

// A picture that gets here first: what no delay makes up for, and said as such.
TEST(PhDelayMeasure, APictureAheadOfTheTrackerIsANegativeDelay) {
  const Wall wall(6);
  const Recording run = recordPan(wall, -0.04);
  const PhDelaySolution found =
      phMeasurePoseDelay(run.steps, run.turns, -0.1, 0.5);
  ASSERT_TRUE(found.solved) << found.error;
  EXPECT_NEAR(found.seconds, -0.04, 0.003);
}

// Each of these has an answer it could make up. None of them should.
TEST(PhDelayMeasure, DoesNotGuess) {
  const Wall wall(7);
  // The tracker of something else: another motion entirely.
  Recording other = recordPan(wall, 0.05);
  for (size_t i = 0; i < other.turns.size(); ++i) {
    const double t = static_cast<double>(i) / 60.0 + 100.0;
    other.turns[i].rotation = PhQuaternionf(Eigen::Quaternionf(
        Eigen::AngleAxisf(0.2f * std::sin(static_cast<float>(t) * 3.7f + 2.0f),
                          Eigen::Vector3f::UnitX())));
  }
  const PhDelaySolution unrelated =
      phMeasurePoseDelay(other.steps, other.turns, -0.1, 0.5);
  EXPECT_FALSE(unrelated.solved) << unrelated.seconds;

  // A camera on a regular swing fits as well one period on.
  Recording swing;
  PhPictureMotionMeter meter;
  const double period = 0.3;
  const auto swingAt = [&](double t) {
    return 0.05f *
           std::sin(static_cast<float>(t * 2.0 * std::numbers::pi / period));
  };
  for (int i = 0; i < 600; ++i) {
    const double t = i / 60.0;
    PhTurnSample sample;
    sample.timeNs = static_cast<int64_t>(t * 1e9);
    sample.rotation = PhQuaternionf(Eigen::Quaternionf(
        Eigen::AngleAxisf(swingAt(t), Eigen::Vector3f::UnitY())));
    swing.turns.push_back(sample);
  }
  for (int i = 0; i < 250; ++i) {
    const double t = 0.5 + i / 50.0;
    PhPictureStep step;
    if (meter.add(*pictureAt(wall, swingAt(t), 0.0f),
                  static_cast<int64_t>((t + 0.05) * 1e9), step))
      swing.steps.push_back(step);
  }
  const PhDelaySolution regular =
      phMeasurePoseDelay(swing.steps, swing.turns, -0.1, 0.5);
  EXPECT_FALSE(regular.solved) << regular.seconds;
  EXPECT_NE(regular.error.find("regularly"), std::string::npos)
      << regular.error;

  // A camera that never moved.
  Recording still;
  PhPictureMotionMeter stillMeter;
  const auto picture = pictureAt(wall, 0.0f, 0.0f);
  for (int i = 0; i < 100; ++i) {
    PhPictureStep step;
    if (stillMeter.add(*picture, i * 20'000'000LL, step))
      still.steps.push_back(step);
    PhTurnSample sample;
    sample.timeNs = i * 20'000'000LL;
    still.turns.push_back(sample);
  }
  const PhDelaySolution idle =
      phMeasurePoseDelay(still.steps, still.turns, -0.1, 0.5);
  EXPECT_FALSE(idle.solved);
  EXPECT_NE(idle.error.find("hardly moved"), std::string::npos) << idle.error;

  // And no tracker at all.
  EXPECT_FALSE(phMeasurePoseDelay(still.steps, {}, -0.1, 0.5).solved);
}

TEST(PhDelayMeasure, FindsHowLateTheLensEncoderIs) {
  const Wall wall(8);
  for (const double truth : {0.0, 0.066, 0.2}) {
    Recording run;
    PhPictureMotionMeter meter;
    for (int i = 0; i < 700; ++i) {
      const double t = i / 60.0;
      PhRingSample sample;
      sample.timeNs = static_cast<int64_t>((t + 0.05) * 1e9);
      sample.position = ringAt(t);
      run.rings.push_back(sample);
    }
    for (int i = 0; i < 400; ++i) {
      const double t = 0.5 + i / 50.0;
      PhPictureStep step;
      // A ring from one to three times.
      const float zoom = std::pow(3.0f, ringAt(t));
      if (meter.add(*pictureAt(wall, 0.0f, 0.0f, zoom),
                    static_cast<int64_t>((t + 0.05 + truth) * 1e9), step))
        run.steps.push_back(step);
    }
    const PhDelaySolution found =
        phMeasureLensDelay(run.steps, run.rings, -0.1, 0.5);
    ASSERT_TRUE(found.solved) << found.error;
    std::cout << "lens truth " << truth * 1e3 << " ms: " << found.seconds * 1e3
              << " ms, match " << found.match << "\n";
    EXPECT_NEAR(found.seconds, truth, 0.008);
  }
}

namespace {

class FakeRig final : public PhSensorSourceResource {
public:
  std::shared_ptr<PhCameraSensor> picture =
      std::make_shared<PhCameraSensor>("Color");
  std::shared_ptr<PhPoseSensor> pose =
      std::make_shared<PhPoseSensor>("Pose", 32);
  std::shared_ptr<PhLensEncoderSensor> lens =
      std::make_shared<PhLensEncoderSensor>("Lens", 32);
  FakeRig() { setSensors({picture, pose, lens}); }
};

} // namespace

// All of it, on the clock: a camera and a tracker running, a Measure, and a
// Tracked Pose and a Tracked Lens taking the answers.
TEST(PhTrackingDelayResource, MeasuresARigAndGivesTheAnswersToWhatFollowsIt) {
  ASSERT_TRUE(PhEngine::getInstance().initialize());
  struct Finalize {
    ~Finalize() { PhEngine::getInstance().finalize(); }
  } finalize;
  const Wall wall(9);
  auto rig = std::make_shared<FakeRig>();
  auto meter = std::make_shared<PhTrackingDelayResource>();
  meter->setPicture(PhRef<PhResource>(rig));
  meter->setTracker(PhRef<PhSensorSourceResource>(rig));
  meter->setSeconds(6.0f);
  // Status before anything is running, then a rig that keeps sending.
  const double poseTruth = 0.066;
  const double lensTruth = 0.116;
  std::jthread sender([&](std::stop_token stop) {
    const int64_t startNs = PhFrameStamp::now();
    int64_t nextPicture = startNs;
    int64_t nextReading = startNs;
    while (!stop.stop_requested()) {
      const int64_t nowNs = PhFrameStamp::now();
      const double now = static_cast<double>(nowNs - startNs) * 1e-9;
      if (nowNs >= nextPicture) {
        nextPicture += 25'000'000; // 40 fps
        // Everything in the picture is the moment it took so long ago.
        const double seen = now - poseTruth;
        const double seenRing = now - lensTruth;
        PhCameraFrame frame;
        frame.stamp.hostTimeNs = nowNs;
        frame.image = pictureAt(wall, panAt(seen), tiltAt(seen),
                                std::pow(1.5f, ringAt(seenRing)));
        rig->picture->publish(std::move(frame));
      }
      if (nowNs >= nextReading) {
        nextReading += 16'666'667;
        PhPoseFrame pose;
        pose.stamp.hostTimeNs = nowNs;
        pose.rotation = PhQuaternionf(Eigen::Quaternionf(
            Eigen::AngleAxisf(panAt(now), Eigen::Vector3f::UnitY()) *
            Eigen::AngleAxisf(tiltAt(now), Eigen::Vector3f::UnitX())));
        rig->pose->publish(std::move(pose));
        PhLensEncoderFrame ring;
        ring.stamp.hostTimeNs = nowNs;
        ring.zoom = ringAt(now);
        rig->lens->publish(std::move(ring));
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });
  ASSERT_TRUE(meter->measureAndWait()) << meter->getStatus().message;
  sender.request_stop();
  sender.join();
  std::cout << meter->getStatus().message << "\n";
  ASSERT_TRUE(meter->hasPoseDelay()) << meter->getStatus().message;
  EXPECT_NEAR(meter->getPoseDelay(), poseTruth, 0.012);
  ASSERT_TRUE(meter->hasLensDelay()) << meter->getStatus().message;
  EXPECT_NEAR(meter->getLensDelay(), lensTruth, 0.03);

  auto pose = std::make_shared<PhTrackedPoseComponent3d>();
  pose->setDelay(0.02);
  PhApplyTrackingDelayCommand applyPose(meter.get(), pose.get());
  applyPose.execute();
  EXPECT_NEAR(pose->getDelay(), meter->getPoseDelay(), 1e-6);
  applyPose.undo();
  EXPECT_DOUBLE_EQ(pose->getDelay(), 0.02);

  auto lens = std::make_shared<PhTrackedLensComponent3d>();
  PhApplyTrackingDelayCommand applyLens(meter.get(), lens.get());
  applyLens.execute();
  EXPECT_NEAR(lens->getDelay(), meter->getLensDelay(), 1e-6);

  // Without a meter it does nothing, and says so in the log.
  auto none = std::make_shared<PhTrackedPoseComponent3d>();
  none->setDelay(0.01);
  PhApplyTrackingDelayCommand nothing(nullptr, none.get());
  nothing.execute();
  nothing.undo();
  EXPECT_DOUBLE_EQ(none->getDelay(), 0.01);
}

TEST(PhTrackingDelayResource, SaysWhatItNeeds) {
  PhTrackingDelayResource meter;
  EXPECT_TRUE(meter.measure());
  for (int i = 0; i < 200 && meter.isMeasuring(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  EXPECT_FALSE(meter.isMeasuring());
  EXPECT_NE(meter.getStatus().message.find("Choose"), std::string::npos)
      << meter.getStatus().message;
  EXPECT_FALSE(meter.hasPoseDelay());
}
