#pragma once

#include "core/PhImage.hpp"
#include "core/PhPointCloud.hpp"
#include "device/sensor/PhSensors.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// A depth camera's measurement: an image of distances. What sets it apart from
// a laser measuring range (PhRange.hpp) is the pixel grid and the lens, which
// are what register it to a colour image and turn it back into points. The
// sample is the same whoever produced it: a RealSense, a ROS topic, a
// simulator.

struct PhDepthFrame {
  static constexpr const char *kKind = "Depth";
  PhSensorStamp stamp;
  // R32F, metres along the optical axis; 0 = no reading.
  std::shared_ptr<const PhImage> depth;
  PhCameraIntrinsics intrinsics;
  // The working range; a reading outside it is noise. 0 = unknown.
  float minRange = 0.0f;
  float maxRange = 0.0f;
  // Colour on the same pixel grid, when the device registers one to the
  // other: color(x, y) is the colour of the point depth(x, y) measured. What
  // colours a point cloud. Null when there is none.
  std::shared_ptr<const PhImage> color;
};

using PhDepthSensor = PhSensorOf<PhDepthFrame>;

// Depth as colour, warm near and cool far.
PH_API std::shared_ptr<const PhImage>
phSensorPicture(const PhDepthFrame &frame, const PhSensorViewParams &params);
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhDepthFrame &frame, const PhSensorViewParams &params);
inline PhCameraIntrinsics phSensorIntrinsics(const PhDepthFrame &frame) {
  return frame.intrinsics;
}

namespace PhDepthOps {

struct PointCloudParams {
  // Take every stride-th pixel in each direction: 2 is a quarter of the
  // points, which is usually what a live view wants.
  int stride = 1;
  // Readings outside [minDepth, maxDepth] metres are dropped. A zero bound
  // falls back to the sample's own working range.
  float minDepth = 0.0f;
  float maxDepth = 0.0f;
  PhSensorAxes axes = PhSensorAxes::Scene;
};

// Whether `color` says what colour each reading of `depth` has: of the same
// size, 8 bits a channel.
PH_API bool colorsDepth(const PhImage *color, const PhImage &depth);

// Depth image (R32F metres) -> points. With `color` (RGB8 / RGBA8 / R8 / BGR
// of the same size as the depth: registered), each point takes its pixel's
// colour; otherwise points are white. Intensity carries the depth.
PH_API PhPointCloud depthToPointCloud(const PhImage &depth,
                                      const PhCameraIntrinsics &intrinsics,
                                      const PhImage *color,
                                      const PointCloudParams &params = {});

// The sample form: coloured by the sample's registered colour when it has one,
// cut to its working range unless `params` says otherwise, stamped with its
// time.
PH_API PhPointCloud depthToPointCloud(const PhDepthFrame &frame,
                                      const PointCloudParams &params = {});

// Depth (R32F metres) -> RGBA8 for looking at: near is warm, far is cool,
// no reading is transparent black. Zero bounds use the image's own min / max.
PH_API std::shared_ptr<PhImage> colorizeDepth(const PhImage &depth,
                                              float minDepth = 0.0f,
                                              float maxDepth = 0.0f);

} // namespace PhDepthOps

// ── The camera ─────────────────────────────────────────────────────────────
// What every RGB-D camera has, whichever SDK drives it. A plugin implements
// PhDepthCamera and derives a PhDepthCameraResource; the thread, reconnecting
// and the settings are written once there.

// One stream profile: a size and a rate. All zero is the camera's own choice.
struct PH_API PhDepthCameraMode {
  int width = 0;
  int height = 0;
  int fps = 0;

  bool isDefault() const { return width == 0 && height == 0 && fps == 0; }
  // "848x480@30", the form an asset stores; empty for the default.
  std::string toString() const;
  // Anything that does not read as a mode is the default.
  static PhDepthCameraMode parse(const std::string &text);
  std::string label() const;

  bool operator==(const PhDepthCameraMode &) const = default;
  // Biggest first, then fastest: the order a dropdown lists them in.
  bool operator<(const PhDepthCameraMode &other) const;
};

// What a camera is started with. A change restarts the stream.
struct PhDepthCameraConfig {
  // Empty takes the first connected camera no other asset is driving.
  std::string serial;
  bool color = true;
  bool depth = true;
  bool infrared = false;
  bool imu = false;
  // Depth and infrared come off the same imagers, so they share a mode.
  PhDepthCameraMode depthMode;
  PhDepthCameraMode colorMode;
  bool registerColor = true;
  bool alignDepthToColor = false;

  bool operator==(const PhDepthCameraConfig &) const = default;
};

// The sensors a config declares. Made by the resource, published into by the
// driver. Null for what is switched off. A stereo camera publishes both
// infrared imagers; a single imager only the first.
struct PhDepthCameraSensors {
  std::shared_ptr<PhCameraSensor> color;
  std::shared_ptr<PhDepthSensor> depth;
  std::shared_ptr<PhCameraSensor> infrared1;
  std::shared_ptr<PhCameraSensor> infrared2;
  std::shared_ptr<PhImuSensor> imu;
};

// A connected camera. The modes are what is known without opening it; an SDK
// that only says once a camera is open leaves them empty
// (PhDepthCamera::modes).
struct PhDepthCameraInfo {
  std::string serial;
  std::string name;
  std::vector<PhDepthCameraMode> depthModes;
  std::vector<PhDepthCameraMode> infraredModes;
  std::vector<PhDepthCameraMode> colorModes;
};

// Reused frame buffers: a stream allocates what its first frames took. A buffer
// is handed out again once nothing but the pool holds it.
class PhDepthCameraImagePool {
public:
  std::shared_ptr<PhImage> acquire(int width, int height,
                                   PhPixelFormat format) {
    for (const auto &image : _images)
      if (image.use_count() == 1 && image->width() == width &&
          image->height() == height && image->format() == format)
        return image;
    auto image = std::make_shared<PhImage>(width, height, format);
    // Bounded: a consumer that holds on to many frames gets fresh ones rather
    // than the pool growing with it. Ones still in use are only forgotten.
    if (_images.size() >= kCapacity)
      _images.erase(_images.begin());
    _images.push_back(image);
    return image;
  }

private:
  static constexpr size_t kCapacity = 6;
  std::vector<std::shared_ptr<PhImage>> _images;
};

// One camera, one driver, across every plugin in the process: the serials being
// streamed. A driver claims before it starts and gives it back when it stops.
PH_API bool phDepthCameraClaim(const std::string &serial);
PH_API void phDepthCameraRelease(const std::string &serial);
PH_API bool phDepthCameraIsClaimed(const std::string &serial);

// A running camera. Made, used and destroyed on the resource's driver thread.
// An SDK's exceptions may pass through pump: the thread logs them and carries
// on.
class PhDepthCamera {
public:
  virtual ~PhDepthCamera() = default;

  virtual const std::string &serial() const = 0;
  virtual const std::string &name() const = 0;

  // One frame set, published. False when none arrived in `timeout`. Silence for
  // long enough and the camera is started again from scratch.
  virtual bool pump(std::chrono::milliseconds timeout) = 0;

  // A source with an end (a recording) has reached it.
  virtual bool ended() const { return false; }

  // What this camera offers, for an SDK that cannot say until it is open.
  virtual PhDepthCameraInfo modes() const { return {}; }
};
