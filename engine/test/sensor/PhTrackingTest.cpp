#include <core/PhArrivalClock.hpp>
#include <core/PhFrameStamp.hpp>
#include <device/sensor/PhSensors.hpp>
#include <resource/calibration/PhLensResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhTrackedLensComponent3d.hpp>
#include <scene/3d/components/PhTrackedPoseComponent3d.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/device/PhSensorNodes.hpp>

#include <cmath>
#include <memory>
#include <numbers>
#include <random>
#include <vector>

#include <gtest/gtest.h>

// What follows a tracker: a stream's time from its arrivals, a sensor read
// between its samples, and a node and a lens that follow without being edited.
namespace {

constexpr int64_t kSecond = 1'000'000'000;
constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;

class Tracker : public PhSensorSourceResource {
public:
  std::shared_ptr<PhPoseSensor> pose =
      std::make_shared<PhPoseSensor>("Pose", 64);
  std::shared_ptr<PhLensEncoderSensor> lens =
      std::make_shared<PhLensEncoderSensor>("Lens", 64);
  Tracker() { setSensors({pose, lens}); }

  void at(const PhVector3f &position, const PhQuaternionf &rotation,
          int64_t timeNs = 0) {
    PhPoseFrame frame;
    frame.stamp.hostTimeNs = timeNs;
    frame.position = position;
    frame.rotation = rotation;
    pose->publish(frame);
  }
  void rings(float zoom, float focus, int64_t timeNs = 0) {
    PhLensEncoderFrame frame;
    frame.stamp.hostTimeNs = timeNs;
    frame.zoom = zoom;
    frame.focus = focus;
    lens->publish(frame);
  }
};

PhQuaternionf panned(float degrees) {
  return PhQuaternionf(Eigen::Quaternionf(
      Eigen::AngleAxisf(degrees * kRadian, Eigen::Vector3f::UnitY())));
}

float angleBetween(const PhQuaternionf &a, const PhQuaternionf &b) {
  return a.toEigen().angularDistance(b.toEigen()) / kRadian;
}

} // namespace

// ── The clock ──────────────────────────────────────────────────────────────

TEST(PhArrivalClock, EvensOutTheJitterOfASteadyStream) {
  constexpr double kPeriod = 1e9 * 1001.0 / 60000.0;
  std::mt19937 random(7);
  std::uniform_real_distribution<double> jitter(0.0, 6e6); // up to 6 ms late
  PhArrivalClock clock;
  double worst = 0.0;
  int64_t last = 0;
  bool rising = true;
  double mean = 0.0;
  constexpr int kSamples = 1200;
  constexpr int kSettled = 300;
  std::vector<double> errors;
  for (int i = 0; i < kSamples; ++i) {
    const double sent = kSecond + i * kPeriod;
    const int64_t time =
        clock.note(static_cast<int64_t>(sent + jitter(random)));
    rising = rising && time > last;
    last = time;
    if (i >= kSettled) {
      errors.push_back(static_cast<double>(time) - sent);
      mean += errors.back();
    }
  }
  EXPECT_TRUE(rising);
  mean /= static_cast<double>(errors.size());
  // Late by about the average delay, and steady about it: what was up to 6 ms
  // of shake is well under one.
  EXPECT_NEAR(mean, 3e6, 1e6);
  for (const double error : errors)
    worst = std::max(worst, std::abs(error - mean));
  EXPECT_LT(worst, 1e6);
  EXPECT_NEAR(clock.rateHz(), 59.94, 0.02);
}

TEST(PhArrivalClock, CountsLostSamplesAndStartsOverAfterAGap) {
  constexpr double kPeriod = 1e9 / 50.0;
  PhArrivalClock clock;
  int i = 0;
  for (; i < 100; ++i)
    clock.note(kSecond + static_cast<int64_t>(i * kPeriod));
  // Three lost: the next is still on the rhythm.
  i += 3;
  const double sent = kSecond + i * kPeriod;
  EXPECT_NEAR(static_cast<double>(clock.note(static_cast<int64_t>(sent))), sent,
              1e5);
  EXPECT_NEAR(clock.rateHz(), 50.0, 0.1);
  // Off for a minute: its first sample back is simply when it came.
  const int64_t back = kSecond * 61;
  EXPECT_EQ(clock.note(back), back);
  EXPECT_EQ(clock.rateHz(), 0.0);
}

// ── Reading between samples ────────────────────────────────────────────────

TEST(PhTrackingSensor, ReadsAPoseBetweenItsSamples) {
  PhPoseSensor sensor("Pose", 8);
  EXPECT_FALSE(phPoseAt(sensor, kSecond).has_value());
  PhPoseFrame a;
  a.stamp.hostTimeNs = kSecond;
  a.position = PhVector3f(0.0f, 1.0f, 2.0f);
  a.rotation = panned(10.0f);
  PhPoseFrame b;
  b.stamp.hostTimeNs = 2 * kSecond;
  b.position = PhVector3f(4.0f, 1.0f, 2.0f);
  b.rotation = panned(30.0f);
  sensor.publish(a);
  sensor.publish(b);

  const auto mid = phPoseAt(sensor, kSecond + kSecond / 4);
  ASSERT_TRUE(mid.has_value());
  EXPECT_NEAR(mid->position.x(), 1.0f, 1e-5f);
  EXPECT_NEAR(angleBetween(mid->rotation, panned(15.0f)), 0.0f, 1e-2f);
  // Nothing is guessed beyond what was measured.
  EXPECT_NEAR(phPoseAt(sensor, 0)->position.x(), 0.0f, 1e-6f);
  EXPECT_NEAR(phPoseAt(sensor, 9 * kSecond)->position.x(), 4.0f, 1e-6f);
}

TEST(PhTrackingSensor, APanThroughTheBackTurnsTheShortWay) {
  PhPoseSensor sensor("Pose", 8);
  PhPoseFrame a;
  a.stamp.hostTimeNs = kSecond;
  a.rotation = panned(179.0f);
  PhPoseFrame b;
  b.stamp.hostTimeNs = 2 * kSecond;
  b.rotation = panned(-179.0f);
  sensor.publish(a);
  sensor.publish(b);
  const auto mid = phPoseAt(sensor, kSecond + kSecond / 2);
  // At the back, not swung round through the front.
  EXPECT_NEAR(angleBetween(mid->rotation, panned(180.0f)), 0.0f, 1e-2f);
}

TEST(PhTrackingSensor, ReadsALensBetweenItsSamples) {
  PhLensEncoderSensor sensor("Lens", 8);
  PhLensEncoderFrame a;
  a.stamp.hostTimeNs = kSecond;
  a.zoom = 0.2f;
  a.focus = 1.0f;
  PhLensEncoderFrame b = a;
  b.stamp.hostTimeNs = 3 * kSecond;
  b.zoom = 0.6f;
  b.focus = 0.0f;
  sensor.publish(a);
  sensor.publish(b);
  const auto mid = phLensEncoderAt(sensor, 2 * kSecond);
  EXPECT_NEAR(mid->zoom, 0.4f, 1e-5f);
  EXPECT_NEAR(mid->focus, 0.5f, 1e-5f);
  EXPECT_FALSE(mid->hasIris);
}

// ── A node following ───────────────────────────────────────────────────────

TEST(PhTrackedPoseComponent3d, ANodeFollowsAndIsNotEdited) {
  auto tracker = std::make_shared<Tracker>();
  PhNode3d world{"World"};
  PhNode3d *camera = world.createChild("Camera");
  const PhVector3f left(1.0f, 2.0f, 3.0f);
  camera->transform().setPosition(left);
  auto component = std::make_shared<PhTrackedPoseComponent3d>();
  PhTrackedPoseComponent3d *tracked = component.get();
  camera->addComponent(component);
  tracked->setDevice(PhRef<PhSensorSourceResource>(tracker));
  world.sceneLoad();
  EXPECT_TRUE(tracked->hasLiveContent());

  // Nothing yet: it stays.
  tracked->sceneUpdateContent();
  EXPECT_NE(tracked->getStatus().message.find("Waiting"), std::string::npos);
  EXPECT_EQ(camera->transform().position(), left);

  tracker->at(PhVector3f(-2.0f, 1.5f, 4.0f), panned(30.0f));
  tracked->sceneUpdateContent();
  EXPECT_NE(tracked->getStatus().message.find("Following"), std::string::npos);
  EXPECT_EQ(camera->transform().position(), PhVector3f(-2.0f, 1.5f, 4.0f));
  EXPECT_NEAR(angleBetween(camera->transform().rotation(), panned(30.0f)), 0.0f,
              1e-3f);

  // Saved, it is where it was left.
  ASSERT_NE(camera->savedPose(), nullptr);
  EXPECT_EQ(camera->savedPose()->position(), left);

  // Each step on what comes next, not piling up.
  tracker->at(PhVector3f(0.0f, 0.0f, 1.0f), panned(-10.0f));
  tracked->peelPose();
  tracked->sceneUpdateContent();
  EXPECT_EQ(camera->transform().position(), PhVector3f(0.0f, 0.0f, 1.0f));

  // Let go, it goes back.
  tracked->setEnabled(false);
  EXPECT_EQ(camera->transform().position(), left);
  world.sceneUnload();
}

TEST(PhTrackedPoseComponent3d, ADelayReadsTheTrackerBehindNow) {
  auto tracker = std::make_shared<Tracker>();
  PhNode3d world{"World"};
  PhNode3d *node = world.createChild("Node");
  auto component = std::make_shared<PhTrackedPoseComponent3d>();
  PhTrackedPoseComponent3d *tracked = component.get();
  node->addComponent(component);
  tracked->setDevice(PhRef<PhSensorSourceResource>(tracker));
  world.sceneLoad();

  const int64_t now = PhFrameStamp::now();
  tracker->at(PhVector3f(0.0f, 0.0f, 0.0f), panned(0.0f), now - kSecond);
  tracker->at(PhVector3f(10.0f, 0.0f, 0.0f), panned(0.0f), now + kSecond);
  tracked->sceneUpdateContent();
  EXPECT_FLOAT_EQ(node->transform().position().x(), 10.0f);

  tracked->setDelay(0.5);
  tracked->peelPose();
  tracked->sceneUpdateContent();
  // Half way less a quarter: 2.5 m, and the clock has moved on a little since.
  EXPECT_NEAR(node->transform().position().x(), 2.5f, 0.5f);
  world.sceneUnload();
}

TEST(PhTrackedPoseComponent3d, HoldsTheLastPoseWhenTheDeviceGoesQuiet) {
  auto tracker = std::make_shared<Tracker>();
  PhNode3d world{"World"};
  PhNode3d *node = world.createChild("Node");
  auto component = std::make_shared<PhTrackedPoseComponent3d>();
  PhTrackedPoseComponent3d *tracked = component.get();
  node->addComponent(component);
  tracked->setDevice(PhRef<PhSensorSourceResource>(tracker));
  world.sceneLoad();
  tracker->at(PhVector3f(3.0f, 0.0f, 0.0f), panned(0.0f),
              PhFrameStamp::now() - 5 * kSecond);
  tracked->sceneUpdateContent();
  EXPECT_FLOAT_EQ(node->transform().position().x(), 3.0f);
  EXPECT_NE(tracked->getStatus().message.find("quiet"), std::string::npos);
  world.sceneUnload();
}

// ── A lens following ───────────────────────────────────────────────────────

TEST(PhTrackedLensComponent3d, AnEncoderTurnsTheRingsAndTheSceneIsNotEdited) {
  auto lens = std::make_shared<PhLensResource>();
  PhCameraIntrinsics wide =
      PhCameraIntrinsics::fromFovY(1920, 1080, 60.0f * kRadian);
  PhCameraIntrinsics tele =
      PhCameraIntrinsics::fromFovY(1920, 1080, 10.0f * kRadian);
  ASSERT_TRUE(lens->addMeasurement(0.0f, 0.0f, wide));
  ASSERT_TRUE(lens->addMeasurement(1.0f, 0.0f, tele));

  auto tracker = std::make_shared<Tracker>();
  PhNode3d world{"World"};
  PhNode3d *node = world.createChild("Camera");
  auto cameraComponent = std::make_shared<PhCameraComponent3d>();
  PhCameraComponent3d *camera = cameraComponent.get();
  node->addComponent(cameraComponent);
  camera->setLens(PhRef<PhLensResource>(lens));
  camera->setZoom(0.25f);
  auto component = std::make_shared<PhTrackedLensComponent3d>();
  PhTrackedLensComponent3d *tracked = component.get();
  node->addComponent(component);
  tracked->setDevice(PhRef<PhSensorSourceResource>(tracker));
  world.sceneLoad();

  const float typedZoom = lens->intrinsicsAt(0.25f, 0.0f).fy;
  EXPECT_NEAR(camera->getIntrinsics().fy, typedZoom, 1e-2f);

  tracker->rings(1.0f, 0.0f);
  tracked->sceneUpdateContent();
  EXPECT_NEAR(camera->getIntrinsics().fy, tele.fy, 1.0f);
  EXPECT_NE(tracked->getStatus().message.find("Zoom 1.000"), std::string::npos)
      << tracked->getStatus().message;
  // Its own ring is what is saved.
  EXPECT_EQ(camera->getZoom(), 0.25f);

  tracker->rings(0.0f, 0.0f);
  tracked->sceneUpdateContent();
  EXPECT_NEAR(camera->getIntrinsics().fy, wide.fy, 1.0f);

  tracked->setEnabled(false);
  EXPECT_NEAR(camera->getIntrinsics().fy, typedZoom, 1e-2f);
  world.sceneUnload();
}

TEST(PhTrackedLensComponent3d, SaysWhatItIsMissing) {
  auto tracker = std::make_shared<Tracker>();
  PhNode3d world{"World"};
  PhNode3d *node = world.createChild("Camera");
  auto cameraComponent = std::make_shared<PhCameraComponent3d>();
  node->addComponent(cameraComponent);
  auto component = std::make_shared<PhTrackedLensComponent3d>();
  PhTrackedLensComponent3d *tracked = component.get();
  node->addComponent(component);
  world.sceneLoad();
  tracked->sceneUpdateContent();
  EXPECT_NE(tracked->getStatus().message.find("Choose"), std::string::npos);
  tracked->setDevice(PhRef<PhSensorSourceResource>(tracker));
  tracker->rings(0.5f, 0.5f);
  tracked->sceneUpdateContent();
  EXPECT_NE(tracked->getStatus().message.find("no Lens asset"),
            std::string::npos);
  world.sceneUnload();
}

// ── The graph's view ───────────────────────────────────────────────────────

TEST(PhTrackingNodes, PutTheNewestReadingOnTheirPins) {
  auto tracker = std::make_shared<Tracker>();
  PhPoseSensorNode pose;
  pose.setDevice(PhRef<PhSensorSourceResource>(tracker));
  PhLensEncoderSensorNode lens;
  lens.setDevice(PhRef<PhSensorSourceResource>(tracker));

  tracker->at(PhVector3f(1.0f, 2.0f, 3.0f), panned(30.0f));
  tracker->rings(0.25f, 0.75f);
  pose.process();
  lens.process();

  const auto position = pose.getOutputs()[0]->value().getAs<PhVector3f>();
  ASSERT_TRUE(position);
  EXPECT_EQ(*position, PhVector3f(1.0f, 2.0f, 3.0f));
  const auto rotation = pose.getOutputs()[1]->value().getAs<PhVector3f>();
  ASSERT_TRUE(rotation);
  EXPECT_NEAR(rotation->y(), 30.0f, 1e-3f);
  EXPECT_NEAR(lens.getOutputs()[0]->value().toDouble(), 0.25, 1e-6);
  EXPECT_NEAR(lens.getOutputs()[1]->value().toDouble(), 0.75, 1e-6);
}
