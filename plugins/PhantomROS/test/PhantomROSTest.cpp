#include <core/PhImage.hpp>
#include <cv/PhOccupancyGrid.hpp>
#include <device/range/PhRange.hpp>
#include <device/sensor/PhTrackedObjects.hpp>
#include <graph/PhGraphPort.hpp>
#include <math/PhQuaternion.hpp>
#include <os/PhEnvironment.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <PhRosBackend.hpp>
#include <PhRosConvert.hpp>
#include <PhRosDeviceResource.hpp>
#include <PhRosProcess.hpp>
#include <PhRosPublisherResource.hpp>
#include <PhRosRuntime.hpp>
#include <PhRosTfComponent3d.hpp>
#include <PhRosTopicNodes.hpp>
#include <PhRosValues.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <numbers>
#include <thread>

#include <gtest/gtest.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

// Needs the types windows.h declares, so it stays after it.
#include <tlhelp32.h>
#endif
#include <filesystem>
#include <fstream>

// The conversions run on messages built here. What runs ROS -- the bridge, a
// node loaded into this process, a device reading its topic -- runs against
// the installation the plugin was built with, and skips without one.

namespace {

sensor_msgs::msg::Image imageOf(const std::string &encoding, uint32_t width,
                                uint32_t height, uint32_t step) {
  sensor_msgs::msg::Image msg;
  msg.encoding = encoding;
  msg.width = width;
  msg.height = height;
  msg.step = step;
  msg.data.assign(static_cast<size_t>(step) * height, 0);
  return msg;
}

} // namespace

TEST(RosConvert, Bgr8BecomesRgb8AcrossAPaddedStep) {
  // Two pixels a row, two bytes of padding after each row.
  auto msg = imageOf("bgr8", 2, 2, 8);
  const uint8_t row0[] = {1, 2, 3, 4, 5, 6, 0xEE, 0xEE};
  const uint8_t row1[] = {7, 8, 9, 10, 11, 12, 0xEE, 0xEE};
  std::memcpy(msg.data.data(), row0, 8);
  std::memcpy(msg.data.data() + 8, row1, 8);
  PhRosImagePool pool;
  std::string error;
  auto image = phRosCameraImage(msg, pool, error);
  ASSERT_TRUE(image) << error;
  EXPECT_EQ(image->format(), PhPixelFormat::RGB8);
  const uint8_t expected[] = {3, 2, 1, 6, 5, 4, 9, 8, 7, 12, 11, 10};
  EXPECT_EQ(std::memcmp(image->data(), expected, sizeof expected), 0);
}

TEST(RosConvert, Mono16KeepsTheHighByte) {
  auto msg = imageOf("mono16", 2, 1, 4);
  const uint8_t le[] = {0x34, 0x12, 0xFF, 0xAB}; // 0x1234, 0xABFF
  std::memcpy(msg.data.data(), le, 4);
  PhRosImagePool pool;
  std::string error;
  auto image = phRosCameraImage(msg, pool, error);
  ASSERT_TRUE(image) << error;
  EXPECT_EQ(image->format(), PhPixelFormat::R8);
  EXPECT_EQ(image->data()[0], 0x12);
  EXPECT_EQ(image->data()[1], 0xAB);
}

TEST(RosConvert, RefusesWhatItCannotRead) {
  PhRosImagePool pool;
  std::string error;
  EXPECT_FALSE(phRosCameraImage(imageOf("yuv422", 2, 2, 4), pool, error));
  EXPECT_NE(error.find("yuv422"), std::string::npos);

  auto shortMsg = imageOf("rgb8", 4, 4, 12);
  shortMsg.data.resize(20);
  error.clear();
  EXPECT_FALSE(phRosCameraImage(shortMsg, pool, error));
  EXPECT_FALSE(error.empty());
}

TEST(RosConvert, DepthIsMetresWithZeroForNoReading) {
  PhRosImagePool pool;
  std::string error;

  auto mm = imageOf("16UC1", 2, 1, 4);
  const uint16_t millimetres[] = {1500, 0};
  std::memcpy(mm.data.data(), millimetres, 4);
  auto metres = phRosDepthImage(mm, pool, error);
  ASSERT_TRUE(metres) << error;
  EXPECT_EQ(metres->format(), PhPixelFormat::R32F);
  const auto *m = reinterpret_cast<const float *>(metres->data());
  EXPECT_FLOAT_EQ(m[0], 1.5f);
  EXPECT_FLOAT_EQ(m[1], 0.0f);

  auto f = imageOf("32FC1", 3, 1, 12);
  const float values[] = {2.25f, std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity()};
  std::memcpy(f.data.data(), values, 12);
  auto floats = phRosDepthImage(f, pool, error);
  ASSERT_TRUE(floats) << error;
  const auto *v = reinterpret_cast<const float *>(floats->data());
  EXPECT_FLOAT_EQ(v[0], 2.25f);
  EXPECT_FLOAT_EQ(v[1], 0.0f);
  EXPECT_FLOAT_EQ(v[2], 0.0f);

  EXPECT_FALSE(phRosDepthImage(imageOf("rgb8", 1, 1, 3), pool, error));
}

TEST(RosConvert, IntrinsicsFromCameraInfo) {
  sensor_msgs::msg::CameraInfo info;
  info.width = 640;
  info.height = 480;
  info.k = {600.0, 0.0, 319.5, 0.0, 601.0, 239.5, 0.0, 0.0, 1.0};
  info.distortion_model = "plumb_bob";
  info.d = {0.1, -0.2, 0.001, 0.002, 0.05};
  const PhCameraIntrinsics k = phRosIntrinsics(info);
  ASSERT_TRUE(k.isValid());
  EXPECT_EQ(k.width, 640);
  EXPECT_FLOAT_EQ(k.fx, 600.0f);
  EXPECT_FLOAT_EQ(k.fy, 601.0f);
  EXPECT_FLOAT_EQ(k.cx, 319.5f);
  EXPECT_FLOAT_EQ(k.cy, 239.5f);
  EXPECT_EQ(k.distortion, PhLensDistortion::BrownConrady);
  EXPECT_FLOAT_EQ(k.coeffs[4], 0.05f);

  info.distortion_model = "equidistant";
  info.d = {0.1, 0.2, 0.3, 0.4};
  EXPECT_EQ(phRosIntrinsics(info).distortion, PhLensDistortion::KannalaBrandt4);

  // A camera_info nobody calibrated says nothing.
  EXPECT_FALSE(phRosIntrinsics(sensor_msgs::msg::CameraInfo{}).isValid());
}

TEST(RosConvert, ImuLeavesOutWhatWasNotMeasured) {
  sensor_msgs::msg::Imu msg;
  msg.header.stamp.sec = 2;
  msg.header.stamp.nanosec = 5;
  msg.linear_acceleration.z = 9.81;
  msg.angular_velocity_covariance[0] = -1.0;
  const PhImuFrame frame = phRosImu(msg);
  EXPECT_TRUE(frame.hasAccel);
  EXPECT_FALSE(frame.hasGyro);
  EXPECT_FLOAT_EQ(frame.accel.z(), 9.81f);
  EXPECT_EQ(frame.stamp.deviceTimeNs, 2000000005LL);
}

TEST(RosConvert, ScanHasZeroForNoReturn) {
  sensor_msgs::msg::LaserScan msg;
  msg.angle_min = -1.0f;
  msg.angle_increment = 0.5f;
  msg.range_max = 10.0f;
  msg.ranges = {1.0f, std::numeric_limits<float>::infinity(), 2.0f};
  const PhLaserScanFrame frame = phRosScan(msg);
  ASSERT_EQ(frame.ranges.size(), 3u);
  EXPECT_FLOAT_EQ(frame.ranges[1], 0.0f);
  EXPECT_FLOAT_EQ(frame.angleMin, -1.0f);
  EXPECT_FLOAT_EQ(frame.maxRange, 10.0f);
}

// A base at (2, 1, 0.3) turned a quarter to the left: in the scene, x right
// and z forward, it is 2 m ahead and 1 m to the left, facing left (-x).
TEST(RosConvert, OdometryIsTheBaseInSceneAxes) {
  nav_msgs::msg::Odometry msg;
  msg.header.stamp.sec = 3;
  msg.pose.pose.position.x = 2.0;
  msg.pose.pose.position.y = 1.0;
  msg.pose.pose.position.z = 0.3;
  msg.pose.pose.orientation.z = std::sin(std::numbers::pi / 4);
  msg.pose.pose.orientation.w = std::cos(std::numbers::pi / 4);
  const PhPoseFrame pose = phRosOdometry(msg);
  EXPECT_EQ(pose.stamp.deviceTimeNs, 3'000'000'000);
  EXPECT_TRUE(pose.position.isApprox(PhVector3f(-1.0f, 0.3f, 2.0f), 1e-5f))
      << pose.position.transpose();
  const PhVector3f forward = pose.rotation * PhVector3f(0.0f, 0.0f, 1.0f);
  EXPECT_TRUE(forward.isApprox(PhVector3f(-1.0f, 0.0f, 0.0f), 1e-5f))
      << forward.transpose();
}

TEST(RosConvert, PointCloudKeepsFinitePointsAndTheirColour) {
  using Field = sensor_msgs::msg::PointField;
  sensor_msgs::msg::PointCloud2 msg;
  auto field = [](const char *name, uint32_t offset, uint8_t type) {
    Field f;
    f.name = name;
    f.offset = offset;
    f.datatype = type;
    f.count = 1;
    return f;
  };
  msg.fields = {field("x", 0, Field::FLOAT32), field("y", 4, Field::FLOAT32),
                field("z", 8, Field::FLOAT32),
                field("rgb", 12, Field::FLOAT32)};
  msg.point_step = 16;
  msg.width = 2;
  msg.height = 1;
  msg.row_step = 32;
  msg.data.resize(32);
  const float p0[] = {1.0f, 2.0f, 3.0f};
  const uint32_t red = 0x00FF0000u;
  const float p1[] = {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
  std::memcpy(msg.data.data(), p0, 12);
  std::memcpy(msg.data.data() + 12, &red, 4);
  std::memcpy(msg.data.data() + 16, p1, 12);
  std::string error;
  auto cloud = phRosPointCloud(msg, error);
  ASSERT_TRUE(cloud) << error;
  ASSERT_EQ(cloud->pointCount(), 1u);
  PhVector3f position;
  ASSERT_TRUE(cloud->readPosition(0, position));
  EXPECT_FLOAT_EQ(position.y(), 2.0f);
  PhColor color;
  ASSERT_TRUE(cloud->readColor(0, color));
  EXPECT_NEAR(color.r, 1.0f, 1e-3f);
  EXPECT_NEAR(color.g, 0.0f, 1e-3f);

  msg.fields.pop_back();
  msg.fields.pop_back(); // no z
  EXPECT_FALSE(phRosPointCloud(msg, error));
}

TEST(RosDevice, SplitsArgumentsAsAShellWould) {
  const auto words = PhRosDeviceResource::splitArguments(
      "  -r image:=/cam  -p \"name:=a b\"\t-p x:=1 ");
  ASSERT_EQ(words.size(), 6u);
  EXPECT_EQ(words[1], "image:=/cam");
  EXPECT_EQ(words[3], "name:=a b");
  EXPECT_EQ(words[5], "x:=1");
  EXPECT_TRUE(PhRosDeviceResource::splitArguments("   ").empty());
}

TEST(RosDevice, ImpliedCameraInfoIsTheImagesSibling) {
  EXPECT_EQ(PhRosDeviceResource::siblingCameraInfo("/camera/image_raw"),
            "/camera/camera_info");
  EXPECT_EQ(PhRosDeviceResource::siblingCameraInfo("image"), "camera_info");
}

// What the device's nodes will publish is offered before they run, from
// their remappings; relative names land in the node's namespace.
TEST(RosDevice, OffersTheTopicsItsNodesAreRemappedOnto) {
  PhRosDeviceResource device;
  device.setNodeArguments("-r image:=/cam/image");
  EXPECT_TRUE(device.remappedTopics().empty()) << "no node, no topics";
  device.setNode("image_tools::Cam2Image");
  device.setNodeArguments(
      "-p burger_mode:=true -r image:=/cam/image -r __ns:=/robot "
      "-r __node:=camera -r info:=camera_info");
  device.setMoreNodes("# a comment\nother::Node --ros-args -r scan:=laser");
  const auto topics = device.remappedTopics();
  ASSERT_EQ(topics.size(), 3u);
  EXPECT_EQ(topics[0], "/cam/image");
  EXPECT_EQ(topics[1], "/robot/camera_info");
  EXPECT_EQ(topics[2], "/laser");
}

// ROS's base frame is x forward, y left, z up; the device frame the engine
// places sensors in is optical, x right, y down, z forward.
TEST(RosDevice, TurnsTfIntoTheDevicesOpticalFrame) {
  auto apply = [](const PhMatrix4f &m, const PhVector3f &p) {
    const auto q = m * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
    return PhVector3f(q(0), q(1), q(2));
  };

  // A camera's optical frame at the base, looking forward: the device's own
  // axes, so no turn at all.
  PhMatrix4f opticalAtBase = PhMatrix4f::Zero();
  opticalAtBase(0, 2) = 1.0f;  // optical z (forward) is base x
  opticalAtBase(1, 0) = -1.0f; // optical x (right) is base -y
  opticalAtBase(2, 1) = -1.0f; // optical y (down) is base -z
  opticalAtBase(3, 3) = 1.0f;
  opticalAtBase(0, 3) = 0.1f; // mounted 10 cm forward
  const PhMatrix4f camera = PhRosDeviceResource::rosToDevice(opticalAtBase);
  const PhMatrix3f turn = camera.block<3, 3>(0, 0);
  EXPECT_TRUE(turn.isApprox(PhMatrix3f::Identity(), 1e-6f));
  EXPECT_NEAR(camera(2, 3), 0.1f, 1e-6f); // forward is the device's +z

  // A scanner at the base: its forward is the device's forward, its left the
  // device's -x, its up the device's -y.
  const PhMatrix4f scanner =
      PhRosDeviceResource::rosToDevice(PhMatrix4f::Identity());
  EXPECT_TRUE(
      apply(scanner, PhVector3f(1, 0, 0)).isApprox(PhVector3f(0, 0, 1)));
  EXPECT_TRUE(
      apply(scanner, PhVector3f(0, 1, 0)).isApprox(PhVector3f(-1, 0, 0)));
  EXPECT_TRUE(
      apply(scanner, PhVector3f(0, 0, 1)).isApprox(PhVector3f(0, -1, 0)));
}

// A child process runs from a script that sets up what a sourced ROS shell
// has, then the command as written.
TEST(RosProcess, RunsTheCommandInAnEnvironmentLikeAROSShells) {
  const std::string script = PhRosProcess::script(
      "ros2 run demo_nodes_py talker --ros-args -p name:=100%", "/ros",
      "/shim");
#if defined(_WIN32)
  EXPECT_NE(script.find("local_setup.bat"), std::string::npos);
  EXPECT_NE(script.find("set \"PATH=/shim;%PATH%\""), std::string::npos)
      << "ros2 resolves through the shim first";
  EXPECT_NE(script.find("name:=100%%"), std::string::npos)
      << "a literal % survives the batch file";
#else
  EXPECT_NE(script.find(". \"/ros/setup.sh\""), std::string::npos);
  EXPECT_NE(script.find("exec ros2 run demo_nodes_py talker"),
            std::string::npos);
#endif
}

#if defined(_WIN32)
// An installation laid out somewhere other than where its Python launchers
// were written for: its environment is still found, and what is wrong is
// said with the link that fixes it.
TEST(RosRuntime, FindsAMovedEnvironmentAndSaysHowToLinkIt) {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "PhantomROSTest-moved";
  fs::remove_all(root);
  fs::create_directories(root / "Scripts");
  fs::create_directories(root / ".pixi" / "envs" / "default");
  std::ofstream(root / ".pixi" / "envs" / "default" / "python.exe") << "";
  std::ofstream(root / "Scripts" / "ros2-script.py")
      << "#!Z:\\nowhere_ws\\.pixi\\envs\\default\\python.exe\n";

  EXPECT_EQ(fs::path(PhRosRuntime::pixiEnvironment(root.string())),
            (root / ".pixi" / "envs" / "default").lexically_normal());
  const std::string problem =
      PhRosRuntime::pythonLauncherProblem(root.string());
  EXPECT_NE(problem.find("Z:\\nowhere_ws\\.pixi\\envs\\default\\python.exe"),
            std::string::npos);
  EXPECT_NE(problem.find("mklink /J \"Z:\\nowhere_ws\\.pixi\" \"" +
                         (root / ".pixi").string() + "\""),
            std::string::npos)
      << problem;

  // Where it points at something real, there is nothing to say.
  std::ofstream(root / "Scripts" / "ros2-script.py")
      << "#!" << (root / ".pixi" / "envs" / "default" / "python.exe").string()
      << "\n";
  EXPECT_EQ(PhRosRuntime::pythonLauncherProblem(root.string()), "");
  fs::remove_all(root);
}
#endif

TEST(RosDevice, OffersTheTopicsItsProcessesAreRemappedOnto) {
  PhRosDeviceResource device;
  device.setProcesses(
      "# off for now\n"
      "ros2 run image_tools cam2image --ros-args -r image:=/proc/image\n");
  const auto topics = device.remappedTopics();
  ASSERT_EQ(topics.size(), 1u);
  EXPECT_EQ(topics[0], "/proc/image");
}

TEST(RosValues, JsonKeepsTheDefinitionsOrderAndKinds) {
  PhRosValue twist = PhRosValue::object();
  PhRosValue linear = PhRosValue::object();
  linear.fields.emplace_back("x", PhRosValue::ofFloat(1.5));
  linear.fields.emplace_back("count", PhRosValue::ofUInt(3));
  twist.fields.emplace_back("linear", linear);
  twist.fields.emplace_back("name", PhRosValue::ofString("go"));
  twist.fields.emplace_back("on", PhRosValue::ofBool(true));
  const std::string json = PhRosValues::toJson(twist);
  EXPECT_EQ(json, R"({"linear":{"x":1.5,"count":3},"name":"go","on":true})");

  PhRosValue back;
  std::string error;
  ASSERT_TRUE(PhRosValues::fromJson(json, back, error)) << error;
  EXPECT_EQ(PhRosValues::toJson(back), json);
  EXPECT_FALSE(PhRosValues::fromJson("{not json", back, error));
}

// A uint64 field past INT64_MAX, and an int64 near its bottom, every digit.
TEST(RosValues, JsonKeeps64BitIntegersWhole) {
  const std::string json =
      R"({"id":18446744073709551614,"offset":-9223372036854775807})";
  PhRosValue back;
  std::string error;
  ASSERT_TRUE(PhRosValues::fromJson(json, back, error)) << error;
  ASSERT_TRUE(back.field("id"));
  EXPECT_EQ(back.field("id")->kind, PhRosValue::Kind::UInt);
  EXPECT_EQ(back.field("id")->unsignedInteger, 18446744073709551614u);
  ASSERT_TRUE(back.field("offset"));
  EXPECT_EQ(back.field("offset")->kind, PhRosValue::Kind::Int);
  EXPECT_EQ(back.field("offset")->integer, -9223372036854775807);
  EXPECT_EQ(PhRosValues::toJson(back), json);
}
TEST(RosValues, FieldsAreFoundAndPutByPath) {
  PhRosValue message = PhRosValue::object();
  std::string error;
  ASSERT_TRUE(PhRosValues::assign(message, "pose.position.z",
                                  PhRosValue::ofFloat(2.0), error))
      << error;
  ASSERT_TRUE(PhRosValues::assign(message, "position[2]",
                                  PhRosValue::ofFloat(0.5), error))
      << error;
  const PhRosValue *z = PhRosValues::find(message, "pose.position.z");
  ASSERT_TRUE(z);
  EXPECT_DOUBLE_EQ(z->real, 2.0);
  const PhRosValue *third = PhRosValues::find(message, "position[2]");
  ASSERT_TRUE(third);
  EXPECT_DOUBLE_EQ(third->real, 0.5);
  EXPECT_EQ(PhRosValues::find(message, "position")->items.size(), 3u);
  EXPECT_FALSE(PhRosValues::find(message, "pose.orientation"));
  EXPECT_FALSE(PhRosValues::assign(message, "pose..x", PhRosValue{}, error));

  // A pin carries a number, a flag or text; anything with parts as JSON.
  EXPECT_DOUBLE_EQ(PhRosValues::toVariant(*z).toReal(), 2.0);
  EXPECT_EQ(
      PhRosValues::toVariant(*PhRosValues::find(message, "pose")).toString(),
      R"({"position":{"z":2.0}})");
  EXPECT_EQ(PhRosValues::fromVariant(PhVariant(true)).kind,
            PhRosValue::Kind::Bool);
}

// A ROS pose seen in a scene: forward is +z, up is +y, left is -x, and a turn
// to the left swings the node's +z round to -x.
TEST(RosTf, PosesTurnIntoTheScenesAxes) {
  auto apply = [](const PhMatrix4f &m, const PhVector3f &p, float w) {
    const auto q = m * PhVector4f(p.x(), p.y(), p.z(), w);
    return PhVector3f(q(0), q(1), q(2));
  };
  PhMatrix4f pose = PhMatrix4f::Identity();
  pose(0, 3) = 2.0f; // 2 m forward
  pose(1, 3) = 1.0f; // 1 m left
  pose(2, 3) = 0.5f; // half a metre up
  // A quarter turn to the left about ROS's z (up): forward becomes left.
  pose(0, 0) = 0.0f;
  pose(0, 1) = -1.0f;
  pose(1, 0) = 1.0f;
  pose(1, 1) = 0.0f;
  const PhMatrix4f scene = PhRosTfComponent3d::rosToScene(pose);

  EXPECT_TRUE(apply(scene, PhVector3f::Zero(), 1.0f)
                  .isApprox(PhVector3f(-1.0f, 0.5f, 2.0f)));
  EXPECT_TRUE(
      apply(scene, PhVector3f(0, 0, 1), 0.0f).isApprox(PhVector3f(-1, 0, 0)))
      << "the node's forward is now the robot's: its old left";
  EXPECT_TRUE(
      apply(scene, PhVector3f(0, 1, 0), 0.0f).isApprox(PhVector3f(0, 1, 0)))
      << "up stays up";
  const PhMatrix3f turn = scene.block<3, 3>(0, 0);
  EXPECT_NEAR(turn.determinant(), 1.0f, 1e-5f) << "a rotation, not a mirror";
}

TEST(RosDevice, DeclaresASensorPerTopic) {
  PhRosDeviceResource device;
  EXPECT_TRUE(device.sensors().empty());
  device.setCameraTopic("/cam/image");
  device.setScanTopic("/scan");
  ASSERT_EQ(device.sensors().size(), 2u);
  EXPECT_TRUE(device.find<PhCameraSensor>("Camera"));
  EXPECT_TRUE(device.find<PhLaserScanSensor>("Scan"));
  device.setScanTopic("");
  EXPECT_EQ(device.sensors().size(), 1u);
}

// ── Against the installation ─────────────────────────────────────────────

class RosRuntimeTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    // A domain of its own, on this machine only, so a robot on the network
    // neither sees the test nor feeds it.
    PhEnvironment::set("ROS_DOMAIN_ID", "87");
    PhEnvironment::set("ROS_AUTOMATIC_DISCOVERY_RANGE", "LOCALHOST");
    PhRosRuntime::setBridgeDirectory(PH_ROS_TEST_BRIDGE_DIR);
  }

  static void TearDownTestSuite() { PhRosRuntime::shutdown(); }

  void SetUp() override {
    backend = PhRosRuntime::acquire();
    if (!backend)
      GTEST_SKIP() << "ROS 2 is not available: " << PhRosRuntime::status();
  }

  PhRosBackend *backend = nullptr;
};

// The newest message of a topic. ⚠️ Shared with the callback, never a variable
// of the test: one that is running goes on after the subscription is gone.
class Heard {
public:
  std::function<void(PhRosValue)> sink() const {
    return [newest = _newest](PhRosValue message) {
      std::lock_guard lock(newest->mutex);
      newest->message = std::move(message);
    };
  }
  std::optional<PhRosValue> message() const {
    std::lock_guard lock(_newest->mutex);
    return _newest->message;
  }

private:
  struct Newest {
    std::mutex mutex;
    std::optional<PhRosValue> message;
  };
  std::shared_ptr<Newest> _newest = std::make_shared<Newest>();
};

TEST_F(RosRuntimeTest, ListsTheInstalledComponents) {
  const auto types = backend->componentTypes();
  const bool talker = std::ranges::any_of(types, [](const auto &type) {
    return type.className == "demo_nodes_cpp::Talker" &&
           type.package == "demo_nodes_cpp";
  });
  EXPECT_TRUE(talker) << types.size() << " component types";
}

TEST_F(RosRuntimeTest, RefusesAnUnknownComponent) {
  std::string error;
  EXPECT_FALSE(backend->loadComponent("no_such_pkg::Node", {}, error));
  EXPECT_NE(error.find("no_such_pkg::Node"), std::string::npos);
}

// The whole way: a ROS camera driver loaded into this process, its picture
// arriving as the device's Camera sensor. image_tools' burger mode draws its
// own frames, so no camera is needed.
TEST_F(RosRuntimeTest, RunsACameraNodeAsADevice) {
  auto device = std::make_shared<PhRosDeviceResource>();
  device->setNode("image_tools::Cam2Image");
  device->setNodeArguments(
      "-p burger_mode:=true -p frequency:=30.0 -r image:=/ph_ros_test/image");
  device->setCameraTopic("/ph_ros_test/image");
  auto camera = device->find<PhCameraSensor>("Camera");
  ASSERT_TRUE(camera);
  device->enable();

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(20);
  PhCameraSensor::FramePtr frame;
  while (std::chrono::steady_clock::now() < deadline && !frame) {
    frame = camera->latest();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  const std::string status = device->status().message;
  device->disable();
  ASSERT_TRUE(frame) << "no frame; device status: " << status;
  ASSERT_TRUE(frame->image);
  EXPECT_EQ(frame->image->format(), PhPixelFormat::RGB8);
  EXPECT_GT(frame->image->width(), 0);
  EXPECT_GT(frame->stamp.deviceTimeNs, 0);
  EXPECT_TRUE(device->isStreaming() == false);
}

// A robot's camera where TF says it is mounted: a static transform from
// base_link to the camera's frame, broadcast by a node in this process, puts
// the Camera sensor half a metre ahead of the device's origin.
TEST_F(RosRuntimeTest, PlacesSensorsWhereTfSaysTheyAre) {
  auto device = std::make_shared<PhRosDeviceResource>();
  device->setNode("image_tools::Cam2Image");
  device->setNodeArguments("-p burger_mode:=true -p frequency:=30.0 "
                           "-p frame_id:=ph_test_cam "
                           "-r image:=/ph_ros_tf_test/image");
  device->setMoreNodes(
      "tf2_ros::StaticTransformBroadcasterNode -p frame_id:=ph_test_base "
      "-p child_frame_id:=ph_test_cam -p translation.x:=0.5 "
      "-r __node:=ph_test_tf");
  device->setCameraTopic("/ph_ros_tf_test/image");
  device->setDeviceFrame("ph_test_base");
  auto camera = device->find<PhCameraSensor>("Camera");
  ASSERT_TRUE(camera);
  device->enable();

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(20);
  PhMatrix4f pose = PhMatrix4f::Identity();
  while (std::chrono::steady_clock::now() < deadline) {
    pose = camera->toDevice();
    if (std::abs(pose(2, 3)) > 1e-3f)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const std::string status = device->status().message;
  device->disable();
  EXPECT_NEAR(pose(2, 3), 0.5f, 1e-4f) << "device status: " << status;
  EXPECT_NEAR(pose(0, 3), 0.0f, 1e-4f);
  EXPECT_NEAR(pose(1, 3), 0.0f, 1e-4f);
}

// How many processes of this program are running on the machine.
int runningCount(const std::string &program) {
  int count = 0;
#if defined(_WIN32)
  const std::wstring exe = std::filesystem::path(program + ".exe").wstring();
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Process32FirstW(snapshot, &entry); more;
       more = Process32NextW(snapshot, &entry))
    if (_wcsicmp(entry.szExeFile, exe.c_str()) == 0)
      ++count;
  CloseHandle(snapshot);
#else
  for (const auto &dir : std::filesystem::directory_iterator("/proc")) {
    std::ifstream comm(dir.path() / "comm");
    std::string name;
    if (comm >> name && name == program)
      ++count;
  }
#endif
  return count;
}

// A node that is not loaded into this process: `ros2 run` starts the camera
// driver as a child (through the installation's CLI, which starts it as a
// grandchild), its picture arrives all the same, and stopping the device ends
// the whole tree.
TEST_F(RosRuntimeTest, RunsACommandAsAChildProcessAndEndsItWithTheDevice) {
  const int before = runningCount("cam2image");
  auto device = std::make_shared<PhRosDeviceResource>();
  device->setProcesses(
      "ros2 run image_tools cam2image --ros-args -p burger_mode:=true "
      "-p frequency:=30.0 -r image:=/ph_ros_proc_test/image "
      "-r __node:=ph_proc_cam");
  device->setCameraTopic("/ph_ros_proc_test/image");
  auto camera = device->find<PhCameraSensor>("Camera");
  ASSERT_TRUE(camera);
  device->enable();

  // The CLI is Python and starts the driver itself: give it time.
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(40);
  while (std::chrono::steady_clock::now() < deadline &&
         camera->frameCount() < 3)
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const std::string status = device->status().message;
  EXPECT_GE(camera->frameCount(), 3u) << "device status: " << status;
  EXPECT_EQ(runningCount("cam2image"), before + 1);

  device->disable();
  const auto gone = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < gone &&
         runningCount("cam2image") > before)
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(runningCount("cam2image"), before)
      << "the driver outlived the device";
}

// A Python node, which only a child process can run: the talker comes up,
// joins this process's domain and its topic appears in the graph here.
TEST_F(RosRuntimeTest, RunsAPythonNodeAsAChildProcess) {
  if (const std::string problem =
          PhRosRuntime::pythonLauncherProblem(PhRosRuntime::rosRoot());
      !problem.empty())
    GTEST_SKIP() << problem;
  auto device = std::make_shared<PhRosDeviceResource>();
  device->setProcesses("ros2 run demo_nodes_py talker --ros-args "
                       "-r chatter:=/ph_ros_py_test/chatter "
                       "-r __node:=ph_py_talker");
  device->enable();

  const auto seen = [&] {
    for (const PhRosTopic &topic : backend->topics())
      if (topic.name == "/ph_ros_py_test/chatter")
        return true;
    return false;
  };
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(40);
  bool appeared = false;
  while (std::chrono::steady_clock::now() < deadline && !(appeared = seen()))
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const std::string status = device->status().message;
  // Asked before the process is stopped: its topic goes with it.
  device->disable();
  ASSERT_TRUE(appeared) << "device status: " << status;
}

TEST_F(RosRuntimeTest, KnowsEveryInstalledMessageType) {
  const auto types = backend->messageTypes();
  EXPECT_NE(std::ranges::find(types, "geometry_msgs/msg/Twist"), types.end());
  EXPECT_NE(std::ranges::find(types, "std_msgs/msg/String"), types.end());

  std::string error;
  auto twist = backend->defaultMessage("geometry_msgs/msg/Twist", error);
  ASSERT_TRUE(twist) << error;
  EXPECT_EQ(PhRosValues::toJson(*twist),
            R"({"linear":{"x":0.0,"y":0.0,"z":0.0},)"
            R"("angular":{"x":0.0,"y":0.0,"z":0.0}})");
  EXPECT_FALSE(backend->defaultMessage("no_pkg/msg/Nothing", error));
}

// Any type, both ways: a Twist built from a JSON message and one field pin,
// published by one node and read back field by field by another.
TEST_F(RosRuntimeTest, PublishNodeReachesSubscribeNode) {
  const std::string topic = "/ph_ros_generic_test/cmd_vel";
  PhRosSubscribeNode subscriber;
  subscriber.setTopic(topic);
  subscriber.setType("geometry_msgs/msg/Twist");
  subscriber.setFields({"linear.x", "angular.z"});
  ASSERT_TRUE(subscriber.findOutput("linear.x"));
  subscriber.loadNode();
  subscriber.process();
  EXPECT_NE(subscriber.status().find("subscribed"), std::string::npos)
      << subscriber.status();

  PhRosPublishNode publisher;
  publisher.setTopic(topic);
  publisher.setType("geometry_msgs/msg/Twist");
  publisher.setFields({"linear.x"});
  ASSERT_TRUE(publisher.findInput("linear.x"));
  publisher.findInput("message")->setValue(
      PhVariant(std::string(R"({"angular":{"z":-0.25}})")));
  publisher.findInput("linear.x")->setValue(PhVariant(1.5));
  EXPECT_NE(publisher.messageTemplate().find("\"angular\""), std::string::npos);

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (std::chrono::steady_clock::now() < deadline &&
         !subscriber.findOutput("linear.x")->value().isValid()) {
    publisher.process();
    subscriber.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  EXPECT_EQ(publisher.findOutput("error")->value().toString(), "");
  ASSERT_TRUE(subscriber.findOutput("linear.x")->value().isValid())
      << publisher.status() << " / " << subscriber.status();
  EXPECT_DOUBLE_EQ(subscriber.findOutput("linear.x")->value().toReal(), 1.5);
  EXPECT_DOUBLE_EQ(subscriber.findOutput("angular.z")->value().toReal(), -0.25);
  EXPECT_NE(subscriber.findOutput("message")->value().toString().find(
                R"("linear":{"x":1.5)"),
            std::string::npos);

  // A field the type does not have is said, not sent.
  PhRosPublishNode wrong;
  wrong.setTopic(topic);
  wrong.setType("geometry_msgs/msg/Twist");
  wrong.setFields({"linear.q"});
  wrong.findInput("linear.q")->setValue(PhVariant(1.0));
  wrong.process();
  EXPECT_NE(wrong.findOutput("error")->value().toString().find("linear.q"),
            std::string::npos)
      << wrong.findOutput("error")->value().toString();
  subscriber.unloadNode();
}

// Another process's topic, its type left to the graph: the Python talker's
// example_interfaces/String arrives, and its text is on the "data" pin.
TEST_F(RosRuntimeTest, SubscribeNodeReadsAnotherProcesssTopicOfAnyType) {
  if (const std::string problem =
          PhRosRuntime::pythonLauncherProblem(PhRosRuntime::rosRoot());
      !problem.empty())
    GTEST_SKIP() << problem;
  auto device = std::make_shared<PhRosDeviceResource>();
  device->setProcesses("ros2 run demo_nodes_py talker --ros-args "
                       "-r chatter:=/ph_ros_generic_test/chatter");
  device->enable();

  PhRosSubscribeNode subscriber;
  subscriber.setTopic("/ph_ros_generic_test/chatter");
  subscriber.setFields({"data"});
  subscriber.loadNode();
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(40);
  while (std::chrono::steady_clock::now() < deadline &&
         !subscriber.findOutput("data")->value().isValid()) {
    subscriber.process(); // retries until the topic is in the graph
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  const std::string status = subscriber.status();
  subscriber.unloadNode();
  device->disable();
  ASSERT_TRUE(subscriber.findOutput("data")->value().isValid())
      << "subscriber status: " << status;
  EXPECT_NE(
      subscriber.findOutput("data")->value().toString().find("Hello World"),
      std::string::npos);
}

// A robot in the world as TF has it -- 2 m ahead, turned a quarter to the
// left -- and the node following it there.
TEST_F(RosRuntimeTest, TfComponentMovesItsNodeToTheFrame) {
  auto device = std::make_shared<PhRosDeviceResource>();
  device->setMoreNodes(
      "tf2_ros::StaticTransformBroadcasterNode -p frame_id:=ph_tf_world "
      "-p child_frame_id:=ph_tf_robot -p translation.x:=2.0 "
      "-p rotation.z:=0.70710678 -p rotation.w:=0.70710678 "
      "-r __node:=ph_tf_robot_pose");
  device->enable();

  auto node = std::make_shared<PhNode3d>("robot");
  auto follower = std::make_shared<PhRosTfComponent3d>();
  follower->setFrame("ph_tf_robot");
  follower->setReferenceFrame("ph_tf_world");
  node->addComponent(follower);
  EXPECT_TRUE(follower->hasLiveContent());
  follower->loadNode();

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (std::chrono::steady_clock::now() < deadline &&
         node->transform().position().norm() < 1e-3f) {
    follower->updateNodeContent();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const std::string status = follower->status().message;
  follower->unloadNode();
  device->disable();

  const PhVector3f position = node->transform().position();
  EXPECT_NEAR(position.z(), 2.0f, 1e-4f) << "status: " << status;
  EXPECT_NEAR(position.x(), 0.0f, 1e-4f);
  const PhVector3f forward =
      node->transform().rotation() * PhVector3f(0.0f, 0.0f, 1.0f);
  EXPECT_TRUE(forward.isApprox(PhVector3f(-1.0f, 0.0f, 0.0f), 1e-4f))
      << forward.transpose();
}

namespace {

// What a SLAM offers, published by hand.
class FakeSlam : public PhSensorSourceResource {
public:
  std::shared_ptr<PhOccupancyGridSensor> occupancy =
      std::make_shared<PhOccupancyGridSensor>("Occupancy");
  std::shared_ptr<PhPoseSensor> pose = std::make_shared<PhPoseSensor>("Pose");
  FakeSlam() { setSensors({occupancy, pose}); }
};

} // namespace

// A map published before anyone listens is still there for a planner that
// subscribes later (latched), turned onto ROS's floor; the pose goes on /tf.
TEST_F(RosRuntimeTest, PublisherSendsAMapAndAPoseToRos) {
  auto slam = std::make_shared<FakeSlam>();
  PhOccupancyGridFrame grid;
  grid.width = 3;
  grid.height = 2;
  grid.cellSize = 0.5f;
  grid.cells = {0, 100, -1, 100, 0, 0};
  slam->occupancy->publish(grid);

  PhRosPublisherResource publisher;
  publisher.setTopicNamespace("/ph_ros_publisher_test");
  publisher.setTopics("Occupancy /ph_ros_publisher_test/map");
  publisher.setTfChildFrame("ph_publisher_camera");
  publisher.setSource(PhRef<PhSensorSourceResource>(slam));
  publisher.setPublishing(true);

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (std::chrono::steady_clock::now() < deadline &&
         publisher.status().severity != PhSeverity::Ok)
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  ASSERT_EQ(publisher.status().severity, PhSeverity::Ok)
      << publisher.status().message;
  EXPECT_NE(publisher.status().message.find("/ph_ros_publisher_test/pose"),
            std::string::npos)
      << publisher.status().message;

  const Heard heard;
  std::string error;
  auto subscription = backend->subscribeMessage("/ph_ros_publisher_test/map",
                                                "nav_msgs/msg/OccupancyGrid",
                                                heard.sink(), error);
  ASSERT_TRUE(subscription) << error;

  std::optional<PhMatrix4f> camera;
  while (std::chrono::steady_clock::now() < deadline) {
    PhPoseFrame where;
    where.position = PhVector3f(1.0f, 2.0f, 3.0f);
    slam->pose->publish(where);
    camera = backend->lookupTransform("map", "ph_publisher_camera");
    if (heard.message() && camera)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  publisher.setPublishing(false);

  const auto received = heard.message();
  ASSERT_TRUE(received) << publisher.status().message;
  const PhRosValue *info = received->field("info");
  ASSERT_TRUE(info);
  EXPECT_EQ(info->field("width")->asDouble(), 2.0);
  EXPECT_EQ(info->field("height")->asDouble(), 3.0);
  EXPECT_FLOAT_EQ(info->field("resolution")->asDouble(), 0.5);
  EXPECT_EQ(received->field("header")->field("frame_id")->text, "map");
  const PhRosValue *data = received->field("data");
  ASSERT_TRUE(data);
  ASSERT_EQ(data->items.size(), 6u);
  int occupied = 0;
  for (const PhRosValue &cell : data->items)
    occupied += cell.asDouble() == 100.0;
  EXPECT_EQ(occupied, 2);

  ASSERT_TRUE(camera) << "no TF from the pose";
  // Scene (1, 2, 3) -- right, up, forward -- is ROS (3, -1, 2).
  EXPECT_NEAR((*camera)(0, 3), 3.0f, 1e-4f);
  EXPECT_NEAR((*camera)(1, 3), -1.0f, 1e-4f);
  EXPECT_NEAR((*camera)(2, 3), 2.0f, 1e-4f);
}

namespace {

// What a change detector offers.
class FakeChanges : public PhSensorSourceResource {
public:
  std::shared_ptr<PhObjectSensor> objects =
      std::make_shared<PhObjectSensor>("Objects");
  FakeChanges() { setSensors({objects}); }
};

} // namespace

// Objects reach ROS twice: as detections a robot's code reads, and as markers
// RViz draws. Read back by ROS itself, so a field out of place fails here.
TEST_F(RosRuntimeTest, PublisherSendsObjectsAsDetectionsAndMarkers) {
  auto changes = std::make_shared<FakeChanges>();
  PhRosPublisherResource publisher;
  publisher.setTopicNamespace("/ph_ros_objects_test");
  publisher.setSource(PhRef<PhSensorSourceResource>(changes));
  publisher.setPublishing(true);

  const Heard heardDetections, heardMarkers;
  // vision_msgs is not part of every install -- the Windows binary release has
  // none -- and the publisher sends the markers without it, so they are still
  // checked; only the detections wait for an install that has the type.
  std::string withoutDetections;
  auto onDetections = backend->subscribeMessage(
      "/ph_ros_objects_test/objects", "vision_msgs/msg/Detection3DArray",
      heardDetections.sink(), withoutDetections);
  std::string error;
  auto onMarkers = backend->subscribeMessage(
      "/ph_ros_objects_test/objects_markers",
      "visualization_msgs/msg/MarkerArray", heardMarkers.sink(), error);
  ASSERT_TRUE(onMarkers) << error;

  PhObjectFrame frame;
  PhTrackedObject crate;
  crate.id = 3;
  crate.label = "added";
  crate.score = 1.0f;
  crate.position = PhVector3f(1.0f, 0.0f, 2.0f);
  crate.width = 0.4f;
  crate.depth = 0.6f;
  crate.height = 0.5f;
  frame.objects = {crate};
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (std::chrono::steady_clock::now() < deadline) {
    changes->objects->publish(frame);
    if ((heardDetections.message() || !onDetections) && heardMarkers.message())
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const std::string status = publisher.status().message;
  publisher.setPublishing(false);

  const auto detections = heardDetections.message();
  const auto markers = heardMarkers.message();
  ASSERT_TRUE(markers) << status;
  const PhRosValue *drawn = markers->field("markers");
  ASSERT_TRUE(drawn);
  ASSERT_EQ(drawn->items.size(), 3u);
  EXPECT_EQ(drawn->items[0].field("action")->asDouble(), 3.0);
  EXPECT_EQ(drawn->items[1].field("type")->asDouble(), 1.0);
  EXPECT_NEAR(drawn->items[1].field("scale")->field("z")->asDouble(), 0.5,
              1e-6);
  EXPECT_EQ(drawn->items[2].field("text")->text, "added 3");

  if (!onDetections) {
    // Only a missing package is a reason; anything else is a failure.
    ASSERT_NE(withoutDetections.find("no installed package"), std::string::npos)
        << withoutDetections;
    GTEST_SKIP() << "markers checked; detections not: " << withoutDetections;
  }
  ASSERT_TRUE(detections) << status;
  const PhRosValue *list = detections->field("detections");
  ASSERT_TRUE(list);
  ASSERT_EQ(list->items.size(), 1u);
  const PhRosValue &one = list->items[0];
  EXPECT_EQ(one.field("id")->text, "3");
  const PhRosValue *results = one.field("results");
  ASSERT_TRUE(results);
  ASSERT_EQ(results->items.size(), 1u);
  EXPECT_EQ(results->items[0].field("hypothesis")->field("class_id")->text,
            "added");
  const PhRosValue *bbox = one.field("bbox");
  ASSERT_TRUE(bbox);
  const PhRosValue *centre = bbox->field("center")->field("position");
  EXPECT_NEAR(centre->field("x")->asDouble(), 2.0, 1e-6);
  EXPECT_NEAR(centre->field("y")->asDouble(), -1.0, 1e-6);
  EXPECT_NEAR(centre->field("z")->asDouble(), 0.25, 1e-6);
  EXPECT_NEAR(bbox->field("size")->field("x")->asDouble(), 0.6, 1e-6);
}

// A robot's odometry topic becomes the device's Odometry sensor, in a scene's
// axes: 2 m forward in ROS is 2 m along the scene's z.
TEST_F(RosRuntimeTest, OdometryTopicBecomesAPoseSensor) {
  const std::string topic = "/ph_ros_odometry_test/odom";
  std::string error;
  auto publisher = backend->advertise(topic, "nav_msgs/msg/Odometry",
                                      PhRosQos::Default, error);
  ASSERT_TRUE(publisher) << error;

  auto device = std::make_shared<PhRosDeviceResource>();
  device->setOdometryTopic(topic);
  device->enable();
  auto odometry = device->find<PhPoseSensor>("Odometry");
  ASSERT_TRUE(odometry);

  PhRosValue x = PhRosValue::object();
  x.fields.emplace_back("x", PhRosValue::ofFloat(2.0));
  PhRosValue inner = PhRosValue::object();
  inner.fields.emplace_back("position", x);
  PhRosValue pose = PhRosValue::object();
  pose.fields.emplace_back("pose", inner);
  PhRosValue message = PhRosValue::object();
  message.fields.emplace_back("pose", pose);

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (std::chrono::steady_clock::now() < deadline && !odometry->latest()) {
    ASSERT_TRUE(publisher->publish(message, error)) << error;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const auto latest = odometry->latest();
  device->disable();
  ASSERT_TRUE(latest) << device->status().message;
  EXPECT_TRUE(latest->position.isApprox(PhVector3f(0.0f, 0.0f, 2.0f), 1e-5f))
      << latest->position.transpose();
}
