#include "device/sensor/PhSensorRecording.hpp"

#include "core/PhHostClock.hpp"
#include "core/PhImage.hpp"
#include "device/actuator/PhJointStates.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "device/sensor/PhValues.hpp"
#include "os/PhFilePath.hpp"
#include "resource/cv/PhObjectTrackerResource.hpp"
#include "resource/device/PhSensorPlaybackResource.hpp"
#include "resource/device/PhSensorRecorderResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <limits>
#include <numbers>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

// A kind with no codec: left out of a take.
struct UnwrittenFrame {
  static constexpr const char *kKind = "Unwritten";
  PhSensorStamp stamp;
};
using UnwrittenSensor = PhSensorOf<UnwrittenFrame>;

class FakeScanner final : public PhSensorSourceResource {
public:
  FakeScanner() {
    scan->setToDevice(phSensorScannerToOptical());
    setSensors({scan, unwritten});
  }
  std::shared_ptr<PhLaserScanSensor> scan =
      std::make_shared<PhLaserScanSensor>("Scan");
  std::shared_ptr<UnwrittenSensor> unwritten =
      std::make_shared<UnwrittenSensor>("Other");
};

// 360 rays a turn; `index` makes each scan different from the last.
PhLaserScanFrame scanNumbered(int index, int64_t hostTimeNs = 0) {
  PhLaserScanFrame frame;
  frame.stamp.hostTimeNs = hostTimeNs;
  frame.stamp.sequence = static_cast<uint64_t>(index);
  frame.angleMin = -std::numbers::pi_v<float>;
  frame.angleIncrement = 2.0f * std::numbers::pi_v<float> / 360.0f;
  frame.minRange = 0.05f;
  frame.maxRange = 30.0f;
  frame.ranges.resize(360);
  frame.intensities.resize(360);
  for (int i = 0; i < 360; ++i) {
    frame.ranges[i] = i % 7 == 0 ? 0.0f : 1.0f + 0.01f * index + 0.001f * i;
    frame.intensities[i] = static_cast<float>(i + index);
  }
  return frame;
}

// Someone standing 2 m straight ahead of the scanner, nothing else.
PhLaserScanFrame scanOfSomeone() {
  PhLaserScanFrame frame = scanNumbered(0);
  frame.intensities.clear();
  for (int i = 0; i < 360; ++i) {
    const float angle = frame.angleMin + frame.angleIncrement * i;
    frame.ranges[i] = std::abs(angle) < 0.06f ? 2.0f : 0.0f;
  }
  return frame;
}

bool waitFor(const std::function<bool()> &condition, double seconds = 6.0) {
  const auto start = std::chrono::steady_clock::now();
  while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
             .count() < seconds) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

std::filesystem::path testFile(const std::string &name) {
  return PhFilePath::userRoot() / name;
}

} // namespace

// The bytes are sensor_msgs/LaserScan as ROS 2 writes them, so other tools
// read them: spelled out here from the CDR rules, not from the writer.
TEST(PhSensorRecording, AScanIsWrittenAsRos2Writes) {
  PhLaserScanSensor sensor("Scan");
  PhLaserScanFrame frame;
  frame.stamp.hostTimeNs = 5'000'000'250;
  frame.angleMin = -1.0f;
  frame.angleIncrement = 0.5f;
  frame.minRange = 0.1f;
  frame.maxRange = 10.0f;
  frame.ranges = {2.0f, 0.0f, 3.0f};
  sensor.publish(frame);

  const auto codec = phSensorRecordingCodec("LaserScan");
  ASSERT_TRUE(codec);
  EXPECT_STREQ(codec->schemaName(), "sensor_msgs/msg/LaserScan");
  uint64_t seen = 0;
  std::vector<PhRecordedSample> samples;
  EXPECT_EQ(codec->take(sensor, seen, "scan", 1'000'000'000, samples), 0u);
  ASSERT_EQ(samples.size(), 1u);
  EXPECT_EQ(seen, 1u);

  std::vector<std::byte> expected;
  const auto put = [&](const void *data, size_t size) {
    const auto *bytes = static_cast<const std::byte *>(data);
    expected.insert(expected.end(), bytes, bytes + size);
  };
  const auto putU32 = [&](uint32_t v) { put(&v, 4); };
  const auto putF32 = [&](float v) { put(&v, 4); };
  put("\x00\x01\x00\x00", 4); // CDR, little endian
  putU32(6);                  // sec: 5 s of host time + 1 s to the epoch
  putU32(250);                // nanosec
  putU32(5);                  // "scan" and its terminator
  put("scan\0", 5);
  put("\0\0\0", 3); // to the next 4
  putF32(-1.0f);    // angle_min
  putF32(0.0f);     // angle_max: -1 + 2 * 0.5
  putF32(0.5f);     // angle_increment
  putF32(0.0f);     // time_increment
  putF32(0.0f);     // scan_time
  putF32(0.1f);     // range_min
  putF32(10.0f);    // range_max
  putU32(3);
  putF32(2.0f);
  putF32(std::numeric_limits<float>::infinity()); // no return (REP 117)
  putF32(3.0f);
  putU32(0); // no intensities
  EXPECT_EQ(samples[0].data, expected);
  EXPECT_EQ(samples[0].timeNs, 6'000'000'250);

  // And back: no return is 0 again.
  PhLaserScanSensor played("Scan");
  ASSERT_TRUE(codec->play(played, samples[0].data, 7));
  const auto back = played.latest();
  ASSERT_TRUE(back);
  EXPECT_EQ(back->ranges, frame.ranges);
  EXPECT_EQ(back->angleMin, -1.0f);
  EXPECT_EQ(back->angleIncrement, 0.5f);
  EXPECT_EQ(back->stamp.sequence, 7u);
  EXPECT_GT(back->stamp.hostTimeNs, 0); // when it was played
}

TEST(PhSensorRecording, SamplesThatFellOutOfTheHistoryAreCounted) {
  PhLaserScanSensor sensor("Scan"); // keeps one
  const auto codec = phSensorRecordingCodec("LaserScan");
  uint64_t seen = 0;
  std::vector<PhRecordedSample> samples;
  for (int i = 0; i < 3; ++i)
    sensor.publish(scanNumbered(i));
  EXPECT_EQ(codec->take(sensor, seen, "scan", 0, samples), 2u);
  EXPECT_EQ(samples.size(), 1u);
  EXPECT_EQ(seen, 3u);
  samples.clear();
  EXPECT_EQ(codec->take(sensor, seen, "scan", 0, samples), 0u);
  EXPECT_TRUE(samples.empty());
}

TEST(PhSensorRecording, ATakeReadsBackAsItWasRecorded) {
  auto device = std::make_shared<FakeScanner>();
  const auto file = testFile("take.mcap");
  std::string error;
  {
    PhSensorRecordingWriter writer;
    ASSERT_TRUE(writer.open(file, "FakeScanner", "Lab", error)) << error;
    // What was there before the take is not part of it.
    device->scan->publish(scanNumbered(-1, 1));
    EXPECT_TRUE(writer.record(*device->scan));
    EXPECT_FALSE(writer.record(*device->unwritten));
    for (int i = 0; i < 50; ++i) {
      device->scan->publish(
          scanNumbered(i, 1'000'000'000 + int64_t{i} * 25'000'000));
      writer.record(*device->scan);
    }
    EXPECT_EQ(writer.counts().messages, 50u);
    EXPECT_EQ(writer.counts().lost, 0u);
    writer.close();
  }

  // To open in other tools (Foxglove, the mcap Python library).
  if (const char *dump = std::getenv("PHANTOM_SENSOR_RECORDING_DUMP"))
    std::filesystem::copy_file(
        file, std::filesystem::path(dump) / "take.mcap",
        std::filesystem::copy_options::overwrite_existing);

  PhSensorRecordingReader reader;
  ASSERT_TRUE(reader.open(file, error)) << error;
  ASSERT_EQ(reader.sensors().size(), 1u);
  const PhRecordedSensor &sensor = reader.sensors()[0];
  EXPECT_EQ(sensor.kind, "LaserScan");
  EXPECT_EQ(sensor.name, "Scan");
  EXPECT_TRUE(sensor.readable);
  EXPECT_EQ(sensor.messages, 50u);
  EXPECT_TRUE(sensor.toDevice.isApprox(phSensorScannerToOptical()));
  EXPECT_EQ(reader.deviceType(), "FakeScanner");
  EXPECT_EQ(reader.endNs() - reader.startNs(), 49 * 25'000'000);

  const auto codec = phSensorRecordingCodec("LaserScan");
  PhLaserScanSensor played("Scan", 64);
  int index = 0;
  int64_t last = 0;
  ASSERT_TRUE(reader.read(0, [&](size_t which, int64_t timeNs, uint64_t,
                                 std::span<const std::byte> data) {
    EXPECT_EQ(which, 0u);
    EXPECT_GE(timeNs, last);
    last = timeNs;
    EXPECT_TRUE(codec->play(played, data, 0));
    const auto frame = played.latest();
    const PhLaserScanFrame wanted = scanNumbered(index++);
    EXPECT_EQ(frame->ranges, wanted.ranges);
    EXPECT_EQ(frame->intensities, wanted.intensities);
    EXPECT_FLOAT_EQ(frame->angleIncrement, wanted.angleIncrement);
    return true;
  }));
  EXPECT_EQ(index, 50);

  // From a time on.
  int fromHalfway = 0;
  reader.read(reader.startNs() + 25 * 25'000'000,
              [&](size_t, int64_t, uint64_t, std::span<const std::byte>) {
                ++fromHalfway;
                return true;
              });
  EXPECT_EQ(fromHalfway, 25);
}

// A servo bus's cycles, for fitting an actuator model offline: every joint's
// values back as they were, the ones not reported still NaN, the faults kept.
TEST(PhSensorRecording, JointStatesReadBack) {
  const auto file = testFile("joints.mcap");
  std::string error;
  PhJointStateSensor joints("Joints", 64);
  const auto frameAt = [](int i) {
    PhJointStateFrame frame;
    frame.stamp.hostTimeNs = 1'000'000'000 + int64_t{i} * 10'000'000;
    for (const char *name : {"FL_hip_joint", "FL_thigh_joint"}) {
      PhJointState joint;
      joint.name = name;
      joint.position = 0.01f * i;
      joint.velocity = -0.5f;
      joint.goal = 0.02f * i;
      joint.load = 0.25f;
      joint.temperature = 31.0f;
      joint.voltage = 11.8f;
      joint.current = 0.4f;
      joint.fault = i == 7 ? 0x20u : 0u;
      frame.joints.push_back(joint);
    }
    return frame;
  };
  {
    PhSensorRecordingWriter writer;
    ASSERT_TRUE(writer.open(file, "Rig", "Rig", error)) << error;
    writer.record(joints); // the take starts here
    for (int i = 0; i < 20; ++i) {
      joints.publish(frameAt(i));
      EXPECT_TRUE(writer.record(joints));
    }
    EXPECT_EQ(writer.counts().messages, 20u);
    writer.close();
  }
  // To read with other tools (the mcap Python library, Foxglove).
  if (const char *dump = std::getenv("PHANTOM_SENSOR_RECORDING_DUMP"))
    std::filesystem::copy_file(
        file, std::filesystem::path(dump) / "joints.mcap",
        std::filesystem::copy_options::overwrite_existing);
  PhSensorRecordingReader reader;
  ASSERT_TRUE(reader.open(file, error)) << error;
  ASSERT_EQ(reader.sensors().size(), 1u);
  EXPECT_EQ(reader.sensors()[0].kind, "JointStates");
  const auto codec = phSensorRecordingCodec("JointStates");
  ASSERT_TRUE(codec);
  const auto played = codec->makeSensor("Joints");
  auto &typed = static_cast<PhJointStateSensor &>(*played);
  int index = 0;
  ASSERT_TRUE(reader.read(
      0, [&](size_t, int64_t, uint64_t, std::span<const std::byte> data) {
        EXPECT_TRUE(codec->play(*played, data, 0));
        const auto frame = typed.latest();
        const PhJointStateFrame wanted = frameAt(index++);
        EXPECT_EQ(frame->joints.size(), 2u);
        for (size_t j = 0; j < frame->joints.size(); ++j) {
          const PhJointState &got = frame->joints[j];
          const PhJointState &want = wanted.joints[j];
          EXPECT_EQ(got.name, want.name);
          EXPECT_FLOAT_EQ(got.position, want.position);
          EXPECT_FLOAT_EQ(got.goal, want.goal);
          EXPECT_FLOAT_EQ(got.current, want.current);
          EXPECT_TRUE(std::isnan(got.effort)) << "not reported stays unknown";
          EXPECT_EQ(got.fault, want.fault);
        }
        return true;
      }));
  EXPECT_EQ(index, 20);
}

// A depth camera's take, for running what reads it (a SLAM) again on the same
// walk: depth to the millimetre, the colour as JPEG close to what it was, the
// lens, and every IMU sample between two frames.
TEST(PhSensorRecording, ADepthCameraAndItsImuReadBack) {
  constexpr int w = 64, h = 48;
  PhDepthSensor depth("Depth");
  PhImuSensor imu("IMU", 512);
  PhMatrix4f imuPose = PhMatrix4f::Identity();
  imuPose(0, 3) = 0.0055f;
  imu.setToDevice(imuPose);

  PhDepthFrame frame;
  frame.stamp.hostTimeNs = 1'000'000'000;
  auto metres = std::make_shared<PhImage>(w, h, PhPixelFormat::R32F);
  auto color = std::make_shared<PhImage>(w, h, PhPixelFormat::RGB8);
  for (int i = 0; i < w * h; ++i) {
    reinterpret_cast<float *>(metres->data())[i] =
        i % 9 == 0 ? 0.0f : 0.5f + 0.001234f * i;
    color->data()[i * 3] = static_cast<uint8_t>((i % w) * 3);
    color->data()[i * 3 + 1] = 120;
    color->data()[i * 3 + 2] = 60;
  }
  frame.depth = metres;
  frame.color = color;
  frame.intrinsics = PhCameraIntrinsics::fromFovY(w, h, 1.0f);
  frame.intrinsics.distortion = PhLensDistortion::BrownConrady;
  frame.intrinsics.coeffs[0] = 0.1f;
  frame.maxRange = 6.0f;

  const auto file = testFile("depth_take.mcap");
  std::string error;
  {
    PhSensorRecordingWriter writer;
    ASSERT_TRUE(writer.open(file, "FakeCamera", "Lab", error)) << error;
    EXPECT_TRUE(writer.record(depth));
    EXPECT_TRUE(writer.record(imu));
    for (int i = 0; i < 20; ++i) {
      PhImuFrame sample;
      sample.stamp.hostTimeNs = 1'000'000'000 + int64_t{i} * 2'500'000;
      sample.gyro = PhVector3f(0.01f * i, -0.2f, 0.3f);
      sample.accel = PhVector3f(0.0f, -9.81f, 0.1f * i);
      sample.hasGyro = i % 2 == 0;
      sample.hasAccel = i % 2 == 1;
      imu.publish(sample);
    }
    depth.publish(frame);
    writer.record(depth);
    writer.record(imu);
    EXPECT_EQ(writer.counts().messages, 21u);
    writer.close();
  }

  PhSensorRecordingReader reader;
  ASSERT_TRUE(reader.open(file, error)) << error;
  ASSERT_EQ(reader.sensors().size(), 2u);
  PhDepthSensor playedDepth("Depth");
  PhImuSensor playedImu("IMU", 512);
  size_t imuAt = reader.sensors()[0].kind == "Imu" ? 0 : 1;
  EXPECT_TRUE(reader.sensors()[imuAt].toDevice.isApprox(imuPose));
  int imuSamples = 0;
  ASSERT_TRUE(reader.read(0, [&](size_t which, int64_t, uint64_t,
                                 std::span<const std::byte> data) {
    const auto &kind = reader.sensors()[which].kind;
    if (kind == "Imu") {
      EXPECT_TRUE(phSensorRecordingCodec("Imu")->play(playedImu, data, 0));
      const auto got = playedImu.latest();
      EXPECT_EQ(got->hasGyro, imuSamples % 2 == 0);
      EXPECT_EQ(got->hasAccel, imuSamples % 2 == 1);
      EXPECT_FLOAT_EQ(got->accel.z(), 0.1f * imuSamples);
      ++imuSamples;
    } else {
      EXPECT_TRUE(phSensorRecordingCodec("Depth")->play(playedDepth, data, 0));
    }
    return true;
  }));
  EXPECT_EQ(imuSamples, 20);

  const auto got = playedDepth.latest();
  ASSERT_TRUE(got && got->depth && got->color);
  EXPECT_EQ(got->intrinsics.width, w);
  EXPECT_FLOAT_EQ(got->intrinsics.fx, frame.intrinsics.fx);
  EXPECT_EQ(got->intrinsics.distortion, PhLensDistortion::BrownConrady);
  EXPECT_FLOAT_EQ(got->intrinsics.coeffs[0], 0.1f);
  EXPECT_FLOAT_EQ(got->maxRange, 6.0f);
  for (int i = 0; i < w * h; ++i)
    ASSERT_NEAR(reinterpret_cast<const float *>(got->depth->data())[i],
                reinterpret_cast<const float *>(metres->data())[i], 0.00051f)
        << i;
  EXPECT_EQ(got->color->format(), PhPixelFormat::RGB8);
  EXPECT_NEAR(got->color->data()[1], 120, 6);
  // Windows deletes no file that is open.
  reader.close();
  std::filesystem::remove(file);
}

// A take something else wrote: ROS 2 LaserScans without this engine's
// metadata, e.g. from the mcap Python library or rosbag2. The name comes from
// the topic and the pose is a scanner's.
TEST(PhSensorRecording, ATakeAnotherToolWrotePlays) {
  const char *path = std::getenv("PHANTOM_SENSOR_RECORDING_FOREIGN");
  if (!path)
    GTEST_SKIP() << "PHANTOM_SENSOR_RECORDING_FOREIGN is not set";
  PhSensorPlaybackResource playback;
  playback.setPath(path);
  ASSERT_EQ(playback.sensors().size(), 1u) << playback.status().message;
  const auto scan = playback.find<PhLaserScanSensor>("front_lidar");
  ASSERT_TRUE(scan) << playback.status().message;
  EXPECT_TRUE(scan->toDevice().isApprox(phSensorScannerToOptical()));
  playback.setRate(10.0f);
  playback.enable();
  ASSERT_TRUE(waitFor([&] { return scan->frameCount() >= 1; }))
      << playback.status().message;
  const auto frame = scan->latest();
  ASSERT_EQ(frame->ranges.size(), 3u);
  EXPECT_FLOAT_EQ(frame->ranges[0], 2.0f);
  EXPECT_EQ(frame->ranges[1], 0.0f); // +Inf: no return
  EXPECT_FLOAT_EQ(frame->angleMin, -1.0f);
  playback.disable();
}

TEST(PhSensorRecording, WhatIsNotAnMcapIsSaidSo) {
  const auto file = testFile("not.mcap");
  {
    std::ofstream out(file);
    out << "hello";
  }
  PhSensorRecordingReader reader;
  std::string error;
  EXPECT_FALSE(reader.open(file, error));
  EXPECT_FALSE(error.empty());
  EXPECT_FALSE(reader.open(testFile("missing.mcap"), error));
}

// A device recorded through its assets, then played back in its place.
TEST(PhSensorRecordingAssets, ADeviceIsRecordedAndPlayedBackInItsPlace) {
  auto device = std::make_shared<FakeScanner>();
  const std::string path = "user://lab take.mcap";
  PhSensorRecorderResource recorder;
  recorder.setDevice(PhRef<PhSensorSourceResource>(device));
  recorder.setPath(path);
  recorder.startRecording();
  ASSERT_TRUE(recorder.isRecording());
  // The recorder runs the device.
  EXPECT_TRUE(device->isEnabled());
  // 25 ms apart, or more on a busy machine: as long as it took is the take.
  // The take is from the first scan to where it is stopped.
  int64_t first = 0;
  for (int i = 0; i < 20; ++i) {
    device->scan->publish(scanNumbered(i));
    if (i == 0)
      first = device->scan->latest()->stamp.hostTimeNs;
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
  }
  const double recorded = double(PhHostClock::now() - first) * 1e-9;
  ASSERT_GE(recorded, 19 * 0.025);
  recorder.stopRecording();
  EXPECT_FALSE(recorder.isRecording());
  EXPECT_FALSE(device->isEnabled());
  EXPECT_NE(recorder.status().message.find("Wrote"), std::string::npos)
      << recorder.status().message;
  EXPECT_NE(recorder.status().message.find("Unwritten"), std::string::npos)
      << recorder.status().message;
  EXPECT_EQ(recorder.lastTake(),
            PhFilePath::shorten(PhFilePath::toUtf8(PhFilePath::resolve(path))));

  PhSensorPlaybackResource playback;
  playback.setPath(path);
  // Its sensors are there before it plays, named and placed as recorded.
  const auto scan = playback.find<PhLaserScanSensor>("Scan");
  ASSERT_TRUE(scan) << playback.status().message;
  EXPECT_TRUE(scan->toDevice().isApprox(phSensorScannerToOptical()));
  EXPECT_EQ(playback.sensors().size(), 1u);
  EXPECT_NEAR(playback.duration(), recorded, 0.02);

  playback.setRepeat(false);
  const auto start = std::chrono::steady_clock::now();
  playback.enable();
  ASSERT_TRUE(waitFor([&] { return scan->frameCount() >= 20; }))
      << playback.status().message;
  // At the pace it was recorded.
  const double took =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
          .count();
  EXPECT_GT(took, recorded - 0.125);
  EXPECT_LT(took, recorded + 1.5);
  EXPECT_EQ(scan->latest()->ranges, scanNumbered(19).ranges);
  ASSERT_TRUE(waitFor([&] {
    return playback.status().message.find("end") != std::string::npos;
  })) << playback.status().message;
  EXPECT_EQ(scan->frameCount(), 20u);
  EXPECT_FALSE(playback.isStreaming());
  playback.disable();
}

TEST(PhSensorRecordingAssets, ATakeRepeatsAndPlaysFaster) {
  auto device = std::make_shared<FakeScanner>();
  const auto file = testFile("loop.mcap");
  std::string error;
  {
    PhSensorRecordingWriter writer;
    ASSERT_TRUE(writer.open(file, "", "", error));
    writer.record(*device->scan);
    // One second of take.
    for (int i = 0; i <= 10; ++i) {
      device->scan->publish(
          scanNumbered(i, 1'000'000'000 + int64_t{i} * 100'000'000));
      writer.record(*device->scan);
    }
  }

  PhSensorPlaybackResource playback;
  playback.setPath(PhFilePath::toUtf8(file));
  playback.setRate(4.0f);
  const auto scan = playback.find<PhLaserScanSensor>("Scan");
  ASSERT_TRUE(scan);
  const auto start = std::chrono::steady_clock::now();
  playback.enable();
  // Twice through at four times: half a second.
  ASSERT_TRUE(waitFor([&] { return scan->frameCount() >= 22; }))
      << playback.status().message;
  const double took =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
          .count();
  EXPECT_GT(took, 0.4);
  EXPECT_LT(took, 1.5);
  EXPECT_TRUE(playback.isStreaming());
  playback.disable();
  EXPECT_FALSE(playback.isStreaming());
}

TEST(PhSensorRecordingAssets, WithNoPathATakeIsNamedForTheDeviceAndTheTime) {
  PhFilePath::setProjectRoot(PhFilePath::userRoot() / "project");
  auto device = std::make_shared<FakeScanner>();
  device->setName("Lobby Scanner");
  PhSensorRecorderResource recorder;
  recorder.setDevice(PhRef<PhSensorSourceResource>(device));
  recorder.startRecording();
  device->scan->publish(scanNumbered(0));
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  recorder.stopRecording();
  const std::string take = recorder.lastTake();
  EXPECT_TRUE(take.starts_with("project://recordings/Lobby Scanner ")) << take;
  EXPECT_TRUE(take.ends_with(".mcap")) << take;
  EXPECT_TRUE(std::filesystem::exists(PhFilePath::resolve(take)));
}

TEST(PhSensorRecordingAssets, RecordingNothingSaysWhatToChoose) {
  PhSensorRecorderResource recorder;
  recorder.startRecording();
  EXPECT_FALSE(recorder.isRecording());
  EXPECT_NE(recorder.status().message.find("device"), std::string::npos);
}

// What the take is for: trying a tracker again on what was seen on site.
TEST(PhSensorRecordingAssets, AnObjectTrackerFollowsATake) {
  auto device = std::make_shared<FakeScanner>();
  const auto file = testFile("someone.mcap");
  std::string error;
  {
    PhSensorRecordingWriter writer;
    ASSERT_TRUE(writer.open(file, "", "", error));
    writer.record(*device->scan);
    for (int i = 0; i < 20; ++i) {
      PhLaserScanFrame frame = scanOfSomeone();
      frame.stamp.hostTimeNs = 1'000'000'000 + int64_t{i} * 25'000'000;
      device->scan->publish(frame);
      writer.record(*device->scan);
    }
  }
  auto playback = std::make_shared<PhSensorPlaybackResource>();
  playback->setPath(PhFilePath::toUtf8(file));

  PhObjectTrackerResource tracker;
  tracker.setSources({playback});
  tracker.enable();
  EXPECT_TRUE(playback->isEnabled());
  ASSERT_TRUE(waitFor([&] {
    const auto frame = tracker.find<PhObjectSensor>("Objects")->latest();
    return frame && frame->objects.size() == 1;
  })) << tracker.status().message;
  const auto frame = tracker.find<PhObjectSensor>("Objects")->latest();
  // 2 m ahead of a scanner at the origin looking along +z.
  EXPECT_NEAR(frame->objects[0].position.x(), 0.0f, 0.1f);
  EXPECT_NEAR(frame->objects[0].position.z(), 2.05f, 0.1f);
  tracker.disable();
}

TEST(PhSensorRecording, ValuesReadBack) {
  const auto file = testFile("values.mcap");
  std::string error;
  PhValuesSensor cell("Values", 256);
  const auto frameAt = [](int i) {
    PhValuesFrame frame;
    frame.stamp.hostTimeNs = 1'000'000'000 + int64_t{i} * 12'500'000;
    frame.names = {"force_n", "raw"};
    frame.values = {0.125 * i, 84000.0 + i};
    return frame;
  };
  {
    PhSensorRecordingWriter writer;
    ASSERT_TRUE(writer.open(file, "Cell", "Cell", error)) << error;
    writer.record(cell); // the take starts here
    for (int i = 0; i < 10; ++i) {
      cell.publish(frameAt(i));
      EXPECT_TRUE(writer.record(cell));
    }
    writer.close();
  }
  if (const char *dump = std::getenv("PHANTOM_SENSOR_RECORDING_DUMP"))
    std::filesystem::copy_file(
        file, std::filesystem::path(dump) / "values.mcap",
        std::filesystem::copy_options::overwrite_existing);
  PhSensorRecordingReader reader;
  ASSERT_TRUE(reader.open(file, error)) << error;
  ASSERT_EQ(reader.sensors().size(), 1u);
  EXPECT_EQ(reader.sensors()[0].kind, "Values");
  const auto codec = phSensorRecordingCodec("Values");
  ASSERT_TRUE(codec);
  const auto played = codec->makeSensor("Values");
  auto &typed = static_cast<PhValuesSensor &>(*played);
  int index = 0;
  ASSERT_TRUE(reader.read(
      0, [&](size_t, int64_t, uint64_t, std::span<const std::byte> data) {
        EXPECT_TRUE(codec->play(*played, data, 0));
        const auto frame = typed.latest();
        const PhValuesFrame wanted = frameAt(index++);
        EXPECT_EQ(frame->names, wanted.names);
        EXPECT_EQ(frame->values, wanted.values) << "doubles, unrounded";
        return true;
      }));
  EXPECT_EQ(index, 10);
}

namespace {

// A receiver of touches, or a tracker of people.
class FakeTouches final : public PhSensorSourceResource {
public:
  std::shared_ptr<PhObjectSensor> touches =
      std::make_shared<PhObjectSensor>("Touches");
  FakeTouches() {
    touches->setToDevice(phSensorOpticalToScene());
    setSensors({touches});
  }
  void at(std::vector<std::pair<int, float>> those) {
    PhObjectFrame frame;
    for (const auto &[id, x] : those) {
      PhTrackedObject object;
      object.id = id;
      object.position = PhVector3f(x, 0.0f, 0.5f);
      frame.objects.push_back(object);
    }
    touches->publish(std::move(frame));
  }
};

} // namespace

TEST(PhSensorRecording, TrackedObjectsReadBackWithAllThatIsSaidOfThem) {
  const auto file = testFile("objects.mcap");
  std::string error;
  PhObjectSensor people("People", 8);
  PhTrackedObject someone;
  someone.id = 7;
  someone.position = PhVector3f(1.25f, 0.5f, -2.0f);
  someone.velocity = PhVector3f(0.1f, 0.2f, -0.3f);
  someone.width = 0.4f;
  someone.depth = 0.3f;
  someone.height = 1.7f;
  someone.motion = PhObjectMotion::Stopped;
  someone.seen = false;
  someone.age = 12.5f;
  someone.zone = 3;
  someone.spot = PhVector2f(0.25f, 0.75f);
  someone.dwell = 2.5f;
  someone.dwelling = true;
  someone.label = "\xe4\xba\xba"; // a person, in Japanese
  someone.score = 0.9f;
  someone.yaw = 1.5f;
  PhTrackedObject other;
  other.id = 8;
  other.label = "a chair"; // of another length: what follows stays in place
  {
    PhSensorRecordingWriter writer;
    ASSERT_TRUE(writer.open(file, "Tracker", "Tracker", error)) << error;
    EXPECT_TRUE(writer.record(people));
    for (int i = 0; i < 3; ++i) {
      PhObjectFrame frame;
      frame.stamp.hostTimeNs = 1'000'000'000 + int64_t{i} * 10'000'000;
      if (i < 2)
        frame.objects = {someone, other, someone};
      people.publish(std::move(frame));
      writer.record(people);
    }
    EXPECT_EQ(writer.counts().messages, 3u);
  }
  if (const char *dump = std::getenv("PHANTOM_SENSOR_RECORDING_DUMP"))
    std::filesystem::copy_file(
        file, std::filesystem::path(dump) / "objects.mcap",
        std::filesystem::copy_options::overwrite_existing);
  PhSensorRecordingReader reader;
  ASSERT_TRUE(reader.open(file, error)) << error;
  EXPECT_EQ(reader.endNs() - reader.startNs(), 20'000'000);
  const auto codec = phSensorRecordingCodec("Objects");
  ASSERT_TRUE(codec);
  const auto played = codec->makeSensor("People");
  auto &typed = static_cast<PhObjectSensor &>(*played);
  int index = 0;
  std::vector<std::byte> whole;
  ASSERT_TRUE(reader.read(
      0, [&](size_t, int64_t, uint64_t, std::span<const std::byte> data) {
        EXPECT_TRUE(codec->play(*played, data, 0));
        const auto frame = typed.latest();
        if (index++ == 2) {
          EXPECT_TRUE(frame->objects.empty());
          return true;
        }
        whole.assign(data.begin(), data.end());
        EXPECT_EQ(frame->objects.size(), 3u);
        if (frame->objects.size() != 3)
          return false;
        for (const size_t i : {0u, 2u}) {
          const PhTrackedObject &object = frame->objects[i];
          EXPECT_EQ(object.id, someone.id);
          EXPECT_EQ(object.position.z(), someone.position.z());
          EXPECT_EQ(object.velocity.y(), someone.velocity.y());
          EXPECT_EQ(object.width, someone.width);
          EXPECT_EQ(object.depth, someone.depth);
          EXPECT_EQ(object.height, someone.height);
          EXPECT_EQ(object.motion, someone.motion);
          EXPECT_FALSE(object.seen);
          EXPECT_EQ(object.age, someone.age);
          EXPECT_EQ(object.zone, someone.zone);
          EXPECT_EQ(object.spot.y(), someone.spot.y());
          EXPECT_EQ(object.dwell, someone.dwell);
          EXPECT_TRUE(object.dwelling);
          EXPECT_EQ(object.label, someone.label);
          EXPECT_EQ(object.score, someone.score);
          EXPECT_EQ(object.yaw, someone.yaw);
        }
        EXPECT_EQ(frame->objects[1].label, "a chair");
        return true;
      }));
  EXPECT_EQ(index, 3);
  // One that is broken off, wherever, is not read.
  ASSERT_FALSE(whole.empty());
  const uint64_t before = typed.frameCount();
  for (size_t size = 0; size < whole.size(); ++size)
    EXPECT_FALSE(codec->play(*played, std::span(whole).first(size), 0)) << size;
  EXPECT_EQ(typed.frameCount(), before);
}

// Touches recorded and played round and round, as whoever follows them by
// their ids sees it.
TEST(PhSensorRecordingAssets, TouchesGoRoundAndAreLetGoOfEachTime) {
  auto device = std::make_shared<FakeTouches>();
  const std::string path = "user://touches.mcap";
  device->at({{5, 0.1f}}); // there before it is recorded, and still
  PhSensorRecorderResource recorder;
  recorder.setDevice(PhRef<PhSensorSourceResource>(device));
  recorder.setPath(path);
  const int64_t began = PhHostClock::now();
  recorder.startRecording();
  ASSERT_TRUE(recorder.isRecording());
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  device->at({{5, 0.2f}, {6, 0.8f}});
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  device->at({{5, 0.3f}}); // and it is never lifted
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  const double took = double(PhHostClock::now() - began) * 1e-9;
  recorder.stopRecording();
  EXPECT_EQ(recorder.status().message.find("Not recorded"), std::string::npos)
      << recorder.status().message;

  PhSensorPlaybackResource playback;
  playback.setPath(path);
  EXPECT_NEAR(playback.duration(), took, 0.03); // the quiet end as well
  const auto touches = playback.find<PhObjectSensor>("Touches");
  ASSERT_TRUE(touches) << playback.status().message;
  EXPECT_TRUE(touches->toDevice().isApprox(phSensorOpticalToScene()));
  playback.setRate(2.0f);
  playback.enable();
  // Four a round, the last of them that nobody is there.
  std::vector<PhObjectSensor::FramePtr> heard;
  uint64_t seen = 0;
  ASSERT_TRUE(waitFor([&] {
    const uint64_t now = touches->frameCount();
    for (const auto &frame : touches->since(seen))
      heard.push_back(frame);
    seen = now;
    return heard.size() >= 9;
  })) << playback.status().message;
  ASSERT_EQ(heard[0]->objects.size(), 1u);
  EXPECT_EQ(heard[0]->objects[0].id, 5);
  EXPECT_EQ(heard[0]->objects[0].position.x(), 0.1f);
  EXPECT_EQ(heard[1]->objects.size(), 2u);
  ASSERT_EQ(heard[2]->objects.size(), 1u);
  EXPECT_TRUE(heard[3]->objects.empty());
  ASSERT_EQ(heard[4]->objects.size(), 1u);
  EXPECT_EQ(heard[4]->objects[0].position.x(), 0.1f);
  EXPECT_NE(heard[4]->objects[0].id, 5); // another finger, not one that jumps
  ASSERT_EQ(heard[6]->objects.size(), 1u);
  EXPECT_EQ(heard[6]->objects[0].id, heard[4]->objects[0].id);
  // Each round as long as the take, at twice the pace.
  const double round =
      double(heard[8]->stamp.hostTimeNs - heard[4]->stamp.hostTimeNs) * 1e-9;
  EXPECT_NEAR(round, playback.duration() / 2.0, 0.08);

  // Stopped, or at the end of one that is played once, nobody is left there.
  playback.disable();
  EXPECT_TRUE(touches->latest()->objects.empty());
  playback.setRepeat(false);
  playback.enable();
  ASSERT_TRUE(waitFor([&] {
    return playback.status().message.find("end") != std::string::npos;
  })) << playback.status().message;
  EXPECT_TRUE(touches->latest()->objects.empty());
  playback.disable();
}

// Nobody recorded, and the last of it is there.
TEST(PhSensorRecordingAssets, WhatCameJustBeforeIsCaptured) {
  auto device = std::make_shared<FakeScanner>();
  const std::string path = "user://captured.mcap";
  PhSensorRecorderResource recorder;
  recorder.setPath(path);
  recorder.capture();
  EXPECT_NE(recorder.status().message.find("Nothing"), std::string::npos)
      << recorder.status().message;
  recorder.setDevice(PhRef<PhSensorSourceResource>(device));
  EXPECT_FALSE(device->isEnabled());
  recorder.setKeeps(0.5);
  EXPECT_TRUE(device->isEnabled());
  ASSERT_TRUE(waitFor([&] {
    return recorder.status().message.find("Remembering") != std::string::npos;
  })) << recorder.status().message;

  // Each half its length before the next, for longer than it is kept.
  std::vector<int64_t> times;
  for (int i = 0; i < 40; ++i) {
    device->scan->publish(scanNumbered(i));
    times.push_back(device->scan->latest()->stamp.hostTimeNs);
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
  }
  const int64_t before = PhHostClock::now();
  recorder.capture();
  const int64_t after = PhHostClock::now();
  EXPECT_FALSE(recorder.isRecording());
  ASSERT_TRUE(waitFor([&] { return !recorder.lastTake().empty(); }))
      << recorder.status().message;
  EXPECT_NE(recorder.status().message.find("Wrote captured.mcap"),
            std::string::npos)
      << recorder.status().message;

  const auto count = [&](int64_t now) {
    return static_cast<uint64_t>(std::ranges::count_if(
        times, [&](int64_t time) { return time >= now - 500'000'000; }));
  };
  PhSensorRecordingReader reader;
  std::string error;
  ASSERT_TRUE(reader.open(PhFilePath::resolve(path), error)) << error;
  ASSERT_EQ(reader.sensors().size(), 1u);
  EXPECT_LE(reader.sensors()[0].messages, count(before));
  EXPECT_GE(reader.sensors()[0].messages, count(after));
  EXPECT_LT(reader.sensors()[0].messages, 40u);
  // The last is the last there was.
  const auto codec = phSensorRecordingCodec("LaserScan");
  PhLaserScanSensor played("Scan");
  ASSERT_TRUE(reader.read(
      0, [&](size_t, int64_t, uint64_t, std::span<const std::byte> data) {
        EXPECT_TRUE(codec->play(played, data, 0));
        return true;
      }));
  EXPECT_EQ(played.latest()->ranges, scanNumbered(39).ranges);

  // Beside a recording it is a file of its own.
  recorder.startRecording();
  recorder.capture();
  ASSERT_TRUE(waitFor([&] {
    return recorder.lastTake().find("recordings/") != std::string::npos;
  })) << recorder.lastTake();
  const auto beside = PhFilePath::resolve(recorder.lastTake());
  EXPECT_TRUE(std::filesystem::exists(beside));
  EXPECT_TRUE(recorder.isRecording());
  recorder.stopRecording();
  std::filesystem::remove(beside);

  // It is let go of when nothing is to be remembered.
  EXPECT_TRUE(device->isEnabled());
  recorder.setKeeps(0.0);
  EXPECT_FALSE(device->isEnabled());
}

TEST(PhSensorRecording, WhatIsRememberedHasItsLimits) {
  PhLaserScanSensor sensor("Scan", 8);
  PhSensorRecordingMemory memory;
  memory.setLimits(60.0, 20'000); // some three kilobytes each
  EXPECT_FALSE(memory.take());
  ASSERT_TRUE(memory.record(sensor));
  EXPECT_FALSE(memory.record(UnwrittenSensor("Other")));
  for (int i = 0; i < 4; ++i)
    sensor.publish(scanNumbered(i));
  memory.record(sensor);
  EXPECT_EQ(memory.counts().messages, 4u);
  EXPECT_FALSE(memory.counts().isCut);
  for (int i = 4; i < 40; ++i) {
    sensor.publish(scanNumbered(i));
    memory.record(sensor);
  }
  const auto counts = memory.counts();
  EXPECT_LT(counts.messages, 8u);
  EXPECT_GT(counts.messages, 3u);
  EXPECT_LE(counts.bytes, 20'000u);
  EXPECT_TRUE(counts.isCut);
  // A take goes on being what it was.
  const auto take = memory.take();
  ASSERT_TRUE(take);
  memory.clear();
  EXPECT_EQ(memory.counts().messages, 0u);
  EXPECT_EQ(take->counts().messages, counts.messages);
  std::string error;
  EXPECT_TRUE(take->write(testFile("limits.mcap"), "", "", error)) << error;
}

// Someone stands still for longer than is remembered: they are there from the
// beginning all the same.
TEST(PhSensorRecording, WhoIsThereAsWhatIsRememberedBeginsIsInIt) {
  FakeTouches device;
  PhSensorRecordingMemory memory;
  memory.setLimits(0.05, 1 << 20);
  memory.record(*device.touches);
  device.at({{7, 0.25f}});
  memory.record(*device.touches);
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  memory.record(*device.touches);
  EXPECT_EQ(memory.counts().messages, 0u);
  const auto take = memory.take();
  ASSERT_TRUE(take);
  const auto file = testFile("standing.mcap");
  std::string error;
  ASSERT_TRUE(take->write(file, "", "", error)) << error;

  PhSensorRecordingReader reader;
  ASSERT_TRUE(reader.open(file, error)) << error;
  ASSERT_EQ(reader.sensors().size(), 1u);
  EXPECT_EQ(reader.sensors()[0].messages, 1u);
  EXPECT_NEAR(static_cast<double>(reader.endNs() - reader.startNs()), 5e7, 1e7);
  const auto codec = phSensorRecordingCodec(PhObjectFrame::kKind);
  PhObjectSensor played("Touches");
  ASSERT_TRUE(reader.read(
      0, [&](size_t, int64_t, uint64_t, std::span<const std::byte> data) {
        EXPECT_TRUE(codec->play(played, data, 0));
        return true;
      }));
  ASSERT_TRUE(played.latest());
  ASSERT_EQ(played.latest()->objects.size(), 1u);
  EXPECT_NEAR(played.latest()->objects[0].position.x(), 0.25f, 1e-5f);
}

namespace {

// Each of what `sensor` says between the start and the end of a take, as a
// playback says it again.
template <typename Frame>
std::vector<std::shared_ptr<const Frame>>
takenAndPlayed(const std::string &name, const std::vector<Frame> &frames,
               std::shared_ptr<PhSensorOf<Frame>> *into = nullptr) {
  const auto file = testFile(name);
  std::string error;
  PhSensorOf<Frame> sensor(name, 64);
  PhSensorRecordingWriter writer;
  EXPECT_TRUE(writer.open(file, "Test", "Test", error)) << error;
  EXPECT_TRUE(writer.record(sensor));
  for (const Frame &frame : frames)
    sensor.publish(frame);
  EXPECT_TRUE(writer.record(sensor));
  writer.close();
  if (const char *dump = std::getenv("PHANTOM_SENSOR_RECORDING_DUMP"))
    std::filesystem::copy_file(
        file, std::filesystem::path(dump) / name,
        std::filesystem::copy_options::overwrite_existing);

  PhSensorRecordingReader reader;
  EXPECT_TRUE(reader.open(file, error)) << error;
  std::vector<std::shared_ptr<const Frame>> played;
  const auto codec = phSensorRecordingCodec(Frame::kKind);
  if (!codec || reader.sensors().size() != 1)
    return played;
  auto to =
      std::static_pointer_cast<PhSensorOf<Frame>>(codec->makeSensor(name));
  reader.read(0, [&](size_t, int64_t, uint64_t sequence,
                     std::span<const std::byte> data) {
    EXPECT_TRUE(codec->play(*to, data, sequence));
    played.push_back(to->latest());
    // Cut short anywhere, it is not read.
    PhSensorOf<Frame> none(name);
    EXPECT_FALSE(codec->play(none, data.first(data.size() - 1), 0));
    return true;
  });
  if (into)
    *into = to;
  return played;
}

} // namespace

// ROS's axes are x forward, y left, z up: what is a metre to the right of a
// tracker is at y = -1, and a turn to the right about the way up is negative
// about z.
TEST(PhSensorRecording, APoseIsWrittenInRosAxes) {
  PhPoseFrame frame;
  frame.position = PhVector3f(1.0f, 2.0f, 3.0f);
  frame.rotation = PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f), 0.5f);
  const auto played = takenAndPlayed<PhPoseFrame>("pose.mcap", {frame});
  ASSERT_EQ(played.size(), 1u);
  EXPECT_EQ(played[0]->position, frame.position);
  EXPECT_FLOAT_EQ(played[0]->rotation.w(), frame.rotation.w());
  EXPECT_FLOAT_EQ(played[0]->rotation.y(), frame.rotation.y());

  PhPoseSensor sensor("Pose");
  sensor.publish(frame);
  const auto codec = phSensorRecordingCodec("Pose");
  EXPECT_STREQ(codec->schemaName(), "geometry_msgs/msg/PoseStamped");
  uint64_t seen = 0;
  std::vector<PhRecordedSample> samples;
  codec->take(sensor, seen, "pose", 0, samples);
  ASSERT_EQ(samples.size(), 1u);
  PhCdrReader cdr(samples[0].data);
  phReadRosHeader(cdr);
  const double wanted[7] = {
      3.0, -1.0, 2.0, 0.0, 0.0, -std::sin(0.25f), std::cos(0.25f)};
  for (const double each : wanted)
    EXPECT_NEAR(cdr.read<double>(), each, 1e-6);
}

TEST(PhSensorRecording, ARangeAndALensReadBack) {
  PhRangeFrame range;
  range.range = 1.25f;
  range.minRange = 0.1f;
  range.maxRange = 4.0f;
  const auto ranges = takenAndPlayed<PhRangeFrame>("range.mcap", {range});
  ASSERT_EQ(ranges.size(), 1u);
  EXPECT_EQ(ranges[0]->range, 1.25f);
  EXPECT_EQ(ranges[0]->minRange, 0.1f);
  EXPECT_EQ(ranges[0]->maxRange, 4.0f);

  PhLensEncoderFrame lens;
  lens.zoom = 0.25f;
  lens.focus = 0.5f;
  lens.iris = 0.75f;
  lens.hasIris = true;
  const auto lenses = takenAndPlayed<PhLensEncoderFrame>("lens.mcap", {lens});
  ASSERT_EQ(lenses.size(), 1u);
  EXPECT_EQ(lenses[0]->zoom, 0.25f);
  EXPECT_EQ(lenses[0]->focus, 0.5f);
  EXPECT_EQ(lenses[0]->iris, 0.75f);
  EXPECT_TRUE(lenses[0]->hasIris);
}

TEST(PhSensorRecording, ATimecodeKeepsItsRateAndStopsWithTheTake) {
  std::vector<PhTimecodeFrame> frames(3);
  frames[0].timecode = PhTimecode(1, 2, 3, 4, PhFrameRate::Fps_2997, true);
  frames[0].timecode.setUserBits(0x12345678u);
  frames[1].timecode = PhTimecode(23, 59, 59, 24, PhFrameRate::Fps_25);
  frames[1].speed = -0.5;
  frames[2].timecode = PhTimecode(0, 0, 1, 2, PhFrameRate::Fps_Custom);
  frames[2].timecode.setCustomFps(12.5f);
  std::shared_ptr<PhTimecodeSensor> sensor;
  const auto played = takenAndPlayed("timecode.mcap", frames, &sensor);
  ASSERT_EQ(played.size(), 3u);
  for (size_t i = 0; i < 3; ++i) {
    const PhTimecode &is = played[i]->timecode, &was = frames[i].timecode;
    EXPECT_EQ(is.rate(), was.rate()) << i;
    EXPECT_EQ(is.dropFrame(), was.dropFrame()) << i;
    EXPECT_EQ(is.toFrameNumber(), was.toFrameNumber()) << i;
    EXPECT_EQ(is.userBits(), was.userBits()) << i;
    EXPECT_EQ(played[i]->speed, frames[i].speed) << i;
    EXPECT_TRUE(played[i]->running) << i;
  }
  EXPECT_FLOAT_EQ(played[2]->timecode.customFps(), 12.5f);
  phSensorRecordingCodec("Timecode")->rest(*sensor);
  EXPECT_FALSE(sensor->latest()->running);
  EXPECT_EQ(sensor->latest()->timecode.seconds(), 1);
}

TEST(PhSensorRecording, ACardLiesThereUntilTheTakeEnds) {
  PhTagFrame frame;
  frame.present = true;
  frame.tag = {"04A1B2C3", PhRfidTechnology::Felica, "Card", {45, 4, 0}};
  std::shared_ptr<PhTagSensor> sensor;
  const auto played = takenAndPlayed<PhTagFrame>("tag.mcap", {frame}, &sensor);
  ASSERT_EQ(played.size(), 1u);
  EXPECT_TRUE(played[0]->present);
  EXPECT_EQ(played[0]->tag, frame.tag);
  phSensorRecordingCodec("Tag")->rest(*sensor);
  EXPECT_FALSE(sensor->latest()->present);
  EXPECT_EQ(sensor->latest()->tag.uid, "04A1B2C3") << "which one left";

  // One that was put there before the take is in it.
  PhTagSensor reader("Tag", 8);
  reader.publish(frame);
  EXPECT_TRUE(phSensorRecordingCodec("Tag")->standing(reader, "tag", 5));
  frame.present = false;
  reader.publish(frame);
  EXPECT_FALSE(phSensorRecordingCodec("Tag")->standing(reader, "tag", 5));
}

TEST(PhSensorRecording, ABodyAndAFaceReadBack) {
  auto joints = std::make_shared<std::vector<PhSkeletonJoint>>();
  joints->push_back({"hips", -1, PhVector3f(0.0f, 1.0f, 0.0f)});
  joints->push_back({"spine", 0, PhVector3f(0.0f, 1.2f, 0.1f),
                     PhQuaternionf(PhVector3f(1.0f, 0.0f, 0.0f), 0.3f)});
  std::vector<PhSkeletonFrame> bodies(3);
  for (size_t i = 0; i < bodies.size(); ++i) {
    bodies[i].joints = joints;
    bodies[i].positions = {PhVector3f(0.1f * float(i), 1.0f, 0.0f),
                           PhVector3f(0.0f, 1.2f, 0.3f)};
    bodies[i].rotations = {
        PhQuaternionf(PhVector3f(0.0f, 0.0f, 1.0f), 0.1f * float(i)),
        PhQuaternionf::Identity()};
  }
  bodies[1].rotations.clear(); // points only
  bodies[1].confidence = {1.0f, 0.5f};
  auto others = std::make_shared<std::vector<PhSkeletonJoint>>(*joints);
  others->back().name = "chest";
  bodies[2].joints = others;
  const auto played = takenAndPlayed("skeleton.mcap", bodies);
  ASSERT_EQ(played.size(), 3u);
  ASSERT_EQ(played[0]->joints->size(), 2u);
  EXPECT_EQ((*played[0]->joints)[1].name, "spine");
  EXPECT_EQ((*played[0]->joints)[1].parent, 0);
  EXPECT_EQ((*played[0]->joints)[1].restPosition, (*joints)[1].restPosition);
  EXPECT_EQ((*played[0]->joints)[1].restRotation.x(),
            (*joints)[1].restRotation.x());
  EXPECT_EQ(played[0]->joints, played[1]->joints) << "the same one";
  EXPECT_NE(played[1]->joints, played[2]->joints) << "another";
  EXPECT_TRUE(played[1]->rotations.empty());
  EXPECT_EQ(played[1]->confidence, bodies[1].confidence);
  EXPECT_EQ(played[2]->positions, bodies[2].positions);
  EXPECT_EQ(played[2]->rotations[0].z(), bodies[2].rotations[0].z());

  PhExpressionFrame face;
  face.weights = {{"aa", 0.5f}, {"blink", 1.0f}};
  const auto faces =
      takenAndPlayed<PhExpressionFrame>("expressions.mcap", {face});
  ASSERT_EQ(faces.size(), 1u);
  EXPECT_EQ(faces[0]->weights, face.weights);
}
