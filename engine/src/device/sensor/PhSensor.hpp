#pragma once

#include "PhMatrix.hpp"
#include "PhRfid.hpp"
#include "PhVector.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhImage;
class PhPointCloud;

// What the engine knows about sensors: the kinds there are and what one sample
// of each kind holds. Nothing here names a product, a vendor or a setting --
// those belong to the plugin that drives the hardware (or simulates it), which
// fills these in and publishes them through PhSensors.hpp.
//
// The units are fixed here rather than per device, so nothing downstream has to
// know which sensor produced a sample: distances in metres, angles in radians,
// acceleration in m/s^2, angular velocity in rad/s, times in nanoseconds.

// The kinds of sensor, each with one sample type below and one interface in
// PhSensors.hpp. A device carries any number of them (a depth camera has a
// colour camera, a depth sensor, two infrared cameras and an IMU).
//
// Stored in scenes by name (reflected in PhSensors.cpp), so new kinds are
// appended, never inserted.
enum class PhSensorType : uint8_t {
  Camera, // images: colour, infrared, anything with a pixel grid
  Depth,  // a depth image in metres
  Imu,    // acceleration and angular velocity
  Range,  // one distance along one beam
  Lidar,  // distances over a fan of beams (or a 3D cloud of returns)
  Tag,    // an identified object coming and going: an RFID / NFC card
};

// Which way the axes of a 3D result point.
//
// Every camera-like sensor measures in its optical frame -- x right, y down,
// z forward, right handed -- which is also what OpenCV, PCL and ROS
// (*_optical_frame) use. A scene is left handed with x right, y up and z
// forward, and a camera node looks down its +z, so a point cloud meant to be
// shown under a node is mirrored into that instead: what the sensor saw to the
// right and above stays to the right and above. Which one a result is in is
// recorded on it (PhPointCloud::getSensorToLocal).
enum class PhSensorAxes : uint8_t {
  Optical, // x right, y down, z forward (a scanner: its own x forward, y left)
  Scene,   // x right, y up, z forward: a camera node's axes
};

// Optical -> scene: y flips, which is also what turns right handed into left.
// Its own inverse.
inline PhMatrix4f phSensorOpticalToScene() {
  PhMatrix4f m = PhMatrix4f::Identity();
  m(1, 1) = -1.0f;
  return m;
}

// How an image sensor's lens bends rays. The models OpenCV and the ROS
// camera_info share, so coefficients pass through unchanged.
enum class PhSensorDistortion : uint8_t {
  None,
  BrownConrady,        // OpenCV's k1 k2 p1 p2 k3
  InverseBrownConrady, // the same model, applied the other way
  KannalaBrandt4,      // fisheye: k1 k2 k3 k4
};

// Pinhole intrinsics of an image, in pixels: the five numbers an OpenCV camera
// matrix holds, so an adapter builds K from them without reinterpretation; a
// simulator derives them from a field of view (fromFovY).
//
// Pixel centres are at whole coordinates -- pixel (0, 0) covers -0.5..0.5 --
// as OpenCV and librealsense have them. A half-pixel slip here is millimetres
// at arm's length, between two things that both look right on their own.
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
  // distortion: depth sensors rectify their depth image.
  PhVector3f deproject(float u, float v, float z) const {
    return PhVector3f((u - cx) / fx * z, (v - cy) / fy * z, z);
  }

  // Optical-frame point -> pixel. Undefined for z <= 0.
  PhVector2f project(const PhVector3f &p) const {
    return PhVector2f(p.x() / p.z() * fx + cx, p.y() / p.z() * fy + cy);
  }

  // An ideal pinhole with a vertical field of view, centred: how a rendered or
  // simulated camera (MuJoCo's fovy) describes itself.
  static PhSensorIntrinsics fromFovY(int width, int height,
                                     float fovYRadians) {
    PhSensorIntrinsics k;
    k.width = width;
    k.height = height;
    k.fy = 0.5f * static_cast<float>(height) / std::tan(0.5f * fovYRadians);
    k.fx = k.fy;
    // The middle of the image, in whole-coordinate pixel centres.
    k.cx = 0.5f * static_cast<float>(width - 1);
    k.cy = 0.5f * static_cast<float>(height - 1);
    return k;
  }

  bool operator==(const PhSensorIntrinsics &) const = default;
};

// When a sample was taken, carried by every sample type.
struct PhSensorStamp {
  // The device's own counter, when it has one.
  uint64_t sequence = 0;
  // The device's clock: comparable between the sensors of one device (and,
  // on a hardware-synchronised rig, between devices). 0 when there is none.
  int64_t deviceTimeNs = 0;
  // Steady clock when the sample reached the host -- the clock
  // PhFrameStamp::now() reads, so it compares with everything else the engine
  // timestamps. Filled in on publishing when the producer leaves it 0.
  int64_t hostTimeNs = 0;
};

// ── Samples, one per sensor type ──────────────────────────────────────────
// Published as shared_ptr<const T> and never changed after, so every consumer
// (a graph pin, a texture, a renderer on another thread) can hold the same one
// without copying pixels.

struct PhCameraFrame {
  static constexpr PhSensorType kSensorType = PhSensorType::Camera;
  PhSensorStamp stamp;
  // RGB8 for colour, R8 for monochrome / infrared; other 8-bit formats are
  // allowed and converted by whoever displays them.
  std::shared_ptr<const PhImage> image;
  PhSensorIntrinsics intrinsics;
};

struct PhDepthFrame {
  static constexpr PhSensorType kSensorType = PhSensorType::Depth;
  PhSensorStamp stamp;
  // R32F, metres along the optical axis; 0 = no reading.
  std::shared_ptr<const PhImage> depth;
  PhSensorIntrinsics intrinsics;
  // The working range; a reading outside it is noise. 0 = unknown.
  float minRange = 0.0f;
  float maxRange = 0.0f;
  // Colour on the same pixel grid, when the device registers one to the
  // other: color(x, y) is the colour of the point depth(x, y) measured. What
  // colours a point cloud. Null when there is none.
  std::shared_ptr<const PhImage> color;
};

struct PhImuFrame {
  static constexpr PhSensorType kSensorType = PhSensorType::Imu;
  PhSensorStamp stamp;
  // In the IMU's own frame. A sample carries whichever the device measured at
  // that instant; the other stays as it last was.
  PhVector3f accel = PhVector3f(0.0f, 0.0f, 0.0f); // m/s^2
  PhVector3f gyro = PhVector3f(0.0f, 0.0f, 0.0f);  // rad/s
  bool hasAccel = false;
  bool hasGyro = false;
};

struct PhRangeFrame {
  static constexpr PhSensorType kSensorType = PhSensorType::Range;
  PhSensorStamp stamp;
  float range = 0.0f; // metres along the beam (+z of the sensor's optical frame)
  float minRange = 0.0f;
  float maxRange = 0.0f;
};

struct PhLidarFrame {
  static constexpr PhSensorType kSensorType = PhSensorType::Lidar;
  PhSensorStamp stamp;
  // A planar scan: ray i is at angleMin + i * angleIncrement, counter-clockwise
  // about +z of the scanner's frame from +x (x forward, y left -- the ROS
  // LaserScan convention most 2D LiDAR drivers already speak). 0 = no return.
  std::vector<float> ranges;
  std::vector<float> intensities; // empty when the device reports none
  float angleMin = 0.0f;
  float angleIncrement = 0.0f;
  float minRange = 0.0f;
  float maxRange = 0.0f;
  // A 3D scanner's returns instead, in the scanner's frame. Null for a planar
  // one.
  std::shared_ptr<const PhPointCloud> points;
};

// One edge of a tag reader's field: a tag arrived, or the one there left. A
// reader keeps a history of these, so a consumer slower than the cards (a
// graph at a low rate, a quick tap) still sees every arrival and departure.
struct PhTagFrame {
  static constexpr PhSensorType kSensorType = PhSensorType::Tag;
  PhSensorStamp stamp;
  bool present = false;
  // The tag that arrived -- or, on a departure, the one that left, so whoever
  // acts on the departure has the identity in hand.
  PhRfidTag tag;
};
