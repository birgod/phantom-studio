#include <device/sensor/PhSensors.hpp>
#include <math/PhQuaternion.hpp>
#include <resource/device/PhSimulatedImuResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include <scene/3d/components/physics/PhSimulatedImuComponent3d.hpp>

#include <memory>

#include <gtest/gtest.h>

namespace {

constexpr float kG = 9.80665f;

// A robot's base link with the IMU on it, at rest, with no physics world:
// the scene steps, and the test sets what the physics would write back.
struct Rig {
  PhScene3d scene;
  PhNode3d *link = nullptr;
  PhNode3d *imuNode = nullptr;
  std::shared_ptr<PhRigidBodyComponent3d> body;
  std::shared_ptr<PhSimulatedImuComponent3d> imu;
  std::shared_ptr<PhSimulatedImuResource> device;

  Rig() {
    link = scene.createNode("base_link");
    body = std::make_shared<PhRigidBodyComponent3d>();
    body->setMotionType(PhPhysicsBodyMotion::Dynamic);
    link->addComponent(body);
    imuNode = link->createChild("imu_link");
    imu = std::make_shared<PhSimulatedImuComponent3d>();
    imuNode->addComponent(imu);
    device = std::make_shared<PhSimulatedImuResource>();
    imu->setDevice(std::static_pointer_cast<PhSensorSourceResource>(device));
  }

  std::shared_ptr<const PhImuFrame> latest() const {
    const auto sensor = device->find<PhImuSensor>();
    return sensor ? sensor->latest() : nullptr;
  }
};

void expectNear(const PhVector3f &v, float x, float y, float z,
                float tol = 1e-4f) {
  EXPECT_NEAR(v.x(), x, tol);
  EXPECT_NEAR(v.y(), y, tol);
  EXPECT_NEAR(v.z(), z, tol);
}

} // namespace

TEST(PhSimulatedImuTest, AtRestItReadsGravityUpAlongZ) {
  Rig rig;
  rig.scene.start();
  rig.scene.step(0.01);
  rig.scene.step(0.01);
  const auto frame = rig.latest();
  ASSERT_NE(frame, nullptr);
  EXPECT_TRUE(frame->hasGyro);
  EXPECT_TRUE(frame->hasAccel);
  expectNear(frame->accel, 0.0f, 0.0f, kG);
  expectNear(frame->gyro, 0.0f, 0.0f, 0.0f);
  EXPECT_EQ(rig.imu->getSampleCount(), 2);
}

// A URDF link sits in the engine with its forward along the node's +z, its
// left along -x and its up along +y (PhRosAxes); the IMU reads x forward, y
// left, z up, as the link's frame and a chip's datasheet do.

TEST(PhSimulatedImuTest, ReadsAlongTheLinksOwnAxes) {
  Rig rig;
  // Nose up: the link's forward (the node's +z) turned onto the world's up.
  const auto noseUp =
      PhQuaternionf::fromTwoVectors({0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f});
  rig.link->transform().setRotation(noseUp);
  rig.scene.start();
  rig.scene.step(0.01);
  const auto frame = rig.latest();
  ASSERT_NE(frame, nullptr);
  expectNear(frame->accel, kG, 0.0f, 0.0f);
}

TEST(PhSimulatedImuTest, GyroIsRightHandedZUp) {
  Rig rig;
  rig.scene.start();
  // The engine's angular velocity is axial in a frame of the other
  // handedness: a ROS-frame rate w is the engine's -PhRosAxes::point(w).
  // Turning left (+z on the link) is the engine's -y.
  rig.body->setAngularVelocity({0.0f, -1.0f, 0.0f});
  rig.scene.step(0.01);
  expectNear(rig.latest()->gyro, 0.0f, 0.0f, 1.0f);
  // Rolling right side down (+x) is the engine's -z.
  rig.body->setAngularVelocity({0.0f, 0.0f, -0.5f});
  rig.scene.step(0.01);
  expectNear(rig.latest()->gyro, 0.5f, 0.0f, 0.0f);
  // Pitching nose down (+y) is the engine's +x.
  rig.body->setAngularVelocity({0.25f, 0.0f, 0.0f});
  rig.scene.step(0.01);
  expectNear(rig.latest()->gyro, 0.0f, 0.25f, 0.0f);
}

TEST(PhSimulatedImuTest, AccelerationIsTheVelocityChangeOverTheLastStep) {
  Rig rig;
  rig.scene.start();
  rig.scene.step(0.02);                              // launches a 0.02 s step
  rig.body->setLinearVelocity({-0.05f, 0.0f, 0.1f}); // its result
  rig.scene.step(0.01);
  // 0.1 / 0.02 forward (the engine's +z), 0.05 / 0.02 left (its -x).
  expectNear(rig.latest()->accel, 5.0f, 2.5f, kG, 1e-3f);
  rig.scene.step(0.01);
  expectNear(rig.latest()->accel, 0.0f, 0.0f, kG, 1e-3f);
}

TEST(PhSimulatedImuTest, ALeverArmAddsTheTurnsVelocity) {
  Rig rig;
  // 0.1 m ahead of the body's origin, the body turning about the vertical:
  // the IMU point moves sideways at omega x r.
  rig.imuNode->transform().setPosition({0.0f, 0.0f, 0.1f});
  rig.scene.start();
  rig.scene.step(0.01);
  rig.body->setAngularVelocity({0.0f, -1.0f, 0.0f}); // turning left
  rig.scene.step(0.01);
  // Speeding up from rest to 0.1 m/s to the left (the engine's -x) in 0.01 s.
  expectNear(rig.latest()->accel, 0.0f, 10.0f, kG, 1e-3f);
}

TEST(PhSimulatedImuTest, NeedsABodyAndASimulatedDevice) {
  PhScene3d scene;
  auto *node = scene.createNode("loose");
  auto imu = std::make_shared<PhSimulatedImuComponent3d>();
  node->addComponent(imu);
  auto device = std::make_shared<PhSimulatedImuResource>();
  imu->setDevice(std::static_pointer_cast<PhSensorSourceResource>(device));
  scene.start();
  scene.step(0.01);
  EXPECT_EQ(imu->getSampleCount(), 0);
  EXPECT_EQ(imu->getStatus().severity, PhSeverity::Warning);
}
