#pragma once

#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhImage;

// Shared sensor value types. Header-only so the device handles (in provider
// plugins), the mock provider, the engine subsystem (PhSensorServer), the graph
// nodes and any adapter (OpenCV, PCL, an ML backend, a simulator) all share one
// vocabulary -- the same split PhRfid.hpp and PhPeripheral.hpp use.
//
// The units are fixed here rather than per device, so nothing downstream has to
// know which sensor produced a frame: distances in metres, angles in radians,
// acceleration in m/s^2, angular velocity in rad/s, times in nanoseconds.

// What a stream measures. A device offers several (a depth camera has depth,
// colour, infrared and often an IMU); a single-beam laser offers one.
//
// Values are stored in scenes as names (reflected below), so new kinds are
// appended, never inserted.
enum class PhSensorStreamKind : uint8_t {
  Unknown,
  // Images. `PhSensorFrame::image` carries them:
  Color,    // RGB8
  Depth,    // R32F, metres along the optical axis; 0 = no reading
  Infrared, // R8
  // Readings. `PhSensorFrame::values` carries them:
  Accel, // [x, y, z] m/s^2, in the stream's own frame
  Gyro,  // [x, y, z] rad/s
  Range, // [distance] metres: a single-beam rangefinder / ToF
  Scan,  // [r0 .. rN-1] metres over PhSensorScanGeometry: a planar LiDAR
};

// Which way the axes of a 3D result point.
//
// Every camera-like stream measures in its optical frame -- x right, y down,
// z forward -- which is also what OpenCV, PCL, ROS (*_optical_frame) and
// librealsense use. A scene is right handed with y up and a camera looking down
// -z, so a point cloud meant to be shown under a node is flipped into that
// instead. Which one a result is in is recorded on it
// (PhPointCloud::getSensorToLocal), so either can be recovered from the other.
enum class PhSensorAxes : uint8_t {
  Optical, // x right, y down, z forward
  Scene,   // x right, y up, z backward (the engine's camera convention)
};

// Optical -> scene: a half turn about x. Its own inverse.
inline PhMatrix4f phSensorOpticalToScene() {
  PhMatrix4f m = PhMatrix4f::Identity();
  m(1, 1) = -1.0f;
  m(2, 2) = -1.0f;
  return m;
}

// How an image stream's lens bends rays. Named after the models librealsense,
// OpenCV and the ROS camera_info share, so coefficients pass through unchanged.
enum class PhSensorDistortion : uint8_t {
  None,
  BrownConrady,        // OpenCV's k1 k2 p1 p2 k3
  InverseBrownConrady, // the same model, applied the other way
  KannalaBrandt4,      // fisheye: k1 k2 k3 k4
};

// Pinhole intrinsics of an image stream, in pixels. The same five numbers an
// OpenCV camera matrix holds, so an adapter builds cv::Mat K from them without
// reinterpretation; a simulator derives them from a field of view (fromFovY).
struct PhSensorIntrinsics {
  int width = 0;
  int height = 0;
  float fx = 0.0f;
  float fy = 0.0f;
  float cx = 0.0f;
  float cy = 0.0f;
  PhSensorDistortion distortion = PhSensorDistortion::None;
  std::array<float, 5> coeffs{};

  bool isValid() const { return width > 0 && height > 0 && fx > 0 && fy > 0; }

  // Pixel (u, v) seen at depth `z` -> a point in the optical frame. Ignores
  // distortion: depth cameras rectify their depth image, and so does anything
  // that hands depth to this.
  PhVector3f deproject(float u, float v, float z) const {
    return PhVector3f((u - cx) / fx * z, (v - cy) / fy * z, z);
  }

  // Optical-frame point -> pixel. Undefined for z <= 0.
  PhVector2f project(const PhVector3f &p) const {
    return PhVector2f(p.x() / p.z() * fx + cx, p.y() / p.z() * fy + cy);
  }

  // An ideal pinhole with a vertical field of view, centred: how a rendered
  // or simulated camera (MuJoCo's fovy) describes itself.
  static PhSensorIntrinsics fromFovY(int width, int height,
                                     float fovYRadians) {
    PhSensorIntrinsics k;
    k.width = width;
    k.height = height;
    k.fy = 0.5f * static_cast<float>(height) / std::tan(0.5f * fovYRadians);
    k.fx = k.fy;
    k.cx = 0.5f * static_cast<float>(width);
    k.cy = 0.5f * static_cast<float>(height);
    return k;
  }

  bool operator==(const PhSensorIntrinsics &) const = default;
};

// Where the rays of a planar scan point: ray i is at angleMin + i *
// angleIncrement, counter-clockwise about +z of the scanner's frame from +x
// (the ROS LaserScan convention, which most 2D LiDAR drivers already speak).
struct PhSensorScanGeometry {
  float angleMin = 0.0f;
  float angleIncrement = 0.0f;

  bool operator==(const PhSensorScanGeometry &) const = default;
};

// One stream as a device describes it, before anything is started.
struct PhSensorStreamInfo {
  PhSensorStreamKind kind = PhSensorStreamKind::Unknown;
  int index = 0;    // to tell two of a kind apart (left / right infrared)
  std::string name; // provider vocabulary: "Infrared 1"

  bool operator==(const PhSensorStreamInfo &) const = default;
};

// One device. `id` is provider-local as a provider reports it; PhSensorServer
// qualifies it with the provider name ("realsense:233522071234") and splits it
// again on the way back, so a provider never composes or parses the prefix.
struct PhSensorDeviceInfo {
  std::string id;
  std::string name;     // human name for the editor dropdown
  std::string provider; // filled in by PhSensorServer
  std::string serial;   // empty when the device has none
  std::vector<PhSensorStreamInfo> streams;

  bool operator==(const PhSensorDeviceInfo &) const = default;
};

// What a consumer asks of one stream. Zero means "whatever the device
// prefers", so a request names only what it cares about.
struct PhSensorStreamRequest {
  PhSensorStreamKind kind = PhSensorStreamKind::Unknown;
  int index = 0;
  int width = 0;
  int height = 0;
  int fps = 0;

  bool operator==(const PhSensorStreamRequest &) const = default;
};

// What a device is started with. Several consumers share a device, so the
// server merges their configs (PhSensorConfig::merge) and the device runs the
// union -- a consumer gets at least what it asked for, never less.
struct PhSensorConfig {
  std::vector<PhSensorStreamRequest> streams;
  // Resample depth onto the colour stream's pixel grid, so depth(x, y) and
  // color(x, y) are the same ray and the depth frame carries the colour
  // stream's intrinsics. What colouring a point cloud, or masking depth by a
  // detector run on colour, needs.
  bool alignDepthToColor = false;

  const PhSensorStreamRequest *find(PhSensorStreamKind kind,
                                    int index = 0) const {
    for (const auto &stream : streams)
      if (stream.kind == kind && stream.index == index)
        return &stream;
    return nullptr;
  }
  bool has(PhSensorStreamKind kind, int index = 0) const {
    return find(kind, index) != nullptr;
  }

  // Add what `other` asks for. A stream both ask for keeps this config's
  // profile: a running stream is not reconfigured under its first consumer
  // because a second one would have liked another resolution.
  void merge(const PhSensorConfig &other) {
    for (const auto &stream : other.streams)
      if (!has(stream.kind, stream.index))
        streams.push_back(stream);
    alignDepthToColor = alignDepthToColor || other.alignDepthToColor;
  }

  bool operator==(const PhSensorConfig &) const = default;
};

// One sample of one stream.
struct PhSensorFrame {
  PhSensorStreamKind kind = PhSensorStreamKind::Unknown;
  int index = 0;
  uint64_t sequence = 0; // the device's own frame counter, when it has one
  // The device's clock, comparable between streams of one device (and, on a
  // hardware-synchronised rig, between devices). 0 when there is none.
  int64_t deviceTimeNs = 0;
  // Steady clock when the frame reached the host: the same clock
  // PhFrameStamp::now() reads, so it compares with everything else the engine
  // timestamps.
  int64_t hostTimeNs = 0;

  // Image streams (see PhSensorStreamKind for each format). Shared and
  // immutable once the frame is published.
  std::shared_ptr<const PhImage> image;
  PhSensorIntrinsics intrinsics;

  // Reading streams.
  std::vector<float> values;
  PhSensorScanGeometry scan;

  // The usable span of a distance measurement, in metres (0 = unknown). For
  // depth it is the device's working range; a value outside it is noise.
  float minRange = 0.0f;
  float maxRange = 0.0f;

  // This stream's frame in the device's: the extrinsics that relate one
  // stream of a device to another (depth -> colour is
  // color.toDevice.inverse() * depth.toDevice).
  PhMatrix4f toDevice = PhMatrix4f::Identity();
};

// The frames a device produced together -- one of each stream that has a new
// sample. Published by PhSensorServer as shared_ptr<const PhSensorFrameSet>
// and never changed after, so every subscriber and graph pin can hold the same
// one without copying pixels.
struct PhSensorFrameSet {
  std::string deviceId; // qualified; filled in by PhSensorServer
  uint64_t sequence = 0; // per device, counted by PhSensorServer from 1
  int64_t hostTimeNs = 0;
  // Whether the depth frame has been resampled onto the colour grid (see
  // PhSensorConfig::alignDepthToColor).
  bool depthAlignedToColor = false;
  std::vector<PhSensorFrame> frames;

  const PhSensorFrame *find(PhSensorStreamKind kind, int index = 0) const {
    for (const auto &frame : frames)
      if (frame.kind == kind && frame.index == index)
        return &frame;
    return nullptr;
  }
};

// A device setting (laser power, exposure, emitter on/off). Every setting is a
// number so one generic editor and one graph node can drive any device: a
// switch is 0/1, a choice is its index.
struct PhSensorOption {
  std::string name; // provider vocabulary: "Laser Power"
  std::string description;
  float value = 0.0f;
  float min = 0.0f;
  float max = 0.0f;
  float step = 0.0f;
  float defaultValue = 0.0f;
  bool readOnly = false;

  bool operator==(const PhSensorOption &) const = default;
};
