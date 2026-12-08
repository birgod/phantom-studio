#pragma once

#include "core/PhImage.hpp"
#include "core/PhProvider.hpp"
#include "device/sensor/PhSensor.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// SLAM: where a moving camera is, worked out from what it sees, in a map it
// builds as it goes. A provider (RTAB-Map with PhantomRTABMap) answers only
// where the camera is and where its keyframes are; the map itself -- points,
// voxels, what is free and what is not -- is the engine's (PhSlamMap), built
// from those keyframes, so it is the same whichever provider ran.
//
// Axes. The map is in a scene's axes: x right, y up, z forward, left handed,
// metres; y is up when the provider knows where gravity is (an IMU), else it
// is the first frame's up. A camera is in its scene axes too (optical with y
// flipped: x right, y up, z forward), so a pose is a turn and a shift with no
// mirror in it, and points made with PhSensorAxes::Scene go into the map
// through it. A provider speaking another convention (ROS: x forward, y left,
// z up) converts at its edge.

// What a camera saw at one instant, as a SLAM step takes it.
struct PhSlamFrame {
  // When it was seen: on the device's clock when it has one, else
  // PhFrameStamp::now()'s. The IMU's samples are on the same.
  int64_t timeNs = 0;
  // R32F, metres along the optical axis; 0 = no reading.
  std::shared_ptr<const PhImage> depth;
  // RGB8 on the depth's pixel grid; null when there is none (a provider that
  // needs it says so).
  std::shared_ptr<const PhImage> color;
  PhCameraIntrinsics intrinsics;
  // The IMU's samples since the frame before, their stamp.hostTimeNs on
  // timeNs's clock (the caller puts them on one: a device's own clock when
  // the camera and its IMU share one), in the IMU's own frame, and where
  // the IMU sits: its frame to the camera's optical frame. Optical, not scene
  // axes: a mirror would flip what a gyro measures (an axial vector) the
  // other way from a position. Empty without one.
  std::vector<PhImuFrame> imu;
  PhMatrix4f imuToOptical = PhMatrix4f::Identity();
  // Where something else (a robot's legs or wheels) says the camera is, in
  // its own odometry frame; a provider may use it to bridge what it cannot
  // see.
  std::optional<PhMatrix4f> odometry;
};

struct PhSlamKeyframe {
  int64_t id = 0;
  int64_t timeNs = 0;
  // The camera (scene axes) -> map.
  PhMatrix4f pose = PhMatrix4f::Identity();
};

struct PhSlamResult {
  // False when the provider lost where it is; `pose` is then the last good.
  bool tracking = false;
  PhMatrix4f pose = PhMatrix4f::Identity();
  // The keyframe this frame became, if it did. Its picture is the caller's
  // to keep (PhSlamMap); the provider answers only its pose from then on.
  std::optional<int64_t> keyframe;
  // Rises whenever keyframes already given moved: a loop closed, or the map
  // was found again after a relocalisation, or a map loaded from a file is
  // there (whose keyframes the caller fetches with keyframeFrame()).
  // keyframes() has the new poses.
  uint64_t graphVersion = 0;
  // A word for the status line ("12 keyframes, loop closed").
  std::string note;
  // False while a map loaded from a file has not been found again: `pose` is
  // then in a frame of this run's own (where it started), not the map's.
  bool located = true;
};

// How a SLAM starts.
struct PhSlamSettings {
  // One of a provider's ways (PhSlamMethod::name); empty is the first.
  std::string method;
  // A map saved before (save()). Empty starts a new one.
  std::string mapFile;
  // With a map: find where it is in it and follow, never adding to it.
  bool localizeOnly = false;
  // Readings further than this are left out, in metres; 0 is the provider's
  // own choice.
  float maxDepth = 0.0f;
  // The provider's own settings, by its names (RTAB-Map's
  // "Odom/ImageDecimation"): what only one way has. A name it does not know
  // is its to refuse.
  std::map<std::string, std::string> options;
};

// A running SLAM. Fed from one thread at a time.
class PhSlamSession {
public:
  virtual ~PhSlamSession() = default;
  virtual bool process(const PhSlamFrame &frame, PhSlamResult &result,
                       std::string &error) = 0;
  // Every keyframe with its pose as the provider now believes it.
  virtual std::vector<PhSlamKeyframe> keyframes() const = 0;
  // What a keyframe saw, for one the caller was never handed: those of a map
  // loaded from a file. False when the provider kept no pictures of it.
  virtual bool keyframeFrame(int64_t id, PhSlamFrame &frame) const {
    (void)id;
    (void)frame;
    return false;
  }
  // Writes the map so a later session can load it (PhSlamSettings::mapFile).
  virtual bool save(const std::string &path, std::string &error) = 0;
};

struct PhSlamMethod {
  // Unique among every provider's: what an asset stores ("RTAB-Map RGB-D").
  std::string name;
  bool needsColor = false;
  bool usesImu = false;
  std::string description;
};

// Called from any thread, several at once.
class PhSlamProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "slam";

  virtual std::vector<PhSlamMethod> methods() const = 0;
  std::vector<std::string> offeredNames() const override {
    std::vector<std::string> names;
    for (const auto &method : methods())
      names.push_back(method.name);
    return names;
  }
  // Null with the reason when it cannot start (a map that does not load).
  virtual std::unique_ptr<PhSlamSession>
  createSession(const PhSlamSettings &settings, std::string &error) = 0;
};

// The ways there are, from the providers registered. Safe from any thread.
PH_API std::vector<PhSlamMethod> phSlamMethods();
PH_API std::vector<std::string> phSlamMethodNames();
PH_API std::optional<PhSlamMethod> phFindSlamMethod(const std::string &name);
// A session of the way `settings` names (empty: the first there is), held as
// long as the caller likes: when its provider goes, the session inside is
// destroyed and this answers that it is gone.
PH_API std::unique_ptr<PhSlamSession>
phCreateSlamSession(const PhSlamSettings &settings, std::string &error);
