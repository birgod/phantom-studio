#pragma once

#include "core/PhTimecode.hpp"
#include "device/rfid/PhRfid.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

class PhImage;
class PhMesh3d;
class PhPointCloud;

// What the engine knows about sensors: the common kinds and what one sample of
// each holds. Nothing here names a product, a vendor or a setting -- those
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
// The kinds here, which several sorts of device share:
//   Camera      images: colour, infrared, anything with a pixel grid
//   Imu         acceleration and angular velocity
//   Tag         an identified object coming and going: an RFID / NFC card
//   Skeleton    a tracked body's joints: a motion capture suit, markers, a
//               pose estimated from a camera
//   Expressions a face's expressions as weights by name: a face tracker, a
//               performer app
//   Pose        where a tracked thing is and how it is turned: a camera
//   tracker,
//               a robotic head, a headset
//   LensEncoder where a lens's rings are: a tracked camera's zoom and focus
//   Timecode    which frame a show's clock is on: LTC, Art-Net, a video
//               signal's timecode
//
// And beside the devices that measure them, the same way a plugin's are:
//   Depth       a depth image (PhDepthCamera.hpp)
//   Range, LaserScan, PointCloud  distances measured by a beam (PhRange.hpp)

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
// sensor" list, PhSensorSourceResource::findSensor). Compared as a string, so a
// sensor made in a plugin's module matches one made here.

struct PhCameraFrame {
  static constexpr const char *kKind = "Camera";
  PhSensorStamp stamp;
  // RGB8 for colour, R8 for monochrome / infrared; other 8-bit formats are
  // allowed and converted by whoever displays them.
  std::shared_ptr<const PhImage> image;
  PhCameraIntrinsics intrinsics;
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

// A surface: a map's, a scanned thing's. Triangles in the sensor's own frame;
// a new sample is the whole surface again.
struct PhMeshFrame {
  static constexpr const char *kKind = "Mesh";
  PhSensorStamp stamp;
  std::shared_ptr<const PhMesh3d> mesh;
};

// Where a tracked thing is, in the tracker's own space, in a scene's axes: x
// right, y up, z forward, left handed, metres. At no rotation it looks down +z,
// as a camera node does -- so a node under one standing for the tracker's
// origin takes these as they are.
struct PhPoseFrame {
  static constexpr const char *kKind = "Pose";
  PhSensorStamp stamp;
  PhVector3f position = PhVector3f::Zero();
  PhQuaternionf rotation = PhQuaternionf::Identity();
};

// Where a lens's rings are, 0 to 1 -- the positions a Lens asset's measurements
// are made at. An encoder's own units are the device's business: it knows the
// range it was shown.
struct PhLensEncoderFrame {
  static constexpr const char *kKind = "LensEncoder";
  PhSensorStamp stamp;
  float zoom = 0.0f;
  float focus = 0.0f;
  float iris = 0.0f;
  bool hasIris = false; // most trackers report only the other two
};

// Which frame a clock is on, as a timecode reader hears it: one sample per
// frame, stamped with when that frame began. Between samples a consumer counts
// on at `speed` (phTimecodeAt), so it is read at any instant, not only when a
// frame arrives.
struct PhTimecodeFrame {
  static constexpr const char *kKind = "Timecode";
  PhSensorStamp stamp; // hostTimeNs: when this frame began
  PhTimecode timecode;
  // Frames per frame of real time at the timecode's rate: 1 playing, 0.5 at
  // half speed, negative backwards.
  double speed = 1.0;
  // False on the sample a reader publishes when the code stops (the tape is
  // parked, the cable pulled): `timecode` is where it stopped.
  bool running = true;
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
//   phSensorMesh        a surface in the sensor's own frame (the 3D view)
//   phSensorFields      the sample as named values: a row of a log, a table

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

// One named value of a sample, in the kind's fixed units. A kind names its
// fields the same every sample (a device's Values and a face's expressions
// name theirs), so they line up as columns.
struct PhSensorField {
  std::string name;
  std::variant<bool, int64_t, double, std::string> value;
};
using PhSensorFields = std::vector<PhSensorField>;

// A sample as fields, and when it was taken on PhFrameStamp::now()'s clock.
struct PhSensorRow {
  int64_t timeNs = 0;
  PhSensorFields fields;
};

PH_API PhSensorFields phSensorFields(const PhImuFrame &frame);
PH_API PhSensorFields phSensorFields(const PhTagFrame &frame);
PH_API PhSensorFields phSensorFields(const PhExpressionFrame &frame);
PH_API PhSensorFields phSensorFields(const PhPoseFrame &frame);
PH_API PhSensorFields phSensorFields(const PhLensEncoderFrame &frame);
PH_API PhSensorFields phSensorFields(const PhTimecodeFrame &frame);

// The joints, as points in the sensor frame.
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhSkeletonFrame &frame, const PhSensorViewParams &params);

inline std::shared_ptr<const PhMesh3d> phSensorMesh(const PhMeshFrame &frame) {
  return frame.mesh;
}

inline PhCameraIntrinsics phSensorIntrinsics(const PhCameraFrame &frame) {
  return frame.intrinsics;
}
