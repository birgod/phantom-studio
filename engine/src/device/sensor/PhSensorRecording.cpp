#include "device/sensor/PhSensorRecording.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "device/actuator/PhJointStates.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhCommonSensorCodecs.hpp"
#include "device/sensor/PhPictureSensorCodecs.hpp"
#include "device/sensor/PhSensorWorkers.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "device/sensor/PhValues.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <deque>
#include <format>
#include <fstream>
#include <future>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>

// mcap's symbols stay inside the engine: a plugin may carry its own copy.
#define MCAP_PUBLIC
#define MCAP_IMPLEMENTATION
#include <mcap/reader.hpp>
#include <mcap/writer.hpp>

// ── ROS header ─────────────────────────────────────────────────────────────

void phWriteRosHeader(PhCdrWriter &cdr, const PhRosHeader &header) {
  const int64_t time = std::max<int64_t>(header.timeNs, 0);
  cdr.write(static_cast<int32_t>(time / 1'000'000'000));
  cdr.write(static_cast<uint32_t>(time % 1'000'000'000));
  cdr.writeString(header.frameId);
}

PhRosHeader phReadRosHeader(PhCdrReader &cdr) {
  PhRosHeader header;
  const auto seconds = cdr.read<int32_t>();
  const auto nanoseconds = cdr.read<uint32_t>();
  header.timeNs = static_cast<int64_t>(seconds) * 1'000'000'000 + nanoseconds;
  header.frameId = cdr.readString();
  return header;
}

const char *phRosHeaderSchema() {
  return "====================================================================="
         "===========\n"
         "MSG: std_msgs/Header\n"
         "builtin_interfaces/Time stamp\n"
         "string frame_id\n"
         "====================================================================="
         "===========\n"
         "MSG: builtin_interfaces/Time\n"
         "int32 sec\n"
         "uint32 nanosec\n";
}

// ── LaserScan ──────────────────────────────────────────────────────────────

namespace {

// sensor_msgs/LaserScan. The frames already speak its convention (ray i at
// angle_min + i * angle_increment, counter-clockwise from x forward); what
// differs is no return, which is 0 here and +Inf there (REP 117).
class PhLaserScanRecordingCodec final
    : public PhSensorRecordingCodecOf<PhLaserScanFrame> {
public:
  const char *schemaName() const override {
    return "sensor_msgs/msg/LaserScan";
  }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "float32 angle_min\n"
                                                "float32 angle_max\n"
                                                "float32 angle_increment\n"
                                                "float32 time_increment\n"
                                                "float32 scan_time\n"
                                                "float32 range_min\n"
                                                "float32 range_max\n"
                                                "float32[] ranges\n"
                                                "float32[] intensities\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  PhMatrix4f defaultToDevice() const override {
    return phSensorScannerToOptical();
  }

protected:
  std::vector<std::byte> encode(const PhLaserScanFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    const size_t rays = frame.ranges.size();
    cdr.write(frame.angleMin);
    cdr.write(rays ? frame.angleMin +
                         frame.angleIncrement * static_cast<float>(rays - 1)
                   : frame.angleMin);
    cdr.write(frame.angleIncrement);
    cdr.write(0.0f); // time_increment: not known
    cdr.write(0.0f); // scan_time: not known
    cdr.write(frame.minRange);
    cdr.write(frame.maxRange);
    std::vector<float> ranges = frame.ranges;
    for (float &range : ranges)
      if (range <= 0.0f)
        range = std::numeric_limits<float>::infinity();
    cdr.writeSequence(std::span<const float>(ranges));
    cdr.writeSequence(std::span<const float>(frame.intensities));
    return cdr.take();
  }

  bool decode(std::span<const std::byte> data,
              PhLaserScanFrame &frame) const override {
    PhCdrReader cdr(data);
    const PhRosHeader header = phReadRosHeader(cdr);
    frame.stamp.deviceTimeNs = header.timeNs;
    frame.angleMin = cdr.read<float>();
    cdr.read<float>(); // angle_max: follows from the rest
    frame.angleIncrement = cdr.read<float>();
    cdr.read<float>(); // time_increment
    cdr.read<float>(); // scan_time
    frame.minRange = cdr.read<float>();
    frame.maxRange = cdr.read<float>();
    frame.ranges = cdr.readSequence<float>();
    frame.intensities = cdr.readSequence<float>();
    if (!cdr.ok())
      return false;
    for (float &range : frame.ranges)
      if (!std::isfinite(range) || range < 0.0f)
        range = 0.0f;
    if (frame.intensities.size() != frame.ranges.size())
      frame.intensities.clear();
    return true;
  }
};

// sensor_msgs/Imu, in the IMU's own frame. Orientation is not measured
// (covariance -1 says so, REP 145); a sample carries what it had, and the
// other vector as it last was.
class PhImuRecordingCodec final : public PhSensorRecordingCodecOf<PhImuFrame> {
public:
  const char *schemaName() const override { return "sensor_msgs/msg/Imu"; }
  const char *schemaText() const override {
    static const std::string text =
        std::string("std_msgs/Header header\n"
                    "geometry_msgs/Quaternion orientation\n"
                    "float64[9] orientation_covariance\n"
                    "geometry_msgs/Vector3 angular_velocity\n"
                    "float64[9] angular_velocity_covariance\n"
                    "geometry_msgs/Vector3 linear_acceleration\n"
                    "float64[9] linear_acceleration_covariance\n") +
        phRosHeaderSchema() +
        "================================================================"
        "================\n"
        "MSG: geometry_msgs/Quaternion\n"
        "float64 x\nfloat64 y\nfloat64 z\nfloat64 w\n"
        "================================================================"
        "================\n"
        "MSG: geometry_msgs/Vector3\n"
        "float64 x\nfloat64 y\nfloat64 z\n";
    return text.c_str();
  }
  // As many as come between two camera frames, many times over: whoever
  // integrates them reads every one since it last looked.
  std::shared_ptr<PhSensor> makeSensor(const std::string &name) const override {
    return std::make_shared<PhImuSensor>(name, 512);
  }

protected:
  std::vector<std::byte> encode(const PhImuFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    for (double q : {0.0, 0.0, 0.0, 1.0})
      cdr.write(q);
    covariance(cdr, -1.0);
    vector(cdr, frame.gyro);
    covariance(cdr, frame.hasGyro ? 0.0 : -1.0);
    vector(cdr, frame.accel);
    covariance(cdr, frame.hasAccel ? 0.0 : -1.0);
    return cdr.take();
  }

  bool decode(std::span<const std::byte> data,
              PhImuFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    for (int i = 0; i < 4 + 9; ++i)
      cdr.read<double>(); // orientation: not measured
    frame.gyro = vector(cdr);
    frame.hasGyro = cdr.read<double>() >= 0.0;
    for (int i = 1; i < 9; ++i)
      cdr.read<double>();
    frame.accel = vector(cdr);
    frame.hasAccel = cdr.read<double>() >= 0.0;
    for (int i = 1; i < 9; ++i)
      cdr.read<double>();
    return cdr.ok();
  }

private:
  // A covariance's first element says whether the vector was measured (0)
  // or not (-1).
  static void covariance(PhCdrWriter &cdr, double first) {
    cdr.write(first);
    for (int i = 1; i < 9; ++i)
      cdr.write(0.0);
  }
  static void vector(PhCdrWriter &cdr, const PhVector3f &v) {
    cdr.write(static_cast<double>(v.x()));
    cdr.write(static_cast<double>(v.y()));
    cdr.write(static_cast<double>(v.z()));
  }
  static PhVector3f vector(PhCdrReader &cdr) {
    const auto x = static_cast<float>(cdr.read<double>());
    const auto y = static_cast<float>(cdr.read<double>());
    const auto z = static_cast<float>(cdr.read<double>());
    return PhVector3f(x, y, z);
  }
};

// A depth camera's frame: its depth, the colour registered to it and the lens,
// as one message so they stay one sample. Depth goes as millimetres in 16 bits
// (ROS's 16UC1: under a millimetre lost, and it compresses), colour as JPEG --
// raw, a minute of one camera would be gigabytes.
class PhDepthRecordingCodec final
    : public PhSensorRecordingCodecOf<PhDepthFrame> {
public:
  const char *schemaName() const override {
    return "phantom_msgs/msg/DepthFrame";
  }
  const char *schemaText() const override {
    static const std::string text =
        std::string("std_msgs/Header header\n"
                    "uint32 width\n"
                    "uint32 height\n"
                    "float32 fx\nfloat32 fy\nfloat32 cx\nfloat32 cy\n"
                    "uint8 distortion\n"
                    "float32[8] coefficients\n"
                    "float32 min_range\n"
                    "float32 max_range\n"
                    "uint16[] depth_mm\n"
                    "string color_format\n"
                    "uint8[] color\n") +
        phRosHeaderSchema();
    return text.c_str();
  }

  bool isHeavy() const override { return true; }

protected:
  std::vector<std::byte> encode(const PhDepthFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    const PhImage *depth = frame.depth.get();
    const bool hasDepth = depth && depth->format() == PhPixelFormat::R32F;
    const int width = hasDepth ? depth->width() : 0;
    const int height = hasDepth ? depth->height() : 0;
    cdr.write(static_cast<uint32_t>(width));
    cdr.write(static_cast<uint32_t>(height));
    const PhCameraIntrinsics &k = frame.intrinsics;
    cdr.write(k.fx);
    cdr.write(k.fy);
    cdr.write(k.cx);
    cdr.write(k.cy);
    cdr.write(static_cast<uint8_t>(k.distortion));
    for (float c : k.coeffs)
      cdr.write(c);
    cdr.write(frame.minRange);
    cdr.write(frame.maxRange);
    std::vector<uint16_t> millimetres(static_cast<size_t>(width) * height);
    if (hasDepth) {
      const auto *metres = reinterpret_cast<const float *>(depth->data());
      for (size_t i = 0; i < millimetres.size(); ++i)
        millimetres[i] = static_cast<uint16_t>(
            std::clamp(std::lround(metres[i] * 1000.0f), 0L, 65535L));
    }
    cdr.writeSequence(std::span<const uint16_t>(millimetres));
    PhByteArray jpeg;
    const bool hasColor = frame.color && PhEncodeImage(*frame.color, "jpg",
                                                       jpeg, {{"quality", 90}});
    cdr.writeString(hasColor ? "jpeg" : "");
    cdr.writeSequence(std::span<const uint8_t>(hasColor ? jpeg.data() : nullptr,
                                               hasColor ? jpeg.size() : 0));
    return cdr.take();
  }

  bool decode(std::span<const std::byte> data,
              PhDepthFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    const auto width = static_cast<int>(cdr.read<uint32_t>());
    const auto height = static_cast<int>(cdr.read<uint32_t>());
    PhCameraIntrinsics &k = frame.intrinsics;
    k.width = width;
    k.height = height;
    k.fx = cdr.read<float>();
    k.fy = cdr.read<float>();
    k.cx = cdr.read<float>();
    k.cy = cdr.read<float>();
    k.distortion = static_cast<PhLensDistortion>(cdr.read<uint8_t>());
    for (float &c : k.coeffs)
      c = cdr.read<float>();
    frame.minRange = cdr.read<float>();
    frame.maxRange = cdr.read<float>();
    const std::vector<uint16_t> millimetres = cdr.readSequence<uint16_t>();
    const std::string format = cdr.readString();
    const std::vector<uint8_t> color = cdr.readSequence<uint8_t>();
    if (!cdr.ok() || millimetres.size() != static_cast<size_t>(width) * height)
      return false;
    auto depth = std::make_shared<PhImage>(width, height, PhPixelFormat::R32F);
    auto *metres = reinterpret_cast<float *>(depth->data());
    for (size_t i = 0; i < millimetres.size(); ++i)
      metres[i] = millimetres[i] * 0.001f;
    frame.depth = depth;
    if (format == "jpeg" && !color.empty()) {
      auto picture = std::make_shared<PhImage>();
      if (PhDecodeImage(color.data(), color.size(), *picture))
        frame.color = picture;
    }
    return true;
  }
};

// A robot's joints and how their actuators are doing: sensor_msgs/JointState's
// arrays and the servo's own readings beside them, one array per field, one
// entry per joint. NaN where the device does not report a value.
class PhJointStatesRecordingCodec final
    : public PhSensorRecordingCodecOf<PhJointStateFrame> {
public:
  const char *schemaName() const override {
    return "phantom_msgs/msg/JointStates";
  }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "string[] name\n"
                                                "float32[] position\n"
                                                "float32[] velocity\n"
                                                "float32[] effort\n"
                                                "float32[] goal\n"
                                                "float32[] load\n"
                                                "float32[] temperature\n"
                                                "float32[] voltage\n"
                                                "float32[] current\n"
                                                "uint32[] fault\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  // A bus cycles faster than whoever records it looks: keep the gap.
  std::shared_ptr<PhSensor> makeSensor(const std::string &name) const override {
    return std::make_shared<PhJointStateSensor>(name, 64);
  }

protected:
  std::vector<std::byte> encode(const PhJointStateFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    cdr.write(static_cast<uint32_t>(frame.joints.size()));
    for (const PhJointState &joint : frame.joints)
      cdr.writeString(joint.name);
    for (float PhJointState::*field : kFields) {
      std::vector<float> values;
      values.reserve(frame.joints.size());
      for (const PhJointState &joint : frame.joints)
        values.push_back(joint.*field);
      cdr.writeSequence(std::span<const float>(values));
    }
    std::vector<uint32_t> faults;
    for (const PhJointState &joint : frame.joints)
      faults.push_back(joint.fault);
    cdr.writeSequence(std::span<const uint32_t>(faults));
    return cdr.take();
  }

  bool decode(std::span<const std::byte> data,
              PhJointStateFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    const auto count = cdr.read<uint32_t>();
    if (!cdr.ok() || count > 4096)
      return false;
    frame.joints.assign(count, PhJointState{});
    for (PhJointState &joint : frame.joints)
      joint.name = cdr.readString();
    for (float PhJointState::*field : kFields) {
      const std::vector<float> values = cdr.readSequence<float>();
      if (values.size() != count)
        return false;
      for (uint32_t i = 0; i < count; ++i)
        frame.joints[i].*field = values[i];
    }
    const std::vector<uint32_t> faults = cdr.readSequence<uint32_t>();
    if (!cdr.ok() || faults.size() != count)
      return false;
    for (uint32_t i = 0; i < count; ++i)
      frame.joints[i].fault = faults[i];
    return true;
  }

private:
  // In the schema's order.
  static constexpr float PhJointState::*kFields[] = {
      &PhJointState::position, &PhJointState::velocity,
      &PhJointState::effort,   &PhJointState::goal,
      &PhJointState::load,     &PhJointState::temperature,
      &PhJointState::voltage,  &PhJointState::current};
};

// Named numbers (a load cell, a power monitor): a name and a value each.
class PhValuesRecordingCodec final
    : public PhSensorRecordingCodecOf<PhValuesFrame> {
public:
  const char *schemaName() const override { return "phantom_msgs/msg/Values"; }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "string[] name\n"
                                                "float64[] value\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  // A microcontroller prints faster than whoever records it looks.
  std::shared_ptr<PhSensor> makeSensor(const std::string &name) const override {
    return std::make_shared<PhValuesSensor>(name, 256);
  }

protected:
  std::vector<std::byte> encode(const PhValuesFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    cdr.write(static_cast<uint32_t>(frame.names.size()));
    for (const std::string &name : frame.names)
      cdr.writeString(name);
    cdr.writeSequence(std::span<const double>(frame.values));
    return cdr.take();
  }

  bool decode(std::span<const std::byte> data,
              PhValuesFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    const auto count = cdr.read<uint32_t>();
    if (!cdr.ok() || count > 4096)
      return false;
    frame.names.resize(count);
    for (std::string &name : frame.names)
      name = cdr.readString();
    frame.values = cdr.readSequence<double>();
    return cdr.ok() && frame.values.size() == count;
  }
};

// What is followed across a plane, all of it each time: fingers, people, things
// on a table. phantom_msgs, since no message of ROS's has a zone or a dwell.
class PhObjectsRecordingCodec final
    : public PhSensorRecordingCodecOf<PhObjectFrame> {
public:
  const char *schemaName() const override {
    return "phantom_msgs/msg/TrackedObjects";
  }
  const char *schemaText() const override {
    static const std::string text =
        std::string("std_msgs/Header header\n"
                    "TrackedObject[] objects\n"
                    "======================================================="
                    "=========================\n"
                    "MSG: phantom_msgs/TrackedObject\n"
                    "uint8 MOVING=0\n"
                    "uint8 SETTLING=1\n"
                    "uint8 STOPPED=2\n"
                    "int32 id\n"
                    "geometry_msgs/Point32 position\n"
                    "geometry_msgs/Point32 velocity\n"
                    "float32 width\n"
                    "float32 depth\n"
                    "float32 height\n"
                    "uint8 motion\n"
                    "bool seen\n"
                    "float32 age\n"
                    "int32 zone\n"
                    "float32 spot_u\n"
                    "float32 spot_v\n"
                    "float32 dwell\n"
                    "bool dwelling\n"
                    "string label\n"
                    "float32 score\n"
                    "float32 yaw\n"
                    "======================================================="
                    "=========================\n"
                    "MSG: geometry_msgs/Point32\n"
                    "float32 x\n"
                    "float32 y\n"
                    "float32 z\n") +
        phRosHeaderSchema();
    return text.c_str();
  }
  // They are said where a node would be, not where a lens looks.
  PhMatrix4f defaultToDevice() const override {
    return phSensorOpticalToScene();
  }

  bool holds() const override { return true; }
  std::optional<PhRecordedSample> standing(const PhSensor &sensor,
                                           const std::string &frameId,
                                           int64_t timeNs) const override {
    if (sensor.kind() != PhObjectFrame::kKind)
      return std::nullopt;
    const auto frame = static_cast<const PhObjectSensor &>(sensor).latest();
    if (!frame || frame->objects.empty())
      return std::nullopt;
    PhRecordedSample sample;
    sample.timeNs = timeNs;
    sample.sequence = frame->stamp.sequence;
    sample.data = encode(*frame, PhRosHeader{timeNs, frameId});
    return sample;
  }

  void rest(PhSensor &sensor) const override {
    if (sensor.kind() != PhObjectFrame::kKind)
      return;
    auto &typed = static_cast<PhObjectSensor &>(sensor);
    if (const auto last = typed.latest(); !last || !last->objects.empty())
      typed.publish(PhObjectFrame{});
  }

protected:
  std::vector<std::byte> encode(const PhObjectFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    cdr.write(static_cast<uint32_t>(frame.objects.size()));
    const auto point = [&](const PhVector3f &p) {
      cdr.write(p.x());
      cdr.write(p.y());
      cdr.write(p.z());
    };
    for (const PhTrackedObject &object : frame.objects) {
      cdr.write(static_cast<int32_t>(object.id));
      point(object.position);
      point(object.velocity);
      cdr.write(object.width);
      cdr.write(object.depth);
      cdr.write(object.height);
      cdr.write(static_cast<uint8_t>(object.motion));
      cdr.write(static_cast<uint8_t>(object.seen));
      cdr.write(object.age);
      cdr.write(static_cast<int32_t>(object.zone));
      cdr.write(object.spot.x());
      cdr.write(object.spot.y());
      cdr.write(object.dwell);
      cdr.write(static_cast<uint8_t>(object.dwelling));
      cdr.writeString(object.label);
      cdr.write(object.score);
      cdr.write(object.yaw);
    }
    return cdr.take();
  }

  bool decode(std::span<const std::byte> data,
              PhObjectFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    const auto count = cdr.read<uint32_t>();
    if (!cdr.ok() || count > 65536)
      return false;
    // One after the other: evaluated in no order as arguments.
    const auto point = [&] {
      const auto x = cdr.read<float>();
      const auto y = cdr.read<float>();
      const auto z = cdr.read<float>();
      return PhVector3f(x, y, z);
    };
    for (uint32_t i = 0; i < count && cdr.ok(); ++i) {
      PhTrackedObject object;
      object.id = cdr.read<int32_t>();
      object.position = point();
      object.velocity = point();
      object.width = cdr.read<float>();
      object.depth = cdr.read<float>();
      object.height = cdr.read<float>();
      const auto motion = cdr.read<uint8_t>();
      if (motion > static_cast<uint8_t>(PhObjectMotion::Stopped))
        return false;
      object.motion = static_cast<PhObjectMotion>(motion);
      object.seen = cdr.read<uint8_t>() != 0;
      object.age = cdr.read<float>();
      object.zone = cdr.read<int32_t>();
      const auto u = cdr.read<float>();
      const auto v = cdr.read<float>();
      object.spot = PhVector2f(u, v);
      object.dwell = cdr.read<float>();
      object.dwelling = cdr.read<uint8_t>() != 0;
      object.label = cdr.readString();
      object.score = cdr.read<float>();
      object.yaw = cdr.read<float>();
      frame.objects.push_back(std::move(object));
    }
    return cdr.ok();
  }

  // ⚠️ Whoever follows them looks once a frame of the picture, and may see the
  // last of one round and the first of the next with nothing between: the same
  // id would be the same finger, dragged from where it ended to where it began.
  // Below 2^24 all told, where a tensor's floats still tell them apart.
  void renumber(PhObjectFrame &frame, uint32_t round) const override {
    constexpr int kApart = 1'000'000;
    // Never those recorded, which the device may have again.
    const int apart = static_cast<int>((round - 1) % 15 + 1) * kApart;
    for (PhTrackedObject &object : frame.objects)
      if (object.id >= 0 && object.id < kApart)
        object.id += apart;
  }
};

struct Registry {
  std::mutex mutex;
  std::map<std::string, std::shared_ptr<const PhSensorRecordingCodec>> codecs;

  Registry() {
    for (std::shared_ptr<const PhSensorRecordingCodec> codec :
         {std::shared_ptr<const PhSensorRecordingCodec>(
              std::make_shared<PhLaserScanRecordingCodec>()),
          std::shared_ptr<const PhSensorRecordingCodec>(
              std::make_shared<PhImuRecordingCodec>()),
          std::shared_ptr<const PhSensorRecordingCodec>(
              std::make_shared<PhDepthRecordingCodec>()),
          std::shared_ptr<const PhSensorRecordingCodec>(
              std::make_shared<PhJointStatesRecordingCodec>()),
          std::shared_ptr<const PhSensorRecordingCodec>(
              std::make_shared<PhValuesRecordingCodec>()),
          std::shared_ptr<const PhSensorRecordingCodec>(
              std::make_shared<PhObjectsRecordingCodec>())})
      codecs[codec->kind()] = codec;
    for (auto &codec : phCommonSensorCodecs())
      codecs[codec->kind()] = std::move(codec);
    for (auto &codec : phPictureSensorCodecs())
      codecs[codec->kind()] = std::move(codec);
  }
};

Registry &registry() {
  static Registry instance;
  return instance;
}

// The codec that writes `schema`, for a file something else wrote.
std::shared_ptr<const PhSensorRecordingCodec>
codecForSchema(const std::string &schema) {
  Registry &r = registry();
  std::lock_guard lock(r.mutex);
  for (const auto &[kind, codec] : r.codecs)
    if (schema == codec->schemaName())
      return codec;
  return nullptr;
}

std::string topicOf(std::string name) {
  for (char &c : name) {
    const bool word = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '_';
    c = word ? PhString::toAsciiLower(c) : '_';
  }
  return "/" + (name.empty() ? std::string("sensor") : name);
}

std::string matrixText(const PhMatrix4f &m) {
  std::string text;
  for (int row = 0; row < 4; ++row)
    for (int column = 0; column < 4; ++column)
      text += std::format("{}{}", text.empty() ? "" : " ", m(row, column));
  return text;
}

std::optional<PhMatrix4f> matrixFrom(const std::string &text) {
  std::istringstream stream(text);
  PhMatrix4f m;
  for (int row = 0; row < 4; ++row)
    for (int column = 0; column < 4; ++column)
      if (!(stream >> m(row, column)))
        return std::nullopt;
  return m;
}

int64_t epochNow() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

constexpr const char *kKindKey = "phantom.kind";
constexpr const char *kSensorKey = "phantom.sensor";
constexpr const char *kToDeviceKey = "phantom.toDevice";
constexpr const char *kDeviceKey = "phantom.device";
// A metadata record, and what is in it.
constexpr const char *kTakeRecord = "phantom.take";
constexpr const char *kEndKey = "endNs";

} // namespace

void phRegisterSensorRecordingCodec(
    std::shared_ptr<const PhSensorRecordingCodec> codec) {
  if (!codec)
    return;
  Registry &r = registry();
  std::lock_guard lock(r.mutex);
  r.codecs[codec->kind()] = std::move(codec);
}

void phUnregisterSensorRecordingCodec(const std::string &kind) {
  Registry &r = registry();
  std::lock_guard lock(r.mutex);
  r.codecs.erase(kind);
}

std::shared_ptr<const PhSensorRecordingCodec>
phSensorRecordingCodec(const std::string &kind) {
  Registry &r = registry();
  std::lock_guard lock(r.mutex);
  const auto found = r.codecs.find(kind);
  return found == r.codecs.end() ? nullptr : found->second;
}

uint64_t
PhSensorRecordingCodec::take(const PhSensor &sensor, uint64_t &seen,
                             const std::string &frameId, int64_t epochOffsetNs,
                             std::vector<PhRecordedSample> &out) const {
  std::vector<PhSampleToWrite> fresh;
  const uint64_t lost = collect(sensor, seen, frameId, epochOffsetNs, fresh);
  for (const PhSampleToWrite &one : fresh)
    out.push_back({one.write(), one.timeNs, one.sequence});
  return lost;
}

std::vector<std::string> phSensorRecordingKinds() {
  Registry &r = registry();
  std::lock_guard lock(r.mutex);
  std::vector<std::string> kinds;
  for (const auto &[kind, codec] : r.codecs)
    kinds.push_back(kind);
  return kinds;
}

// ── Writer ─────────────────────────────────────────────────────────────────

namespace {

// What a sensor is written as.
struct SensorTopic {
  std::string kind;
  std::string name;
  PhMatrix4f toDevice = PhMatrix4f::Identity();
  std::shared_ptr<const PhSensorRecordingCodec> codec;

  std::string key() const { return kind + "/" + name; }
  std::string frameId() const { return topicOf(name).substr(1); }
};

// A file, and what is in it so far.
class RecordingFile {
public:
  struct Channel {
    mcap::ChannelId id = 0;
    uint32_t sequence = 0;
  };

  bool open(const std::filesystem::path &file, const std::string &deviceType,
            const std::string &deviceName, std::string &error) {
    std::error_code ignored;
    if (file.has_parent_path())
      std::filesystem::create_directories(file.parent_path(), ignored);
    _out.open(file, std::ios::binary | std::ios::trunc);
    if (!_out) {
      error = std::format("Could not write {}.", PhFilePath::toUtf8(file));
      return false;
    }
    mcap::McapWriterOptions options("ros2");
    options.library = "Phantom Studio";
    options.compression = mcap::Compression::Zstd;
    options.compressionLevel = mcap::CompressionLevel::Fast;
    _writer.open(_out, options);
    // Said for whoever looks at the file; nothing here reads it back.
    (void)_writer.write(mcap::Metadata{
        "phantom", {{"deviceType", deviceType}, {"deviceName", deviceName}}});
    _deviceType = deviceType;
    _schemas.clear();
    _topics.clear();
    _counts = {};
    return true;
  }

  Channel add(const SensorTopic &sensor) {
    auto schema = _schemas.find(sensor.kind);
    if (schema == _schemas.end()) {
      mcap::Schema record(sensor.codec->schemaName(), "ros2msg",
                          sensor.codec->schemaText());
      _writer.addSchema(record);
      schema = _schemas.emplace(sensor.kind, record.id).first;
    }
    std::string topic = topicOf(sensor.name);
    if (_topics.contains(topic))
      topic += "_" + topicOf(sensor.kind).substr(1);
    _topics.insert(topic);
    mcap::Channel channel(topic, "cdr", schema->second,
                          {{kKindKey, sensor.kind},
                           {kSensorKey, sensor.name},
                           {kToDeviceKey, matrixText(sensor.toDevice)},
                           {kDeviceKey, _deviceType}});
    _writer.addChannel(channel);
    return {channel.id, 0};
  }

  void write(Channel &channel, const PhRecordedSample &sample, int64_t timeNs) {
    mcap::Message message;
    message.channelId = channel.id;
    message.sequence = ++channel.sequence;
    message.logTime =
        static_cast<mcap::Timestamp>(std::max<int64_t>(timeNs, 0));
    message.publishTime = message.logTime;
    message.dataSize = sample.data.size();
    message.data = sample.data.data();
    const auto status = _writer.write(message);
    if (!status.ok()) {
      PH_LOG_WARN("Sensor recording: {}", status.message);
      return;
    }
    if (!_counts.messages)
      _counts.firstNs = timeNs;
    _counts.lastNs = std::max(_counts.lastNs, timeNs);
    ++_counts.messages;
  }

  // The take lasts until `end`, or to its last message when that is later.
  // False when the disk did not take it all.
  bool close(int64_t end) {
    if (end > _counts.lastNs) {
      _counts.lastNs = end;
      const auto status = _writer.write(
          mcap::Metadata{kTakeRecord, {{kEndKey, std::to_string(end)}}});
      if (!status.ok())
        PH_LOG_WARN("Sensor recording: {}", status.message);
    }
    _writer.close();
    measure();
    _out.flush();
    const bool isWhole = _out.good();
    _out.close();
    return isWhole;
  }

  void measure() {
    if (const auto at = _out.tellp(); at > 0)
      _counts.written = static_cast<uint64_t>(at);
  }
  PhSensorRecordingWriter::Counts &counts() { return _counts; }

private:
  std::ofstream _out;
  mcap::McapWriter _writer;
  std::string _deviceType;
  std::map<std::string, mcap::SchemaId> _schemas;
  std::set<std::string> _topics;
  PhSensorRecordingWriter::Counts _counts;
};

// What of a sensor was taken already.
struct SensorPlace {
  const PhSensor *sensor = nullptr;
  uint64_t seen = 0;

  // From now on: what it kept from before is not taken.
  explicit SensorPlace(const PhSensor &of)
      : sensor(&of), seen(of.frameCount()) {}
  void find(const PhSensor &now) {
    if (sensor == &now && now.frameCount() >= seen)
      return;
    // The device made it anew: its count starts again.
    sensor = &now;
    seen = 0;
  }
};

// Samples on their way: those that take long are written by the workers, and
// all of them come out in the order they went in.
class SamplesInWork {
public:
  struct One {
    size_t topic = 0; // as whoever put it in counts them
    PhRecordedSample sample;
  };

  void add(size_t topic, PhRecordedSample sample) {
    _waiting.push_back({{topic, std::move(sample)}, {}});
  }
  void add(size_t topic,
           const std::shared_ptr<const PhSensorRecordingCodec> &by,
           PhSampleToWrite sample) {
    Waiting one{{topic, {{}, sample.timeNs, sample.sequence}}, {}};
    if (by->isHeavy()) {
      if (!_workers)
        _workers = std::make_unique<PhSensorWorkers>();
      // The codec stays as long as it is at work.
      one.data = _workers->start(
          [by, write = std::move(sample.write)] { return write(); });
      ++_heavy;
    } else {
      one.one.sample.data = sample.write();
    }
    _waiting.push_back(std::move(one));
  }

  // The next that is done. With `all`, it is waited for; else only when there
  // are more than there should be. Nothing when there is none.
  std::optional<One> next(bool all) {
    if (_waiting.empty())
      return std::nullopt;
    Waiting &first = _waiting.front();
    if (first.data.valid()) {
      if (!all && _heavy <= _workers->most() &&
          first.data.wait_for(std::chrono::seconds(0)) !=
              std::future_status::ready)
        return std::nullopt;
      first.one.sample.data = first.data.get();
      --_heavy;
    }
    One one = std::move(first.one);
    _waiting.pop_front();
    return one;
  }

  size_t size() const { return _waiting.size(); }
  int64_t firstNs() const { return _waiting.front().one.sample.timeNs; }
  int64_t lastNs() const {
    int64_t last = 0;
    for (const Waiting &each : _waiting)
      last = std::max(last, each.one.sample.timeNs);
    return last;
  }

  void clear() {
    _workers.reset();
    _waiting.clear();
    _heavy = 0;
  }

private:
  struct Waiting {
    One one;
    std::future<std::vector<std::byte>> data; // of one the workers have
  };
  std::deque<Waiting> _waiting;
  size_t _heavy = 0;
  std::unique_ptr<PhSensorWorkers> _workers;
};

std::optional<SensorTopic> topicFor(const PhSensor &sensor) {
  auto codec = phSensorRecordingCodec(sensor.kind());
  if (!codec)
    return std::nullopt;
  return SensorTopic{sensor.kind(), sensor.name(), sensor.toDevice(),
                     std::move(codec)};
}

} // namespace

struct PhSensorRecordingWriter::Impl {
  struct Channel {
    SensorTopic topic;
    SensorPlace place;
    RecordingFile::Channel channel;
  };

  RecordingFile file;
  bool open = false;
  int64_t epochOffset = 0;
  std::vector<Channel> channels;
  std::map<std::string, size_t> known;
  std::vector<PhSampleToWrite> fresh;
  SamplesInWork working;
  int64_t end = 0; // since the epoch; 0 for its last message

  void writeWhatIsDone(bool all) {
    while (const auto one = working.next(all))
      file.write(channels[one->topic].channel, one->sample, one->sample.timeNs);
    file.measure();
  }
};

PhSensorRecordingWriter::PhSensorRecordingWriter()
    : _impl(std::make_unique<Impl>()) {}

PhSensorRecordingWriter::~PhSensorRecordingWriter() { close(); }

bool PhSensorRecordingWriter::open(const std::filesystem::path &file,
                                   const std::string &deviceType,
                                   const std::string &deviceName,
                                   std::string &error) {
  close();
  if (!_impl->file.open(file, deviceType, deviceName, error))
    return false;
  _impl->epochOffset = epochNow() - PhHostClock::now();
  _impl->channels.clear();
  _impl->known.clear();
  _impl->end = 0;
  _impl->open = true;
  return true;
}

bool PhSensorRecordingWriter::isOpen() const { return _impl->open; }

bool PhSensorRecordingWriter::record(const PhSensor &sensor) {
  if (!_impl->open)
    return false;
  const std::string key = sensor.kind() + "/" + sensor.name();
  auto found = _impl->known.find(key);
  if (found == _impl->known.end()) {
    auto topic = topicFor(sensor);
    if (!topic)
      return false;
    const auto channel = _impl->file.add(*topic);
    found = _impl->known.emplace(key, _impl->channels.size()).first;
    _impl->channels.push_back(
        {std::move(*topic), SensorPlace(sensor), channel});
    // What it last said may hold on into the take.
    const SensorTopic &made = _impl->channels.back().topic;
    if (auto held = made.codec->standing(
            sensor, made.frameId(), PhHostClock::now() + _impl->epochOffset))
      _impl->working.add(found->second, std::move(*held));
  }
  const size_t at = found->second;
  Impl::Channel &channel = _impl->channels[at];
  channel.place.find(sensor);
  _impl->fresh.clear();
  _impl->file.counts().lost += channel.topic.codec->collect(
      sensor, channel.place.seen, channel.topic.frameId(), _impl->epochOffset,
      _impl->fresh);
  for (PhSampleToWrite &sample : _impl->fresh) {
    _impl->working.add(at, channel.topic.codec, std::move(sample));
    _impl->writeWhatIsDone(false);
  }
  _impl->writeWhatIsDone(false);
  return true;
}

void PhSensorRecordingWriter::endTake() {
  if (_impl->open && counts().messages > 0)
    _impl->end = PhHostClock::now() + _impl->epochOffset;
}

void PhSensorRecordingWriter::close() {
  if (!_impl->open)
    return;
  _impl->writeWhatIsDone(true);
  _impl->working.clear();
  _impl->file.close(_impl->end);
  _impl->open = false;
}

PhSensorRecordingWriter::Counts PhSensorRecordingWriter::counts() const {
  Counts counts = _impl->file.counts();
  // What is still being written is in the take too.
  if (const size_t more = _impl->working.size()) {
    if (!counts.messages)
      counts.firstNs = _impl->working.firstNs();
    counts.lastNs = std::max(counts.lastNs, _impl->working.lastNs());
    counts.messages += more;
  }
  return counts;
}

// ── Memory ─────────────────────────────────────────────────────────────────

namespace {

// Kept with each: a small sample is mostly this.
constexpr uint64_t kBesides = 96;

struct Remembered {
  size_t topic = 0; // of the memory's
  std::shared_ptr<const PhRecordedSample> sample;

  uint64_t bytes() const { return sample->data.size() + kBesides; }
};

} // namespace

struct PhSensorRecordingMemory::Take::Impl {
  std::vector<SensorTopic> topics;
  // What held as it began, then what came, oldest first.
  std::vector<Remembered> held;
  std::vector<Remembered> samples;
  int64_t beginNs = 0; // since the epoch
  int64_t endNs = 0;
  Counts counts;
};

PhSensorRecordingMemory::Take::Take(std::unique_ptr<Impl> impl)
    : _impl(std::move(impl)) {}
PhSensorRecordingMemory::Take::~Take() = default;

PhSensorRecordingMemory::Counts PhSensorRecordingMemory::Take::counts() const {
  return _impl->counts;
}

bool PhSensorRecordingMemory::Take::write(const std::filesystem::path &file,
                                          const std::string &deviceType,
                                          const std::string &deviceName,
                                          std::string &error) const {
  RecordingFile to;
  if (!to.open(file, deviceType, deviceName, error))
    return false;
  std::vector<RecordingFile::Channel> channels;
  for (const SensorTopic &topic : _impl->topics)
    channels.push_back(to.add(topic));
  for (const Remembered &one : _impl->held)
    to.write(channels[one.topic], *one.sample, _impl->beginNs);
  for (const Remembered &one : _impl->samples)
    to.write(channels[one.topic], *one.sample, one.sample->timeNs);
  if (to.close(_impl->endNs))
    return true;
  error = std::format("Could not write all of {}: is the disk full?",
                      PhFilePath::toUtf8(file));
  return false;
}

struct PhSensorRecordingMemory::Impl {
  mutable std::mutex mutex;
  int64_t keepsNs = 0;
  uint64_t most = 0;
  int64_t epochOffset = epochNow() - PhHostClock::now();

  std::vector<SensorTopic> topics;
  std::vector<SensorPlace> places;
  std::vector<std::shared_ptr<const PhRecordedSample>> held;
  std::map<std::string, size_t> known;
  std::deque<Remembered> samples;
  std::vector<PhSampleToWrite> fresh;
  SamplesInWork working;
  uint64_t bytes = 0;
  int64_t sinceNs = 0; // when it began to listen
  int64_t cutNs = 0;   // up to where there was no room for it

  int64_t now() const { return PhHostClock::now() + epochOffset; }

  void keepWhatIsDone(bool all) {
    while (auto one = working.next(all)) {
      samples.push_back({one->topic, std::make_shared<const PhRecordedSample>(
                                         std::move(one->sample))});
      bytes += samples.back().bytes();
    }
  }
  void drop() {
    Remembered &oldest = samples.front();
    bytes -= oldest.bytes();
    if (topics[oldest.topic].codec->holds())
      held[oldest.topic] = std::move(oldest.sample);
    samples.pop_front();
  }
  void trim() {
    const int64_t from = now() - keepsNs;
    while (!samples.empty() && samples.front().sample->timeNs < from)
      drop();
    while (!samples.empty() && bytes > most) {
      cutNs = samples.front().sample->timeNs + 1;
      drop();
    }
  }
  // From when on it knows all there was.
  int64_t begin() const { return std::max({now() - keepsNs, sinceNs, cutNs}); }
  Counts counts() const {
    Counts counts;
    counts.messages = samples.size() + working.size();
    counts.bytes = bytes;
    counts.seconds =
        sinceNs > 0 ? static_cast<double>(now() - begin()) * 1e-9 : 0.0;
    counts.isCut = cutNs > now() - keepsNs;
    return counts;
  }
};

PhSensorRecordingMemory::PhSensorRecordingMemory()
    : _impl(std::make_unique<Impl>()) {}
PhSensorRecordingMemory::~PhSensorRecordingMemory() = default;

void PhSensorRecordingMemory::setLimits(double seconds, uint64_t bytes) {
  std::lock_guard lock(_impl->mutex);
  _impl->keepsNs = static_cast<int64_t>(std::max(0.0, seconds) * 1e9);
  _impl->most = bytes;
  _impl->trim();
}

bool PhSensorRecordingMemory::record(const PhSensor &sensor) {
  std::lock_guard lock(_impl->mutex);
  Impl &impl = *_impl;
  if (impl.sinceNs == 0)
    impl.sinceNs = impl.now();
  const std::string key = sensor.kind() + "/" + sensor.name();
  auto found = impl.known.find(key);
  if (found == impl.known.end()) {
    auto topic = topicFor(sensor);
    if (!topic)
      return false;
    found = impl.known.emplace(key, impl.topics.size()).first;
    impl.places.emplace_back(sensor);
    auto held = topic->codec->standing(sensor, topic->frameId(), impl.sinceNs);
    impl.held.push_back(
        held ? std::make_shared<const PhRecordedSample>(std::move(*held))
             : nullptr);
    impl.topics.push_back(std::move(*topic));
  }
  const size_t at = found->second;
  const SensorTopic &topic = impl.topics[at];
  impl.places[at].find(sensor);
  impl.fresh.clear();
  topic.codec->collect(sensor, impl.places[at].seen, topic.frameId(),
                       impl.epochOffset, impl.fresh);
  for (PhSampleToWrite &sample : impl.fresh) {
    impl.working.add(at, topic.codec, std::move(sample));
    impl.keepWhatIsDone(false);
  }
  impl.keepWhatIsDone(false);
  impl.trim();
  return true;
}

void PhSensorRecordingMemory::clear() {
  std::lock_guard lock(_impl->mutex);
  Impl &impl = *_impl;
  impl.working.clear();
  impl.topics.clear();
  impl.places.clear();
  impl.held.clear();
  impl.known.clear();
  impl.samples.clear();
  impl.bytes = 0;
  impl.sinceNs = impl.cutNs = 0;
}

PhSensorRecordingMemory::Counts PhSensorRecordingMemory::counts() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->counts();
}

std::shared_ptr<const PhSensorRecordingMemory::Take>
PhSensorRecordingMemory::take() const {
  std::lock_guard lock(_impl->mutex);
  Impl &impl = *_impl;
  impl.keepWhatIsDone(true);
  impl.trim();
  auto made = std::make_unique<Take::Impl>();
  made->topics = impl.topics;
  made->beginNs = impl.begin();
  made->endNs = impl.now();
  for (size_t at = 0; at < impl.held.size(); ++at)
    if (impl.held[at])
      made->held.push_back({at, impl.held[at]});
  // Those that came between two looks at the clock.
  for (const Remembered &one : impl.samples)
    if (one.sample->timeNs >= made->beginNs)
      made->samples.push_back(one);
  if (made->samples.empty() && made->held.empty())
    return nullptr;
  made->counts = impl.counts();
  return std::make_shared<const Take>(std::move(made));
}

// ── Reader ─────────────────────────────────────────────────────────────────

struct PhSensorRecordingReader::Impl {
  std::ifstream in;
  mcap::McapReader reader;
  bool open = false;
  std::vector<PhRecordedSensor> sensors;
  std::map<mcap::ChannelId, size_t> index; // channel -> sensor
  std::string deviceType;
  int64_t start = 0;
  int64_t end = 0;
};

PhSensorRecordingReader::PhSensorRecordingReader()
    : _impl(std::make_unique<Impl>()) {}

PhSensorRecordingReader::~PhSensorRecordingReader() { close(); }

bool PhSensorRecordingReader::open(const std::filesystem::path &file,
                                   std::string &error) {
  close();
  _impl->in.open(file, std::ios::binary);
  if (!_impl->in) {
    error = std::format("Could not open {}.", PhFilePath::toUtf8(file));
    return false;
  }
  auto status = _impl->reader.open(_impl->in);
  if (!status.ok()) {
    error = std::format("{} is not an MCAP file: {}", PhFilePath::toUtf8(file),
                        status.message);
    _impl->in.close();
    return false;
  }
  // A file whose writer died has no summary: read through it instead.
  status =
      _impl->reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan);
  if (!status.ok()) {
    error = std::format("Could not read {}: {}", PhFilePath::toUtf8(file),
                        status.message);
    close();
    return false;
  }

  std::vector<mcap::ChannelPtr> channels;
  for (const auto &[id, channel] : _impl->reader.channels())
    channels.push_back(channel);
  std::ranges::sort(channels, {}, [](const auto &c) { return c->id; });
  const auto &statistics = _impl->reader.statistics();
  for (const auto &channel : channels) {
    PhRecordedSensor sensor;
    const auto meta = [&](const char *key) -> std::string {
      const auto found = channel->metadata.find(key);
      return found == channel->metadata.end() ? std::string() : found->second;
    };
    std::shared_ptr<const PhSensorRecordingCodec> codec;
    sensor.kind = meta(kKindKey);
    if (!sensor.kind.empty()) {
      codec = phSensorRecordingCodec(sensor.kind);
    } else if (auto schema = _impl->reader.schema(channel->schemaId)) {
      if (channel->messageEncoding == "cdr")
        codec = codecForSchema(schema->name);
      sensor.kind = codec ? std::string(codec->kind()) : schema->name;
    }
    sensor.name = meta(kSensorKey);
    if (sensor.name.empty())
      sensor.name = channel->topic.starts_with('/') ? channel->topic.substr(1)
                                                    : channel->topic;
    if (auto matrix = matrixFrom(meta(kToDeviceKey)))
      sensor.toDevice = *matrix;
    else if (codec)
      sensor.toDevice = codec->defaultToDevice();
    sensor.readable = codec && channel->messageEncoding == "cdr";
    if (statistics) {
      const auto count = statistics->channelMessageCounts.find(channel->id);
      if (count != statistics->channelMessageCounts.end())
        sensor.messages = count->second;
    }
    if (_impl->deviceType.empty())
      _impl->deviceType = meta(kDeviceKey);
    _impl->index[channel->id] = _impl->sensors.size();
    _impl->sensors.push_back(std::move(sensor));
  }

  if (statistics && statistics->messageCount) {
    _impl->start = static_cast<int64_t>(statistics->messageStartTime);
    _impl->end = static_cast<int64_t>(statistics->messageEndTime);
  } else {
    // No summary: count it.
    bool first = true;
    for (const auto &view : _impl->reader.readMessages()) {
      const auto time = static_cast<int64_t>(view.message.logTime);
      _impl->start = first ? time : std::min(_impl->start, time);
      _impl->end = first ? time : std::max(_impl->end, time);
      first = false;
      const auto found = _impl->index.find(view.message.channelId);
      if (found != _impl->index.end())
        ++_impl->sensors[found->second].messages;
    }
  }
  // How long it went on after that, if it says so.
  const auto said = _impl->reader.metadataIndexes().find(kTakeRecord);
  if (said != _impl->reader.metadataIndexes().end()) {
    mcap::Record record;
    mcap::Metadata take;
    if (mcap::McapReader::ReadRecord(*_impl->reader.dataSource(),
                                     said->second.offset, &record)
            .ok() &&
        mcap::McapReader::ParseMetadata(record, &take).ok()) {
      const std::string &text = take.metadata[kEndKey];
      int64_t end = 0;
      std::from_chars(text.data(), text.data() + text.size(), end);
      _impl->end = std::max(_impl->end, end);
    }
  }
  _impl->open = true;
  return true;
}

void PhSensorRecordingReader::close() {
  _impl->reader.close();
  _impl->in.close();
  _impl->open = false;
  _impl->sensors.clear();
  _impl->index.clear();
  _impl->deviceType.clear();
  _impl->start = _impl->end = 0;
}

const std::vector<PhRecordedSensor> &PhSensorRecordingReader::sensors() const {
  return _impl->sensors;
}
const std::string &PhSensorRecordingReader::deviceType() const {
  return _impl->deviceType;
}
int64_t PhSensorRecordingReader::startNs() const { return _impl->start; }
int64_t PhSensorRecordingReader::endNs() const { return _impl->end; }

bool PhSensorRecordingReader::read(
    int64_t fromNs,
    const std::function<bool(size_t, int64_t, uint64_t,
                             std::span<const std::byte>)> &each) {
  if (!_impl->open)
    return false;
  bool ok = true;
  const auto onProblem = [&](const mcap::Status &status) {
    PH_LOG_WARN("Sensor recording: {}", status.message);
    ok = false;
  };
  mcap::ReadMessageOptions options;
  options.startingAt(
      static_cast<mcap::Timestamp>(std::max<int64_t>(fromNs, 0)));
  options.readOrder = mcap::ReadMessageOptions::ReadOrder::LogTimeOrder;
  for (const auto &view : _impl->reader.readMessages(onProblem, options)) {
    const auto found = _impl->index.find(view.message.channelId);
    if (found == _impl->index.end())
      continue;
    if (!each(found->second, static_cast<int64_t>(view.message.logTime),
              view.message.sequence,
              std::span<const std::byte>(view.message.data,
                                         view.message.dataSize)))
      return ok;
  }
  return ok;
}
