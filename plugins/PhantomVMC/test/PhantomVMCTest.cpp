#include <network/PhEndpoint.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhNetworkServer.hpp>
#include <network/PhUdpSocket.hpp>
#include <scene/3d/PhHumanoid3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhRetargetComponent3d.hpp>
#include "PhVmcPerformer.hpp"
#include "PhVmcReceiverResource.hpp"

#include <chrono>
#include <map>
#include <numbers>
#include <thread>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

namespace {

using Vec3 = Eigen::Vector3f;
using Quat = Eigen::Quaternionf;
constexpr float kPi = std::numbers::pi_v<float>;

PhOscMessage bone(const std::string &name, const Vec3 &p,
                  const Quat &q = Quat::Identity()) {
  return {"/VMC/Ext/Bone/Pos",
          {PhVariant(name), PhVariant(p.x()), PhVariant(p.y()),
           PhVariant(p.z()), PhVariant(q.x()), PhVariant(q.y()),
           PhVariant(q.z()), PhVariant(q.w())}};
}

PhOscMessage root(const Vec3 &p, const Quat &q = Quat::Identity()) {
  return {"/VMC/Ext/Root/Pos",
          {PhVariant("root"), PhVariant(p.x()), PhVariant(p.y()),
           PhVariant(p.z()), PhVariant(q.x()), PhVariant(q.y()),
           PhVariant(q.z()), PhVariant(q.w())}};
}

// A VRM avatar's frame as VSeeFace sends it: Unity's names and local offsets,
// bones unturned but for `arm` on the left upper arm. It faces +z (Unity's
// forward), its left at -x.
std::vector<PhOscMessage> avatar(const Quat &arm = Quat::Identity(),
                                 const Vec3 &at = Vec3::Zero()) {
  std::vector<PhOscMessage> m = {
      root(at),
      bone("Hips", {0, 0.95f, 0}),
      bone("Spine", {0, 0.1f, 0}),
      bone("Chest", {0, 0.15f, 0}),
      bone("Neck", {0, 0.25f, 0}),
      bone("Head", {0, 0.1f, 0}),
      bone("LeftShoulder", {-0.05f, 0.2f, 0}),
      bone("LeftUpperArm", {-0.1f, 0, 0}, arm),
      bone("LeftLowerArm", {-0.28f, 0, 0}),
      bone("LeftHand", {-0.25f, 0, 0}),
      bone("LeftThumbProximal", {-0.02f, 0, 0.02f}),
      bone("LeftThumbIntermediate", {-0.02f, 0, 0.02f}),
      bone("RightShoulder", {0.05f, 0.2f, 0}),
      bone("RightUpperArm", {0.1f, 0, 0}),
      bone("RightLowerArm", {0.28f, 0, 0}),
      bone("RightHand", {0.25f, 0, 0}),
      bone("LeftUpperLeg", {-0.09f, -0.05f, 0}),
      bone("LeftLowerLeg", {0, -0.42f, 0}),
      bone("LeftFoot", {0, -0.4f, 0}),
      bone("RightUpperLeg", {0.09f, -0.05f, 0}),
      bone("RightLowerLeg", {0, -0.42f, 0}),
      bone("RightFoot", {0, -0.4f, 0}),
  };
  return m;
}

int jointIndex(const PhSkeletonFrame &frame, const std::string &name) {
  for (size_t j = 0; j < frame.joints->size(); ++j)
    if ((*frame.joints)[j].name == name)
      return static_cast<int>(j);
  return -1;
}

} // namespace

TEST(PhVmcPerformer, NamesUnitysBonesAsVrm1Does) {
  EXPECT_EQ(PhVmcPerformer::boneOf("LeftUpperArm"),
            PhHumanoidBone::LeftUpperArm);
  EXPECT_EQ(PhVmcPerformer::boneOf("LeftThumbProximal"),
            PhHumanoidBone::LeftThumbMetacarpal);
  EXPECT_EQ(PhVmcPerformer::boneOf("RightThumbIntermediate"),
            PhHumanoidBone::RightThumbProximal);
  EXPECT_EQ(PhVmcPerformer::boneOf("RightThumbDistal"),
            PhHumanoidBone::RightThumbDistal);
  EXPECT_EQ(PhVmcPerformer::boneOf("UpperChest"), PhHumanoidBone::UpperChest);
  EXPECT_FALSE(PhVmcPerformer::boneOf("LastBone"));
}

TEST(PhVmcPerformer, GathersTheBodyInThePerformersWorld) {
  PhVmcPerformer performer;
  EXPECT_FALSE(performer.hasBody());
  const Quat down(Eigen::AngleAxisf(kPi / 2.0f, Vec3::UnitZ()));
  for (const auto &m : avatar(down, Vec3(1, 0, 2)))
    performer.apply(m);
  ASSERT_TRUE(performer.hasBody());
  const PhSkeletonFrame frame = performer.frame();
  ASSERT_EQ(frame.joints->size(), 21u);
  const int hand = jointIndex(frame, "leftHand");
  const int lower = jointIndex(frame, "leftLowerArm");
  const int shoulder = jointIndex(frame, "leftShoulder");
  ASSERT_GE(hand, 0);
  EXPECT_EQ(jointIndex(frame, "leftThumbMetacarpal") >= 0, true);
  EXPECT_EQ(jointIndex(frame, "leftThumbProximal") >= 0, true);
  // The shoulder hangs from the chest: there is no upper chest.
  EXPECT_EQ((*frame.joints)[shoulder].parent, jointIndex(frame, "chest"));
  EXPECT_EQ((*frame.joints)[lower].parent, jointIndex(frame, "leftUpperArm"));
  // The arm turned a quarter about z from pointing at -x: it hangs down.
  const Vec3 elbow = frame.positions[lower].toEigen();
  const Vec3 wrist = frame.positions[hand].toEigen();
  EXPECT_LT(((wrist - elbow).normalized() - Vec3(0, -1, 0)).norm(), 1e-5f);
  // Placed by the root.
  EXPECT_LT(
      (frame.positions[jointIndex(frame, "hips")].toEigen() - Vec3(1, 0.95f, 2))
          .norm(),
      1e-5f);
  // At rest, the T-pose: unturned, at the offsets.
  EXPECT_LT(
      ((*frame.joints)[hand].restPosition.toEigen() - Vec3(-0.68f, 1.40f, 0))
          .norm(),
      1e-5f);
}

TEST(PhVmcPerformer, CalibratingMakesThePoseNowTheRest) {
  PhVmcPerformer performer;
  const Quat bent(Eigen::AngleAxisf(0.4f, Vec3::UnitY()));
  for (const auto &m : avatar(bent))
    performer.apply(m);
  performer.calibrate();
  const PhSkeletonFrame frame = performer.frame();
  const int arm = jointIndex(frame, "leftUpperArm");
  EXPECT_GT(std::abs((*frame.joints)[arm].restRotation.toEigen().dot(bent)),
            1.0f - 1e-6f);
  // A model unloaded forgets the body.
  performer.apply({"/VMC/Ext/OK", {PhVariant(int32_t{0})}});
  EXPECT_FALSE(performer.hasBody());
}

// The face, all together on Apply; and where the performer's devices and
// camera are, by serial.
TEST(PhVmcPerformer, GathersTheFaceAndTheDevices) {
  PhVmcPerformer performer;
  performer.apply({"/VMC/Ext/Blend/Val", {PhVariant("Joy"), PhVariant(0.8f)}});
  performer.apply({"/VMC/Ext/Blend/Val", {PhVariant("A"), PhVariant(0.3f)}});
  EXPECT_FALSE(performer.takeExpressions()) << "not before Apply";
  performer.apply({"/VMC/Ext/Blend/Apply", {}});
  const auto face = performer.takeExpressions();
  ASSERT_TRUE(face);
  EXPECT_FLOAT_EQ(face->at("Joy"), 0.8f);
  EXPECT_FLOAT_EQ(face->at("A"), 0.3f);
  EXPECT_FALSE(performer.takeExpressions()) << "once";

  const auto pose = [](const char *address, const char *serial, float x) {
    return PhOscMessage{address,
                        {PhVariant(serial), PhVariant(x), PhVariant(1.5f),
                         PhVariant(0.0f), PhVariant(0.0f), PhVariant(0.0f),
                         PhVariant(0.0f), PhVariant(1.0f), PhVariant(60.0f)}};
  };
  performer.apply(pose("/VMC/Ext/Hmd/Pos", "HMD1", 0.0f));
  performer.apply(pose("/VMC/Ext/Tra/Pos", "LHR-1", 0.5f));
  performer.apply(pose("/VMC/Ext/Cam", "Camera", -2.0f));
  const auto devices = performer.takeTrackers();
  ASSERT_TRUE(devices);
  ASSERT_EQ(devices->joints->size(), 3u);
  std::map<std::string, float> x;
  for (size_t j = 0; j < devices->joints->size(); ++j)
    x[(*devices->joints)[j].name] = devices->positions[j].x();
  EXPECT_FLOAT_EQ(x.at("HMD HMD1"), 0.0f);
  EXPECT_FLOAT_EQ(x.at("Tracker LHR-1"), 0.5f);
  EXPECT_FLOAT_EQ(x.at("Camera"), -2.0f);
  EXPECT_FALSE(performer.takeTrackers()) << "once until one moves";
}

TEST(PhVmcReceiver, ACharacterFollowsAPerformerOverUdp) {
  PhNetworkServer server;
  ASSERT_TRUE(server.initialize());
  uint16_t port = 0;
  {
    PhUdpSocket probe;
    probe.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    port = probe.localEndpoint().port();
  }
  auto receiver = std::make_shared<PhVmcReceiverResource>();
  receiver->setNetworkServer(&server);
  receiver->setPort(port);
  receiver->enable();

  // VSeeFace sends a frame as one bundle.
  const Quat down(Eigen::AngleAxisf(kPi / 2.0f, Vec3::UnitZ()));
  const auto frame = avatar(down);
  const std::string packet = phOscEncodeBundle(frame);
  PhUdpSocket sender;
  sender.open();
  auto skeleton = receiver->find<PhSkeletonSensor>();
  ASSERT_NE(skeleton, nullptr);
  for (int i = 0; i < 100 && !skeleton->latest(); ++i) {
    sender.sendTo(packet.data(), packet.size(),
                  PhEndpoint(PhIpAddress::loopback(), port));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_NE(skeleton->latest(), nullptr);
  for (int i = 0; i < 100 && !receiver->isStreaming(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_TRUE(receiver->isStreaming());

  // A character facing the other way (-z) in an A-pose follows: its left arm
  // hangs down too.
  PhNode3d world{"World"};
  PhNode3d *character = world.createChild("Character");
  std::map<std::string, PhNode3d *> nodes;
  const auto add = [&](const std::string &name, const std::string &parent,
                       const Vec3 &at) {
    PhNode3d *under = parent.empty() ? character : nodes[parent];
    nodes[name] = under->createChild(name);
    nodes[name]->transform().setPosition(PhVector3f(at));
  };
  add("Hips", "", {0, 1.0f, 0});
  add("Spine", "Hips", {0, 0.1f, 0});
  add("Chest", "Spine", {0, 0.15f, 0});
  add("Neck", "Chest", {0, 0.25f, 0});
  add("Head", "Neck", {0, 0.1f, 0});
  for (const float x : {1.0f, -1.0f}) {
    const std::string s = x > 0 ? "Left" : "Right";
    const Vec3 along = Vec3(x * 0.7071f, -0.7071f, 0);
    add(s + "Shoulder", "Chest", {0.05f * x, 0.2f, 0});
    add(s + "Arm", s + "Shoulder", {0.1f * x, 0, 0});
    add(s + "ForeArm", s + "Arm", 0.28f * along);
    add(s + "Hand", s + "ForeArm", 0.25f * along);
    add(s + "UpLeg", "Hips", {0.09f * x, -0.05f, 0});
    add(s + "Leg", s + "UpLeg", {0, -0.45f, 0});
    add(s + "Foot", s + "Leg", {0, -0.42f, 0});
  }
  auto component = std::make_shared<PhRetargetComponent3d>();
  PhRetargetComponent3d *retarget = component.get();
  character->addComponent(component);
  retarget->setDevice(PhRef<PhSensorSourceResource>(receiver));
  world.load();
  retarget->updateContent();
  EXPECT_NE(retarget->getStatus().message.find("Following"), std::string::npos)
      << retarget->getStatus().message;
  const auto at = [&](const std::string &name) {
    const PhMatrix4f m = nodes[name]->getWorldMatrix();
    return Vec3(m(0, 3), m(1, 3), m(2, 3));
  };
  EXPECT_LT(((at("LeftHand") - at("LeftForeArm")).normalized() - Vec3(0, -1, 0))
                .norm(),
            1e-3f);
  // The right arm stays out sideways, as the performer's does.
  EXPECT_LT(
      ((at("RightHand") - at("RightForeArm")).normalized() - Vec3(-1, 0, 0))
          .norm(),
      1e-3f);
  world.unload();
  receiver->disable();
  server.finalize();
}
