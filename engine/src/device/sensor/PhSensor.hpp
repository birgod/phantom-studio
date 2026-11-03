#pragma once

#include "PhApi.hpp"
#include "PhMatrix.hpp"
#include "PhQuaternion.hpp"
#include "PhRfid.hpp"
#include "PhVector.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

class PhImage;
class PhPointCloud;

// What the engine knows about sensors: the kinds it ships and what one sample
// of each holds. Nothing here names a product, a vendor or a setting -- those
// belong to the plugin that drives the hardware (or simulates it), which fills
// these in and publishes them through PhSensors.hpp.
//
// The units are fixed here rather than per device, so nothing downstream has to
// know which sensor produced a sample: distances in metres, angles in radians,
// acceleration in m/s^2, angular velocity in rad/s, times in nanoseconds.
//
// A kind is its sample type: a struct with a kKind name, published through
// PhSensorOf<Frame>. The set is open -- a plugin defines a kind the same way
// (a thermal camera, joint states, a GNSS fix) without the engine knowing of
// it. What lets everything that does not know a kind still use it are the
// views at the end of this file: a picture to look at, points in space, a
// camera model, a beam. A kind answers those that suit it, and the 3D Sensor
// component and a Media Player show whatever answers, so a new kind needs no
// change to either.
//
// The kinds here:
//   Camera      images: colour, infrared, anything with a pixel grid
//   Depth       a depth image in metres, with the colour registered to it when
//               the device has one
//   Imu         acceleration and angular velocity
//   Range       one distance along one beam
//   LaserScan   distances over a planar fan of beams
//   PointCloud  a 3D cloud of returns
//   Tag         an identified object coming and going: an RFID / NFC card
//   Skeleton    a tracked body's joints: a motion capture suit, markers, a
//               pose estimated from a camera
//   Expressions a face's expressions as weights by name: a face tracker, a
//               performer app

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

// Scanner (x forward, y left, z up) -> optical (x right, y down, z forward):
// the pose a scanner mounted at its device's origin takes (PhSensor::toDevice).
inline PhMatrix4f phSensorScannerToOptical() {
  PhMatrix4f m = PhMatrix4f::Zero();
  m(0, 1) = -1.0f; // right = -left
  m(1, 2) = -1.0f; // down = -up
  m(2, 0) = 1.0f;  // forward
  m(3, 3) = 1.0f;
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
  static PhSensorIntrinsics fromFovY(int width, int height, float fovYRadians) {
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

// ── Samples, one per kind ─────────────────────────────────────────────────
// Published as shared_ptr<const T> and never changed after, so every consumer
// (a graph pin, a texture, a renderer on another thread) can hold the same one
// without copying pixels.
//
// kKind names the kind wherever a sensor is looked up by it (a node's "which
// sensor" list, PhDeviceResource::findSensor). Compared as a string, so a
// sensor made in a plugin's module matches one made here.

struct PhCameraFrame {
  static constexpr const char *kKind = "Camera";
  PhSensorStamp stamp;
  // RGB8 for colour, R8 for monochrome / infrared; other 8-bit formats are
  // allowed and converted by whoever displays them.
  std::shared_ptr<const PhImage> image;
  PhSensorIntrinsics intrinsics;
};

struct PhDepthFrame {
  static constexpr const char *kKind = "Depth";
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
  static constexpr const char *kKind = "Imu";
  PhSensorStamp stamp;
  // In the IMU's own frame. A sample carries whichever the device measured at
  // that instant; the other stays as it last was.
  PhVector3f accel = PhVector3f(0.0f, 0.0f, 0.0f); // m/s^2
  PhVector3f gyro = PhVector3f(0.0f, 0.0f, 0.0f);  // rad/s
  bool hasAccel = false;
  bool hasGyro = false;
};

struct PhRangeFrame {
  static constexpr const char *kKind = "Range";
  PhSensorStamp stamp;
  float range =
      0.0f; // metres along the beam (+z of the sensor's optical frame)
  float minRange = 0.0f;
  float maxRange = 0.0f;
};

// A planar scan: ray i is at angleMin + i * angleIncrement, counter-clockwise
// about +z of the scanner's frame from +x (x forward, y left -- the ROS
// LaserScan convention most 2D LiDAR drivers already speak).
struct PhLaserScanFrame {
  static constexpr const char *kKind = "LaserScan";
  PhSensorStamp stamp;
  std::vector<float> ranges;      // 0 = no return
  std::vector<float> intensities; // empty when the device reports none
  float angleMin = 0.0f;
  float angleIncrement = 0.0f;
  float minRange = 0.0f;
  float maxRange = 0.0f;
};

// A 3D scanner's returns (or any cloud a device measures), in the sensor's own
// frame -- for a scanner x forward, y left, z up; its pose on the device
// carries the turn into the device frame.
struct PhPointCloudFrame {
  static constexpr const char *kKind = "PointCloud";
  PhSensorStamp stamp;
  std::shared_ptr<const PhPointCloud> points;
  // The working range; a return outside it is noise. 0 = unknown.
  float minRange = 0.0f;
  float maxRange = 0.0f;
};

// One edge of a tag reader's field: a tag arrived, or the one there left. A
// reader keeps a history of these, so a consumer slower than the cards (a
// graph at a low rate, a quick tap) still sees every arrival and departure.
struct PhTagFrame {
  static constexpr const char *kKind = "Tag";
  PhSensorStamp stamp;
  bool present = false;
  // The tag that arrived -- or, on a departure, the one that left, so whoever
  // acts on the departure has the identity in hand.
  PhRfidTag tag;
};

// A body's joints as a motion capture device tracks them, in the sensor's own
// frame. That frame is a figure's, not an optical one: x right, y up, z
// forward, left handed (the scene's), metres, with the floor at y = 0 -- so a
// figure retargets from it as from a character node. Its pose on the device
// carries the turn into the device frame (phSensorOpticalToScene()).
struct PhSkeletonJoint {
  // VRM's humanoid name when the device knows which bone it is ("hips",
  // "leftUpperArm"); otherwise the device's own, and a retarget guesses.
  std::string name;
  int parent = -1; // index in the same list; -1 for a root
  // Where the joint is when the body stands in the device's rest pose.
  PhVector3f restPosition = PhVector3f::Zero();
  PhQuaternionf restRotation = PhQuaternionf::Identity();
};

struct PhSkeletonFrame {
  static constexpr const char *kKind = "Skeleton";
  PhSensorStamp stamp;
  // The skeleton, the same from one frame to the next while the device keeps
  // it (shared, not copied).
  std::shared_ptr<const std::vector<PhSkeletonJoint>> joints;
  // Per joint, in the sensor frame.
  std::vector<PhVector3f> positions;
  // Per joint, in the sensor frame. Empty when the device tracks points only;
  // a retarget then turns each bone to point where it points.
  std::vector<PhQuaternionf> rotations;
  // Per joint, 0 (lost) to 1; empty when every joint is tracked.
  std::vector<float> confidence;
};

// A face's expressions as weights by name, 0 to 1, as a face tracker or a
// performer app reports them: VRM's ("happy", "aa", "blink"), ARKit's
// ("jawOpen", "eyeBlinkLeft"), or an avatar's own. Every expression the
// device knows, each time: one missing is not at its last weight but unknown.
struct PhExpressionFrame {
  static constexpr const char *kKind = "Expressions";
  PhSensorStamp stamp;
  std::map<std::string, float> weights;
};

// ── Views ──────────────────────────────────────────────────────────────────
// What a consumer that does not know a kind can take from one of its samples.
// A kind offers a view by overloading the function for its sample type, here
// or beside its own definition in a plugin; PhSensorOf<Frame> finds the
// overload and answers through PhSensor's matching virtual, and a kind with no
// overload simply has no such view.
//
//   phSensorPicture     something to look at, RGBA8 (Media Player, previews)
//   phSensorPoints      points in the sensor's own frame (the 3D view)
//   phSensorIntrinsics  the pinhole the sample was taken through (frustums)
//   phSensorBeam        the length of a single beam along +z (range gizmos)

// How a view is drawn, where the kind leaves a choice. Ignored by views it
// does not concern.
struct PhSensorViewParams {
  // Every stride-th pixel in each direction, for views built from an image.
  int stride = 1;
  // What depth spans: the colour ramp of a depth picture, the cut of depth
  // points. Zero falls back to the sample's own range (points) or the image's
  // own min / max (pictures).
  float minDepth = 0.0f;
  float maxDepth = 0.0f;
};

PH_API std::shared_ptr<const PhImage>
phSensorPicture(const PhCameraFrame &frame, const PhSensorViewParams &params);
// Depth as colour, warm near and cool far.
PH_API std::shared_ptr<const PhImage>
phSensorPicture(const PhDepthFrame &frame, const PhSensorViewParams &params);

PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhDepthFrame &frame, const PhSensorViewParams &params);
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhRangeFrame &frame, const PhSensorViewParams &params);
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhLaserScanFrame &frame, const PhSensorViewParams &params);
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhPointCloudFrame &frame,
               const PhSensorViewParams &params);
// The joints, as points in the sensor frame.
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhSkeletonFrame &frame, const PhSensorViewParams &params);

inline PhSensorIntrinsics phSensorIntrinsics(const PhCameraFrame &frame) {
  return frame.intrinsics;
}
inline PhSensorIntrinsics phSensorIntrinsics(const PhDepthFrame &frame) {
  return frame.intrinsics;
}

inline float phSensorBeam(const PhRangeFrame &frame) { return frame.range; }
