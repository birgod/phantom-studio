#pragma once

#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhSensorNode.hpp"

#include <memory>

// One source node per sensor kind. Each puts its sensor's newest sample on the
// pins once per step, fires "received" on a step that brought a new one, and
// leaves the pins on the last sample otherwise (a sensor slower than the scene
// is the normal case). "timestamp" is the sample's host time in seconds, on the
// clock everything else in the engine is stamped with.

// Camera: "image" is the picture as the sensor produced it (RGB8 colour, R8
// infrared) -- wire it into image, texture and ML nodes. "frame" is the whole
// sample with its intrinsics, which Pixel To Plane takes.
class PH_API PhCameraSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCameraSensorNode();
  ~PhCameraSensorNode() override;
  void process() override;
};

// Depth: "depth" is R32F metres (0 = no reading), "color" the colour image
// registered to it when the device provides one, and "frame" the whole sample
// with its intrinsics, which is what Depth To Point Cloud takes.
class PH_API PhDepthSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDepthSensorNode();
  ~PhDepthSensorNode() override;
  void process() override;
};

// IMU: the newest acceleration (m/s^2) and angular velocity (rad/s) in the
// IMU's frame. "samples" counts what arrived since the last step -- an IMU
// outpaces any graph, and every sample is kept on the sensor for a consumer
// that integrates them.
class PH_API PhImuSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImuSensorNode();
  ~PhImuSensorNode() override;
  void process() override;
};

// Range: one distance in metres; "valid" is false when the beam returned
// nothing usable (outside the sensor's working range).
class PH_API PhRangeSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRangeSensorNode();
  ~PhRangeSensorNode() override;
  void process() override;
};

// Laser scan (a planar LiDAR): "ranges" is the scan as a 1-D tensor (for a
// policy or a model), "pointCloud" the returns as points in scene axes,
// "frame" the whole sample.
class PH_API PhLaserScanSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLaserScanSensorNode();
  ~PhLaserScanSensorNode() override;
  void process() override;
};

// Point cloud (a 3D LiDAR, or any cloud a device measures): "pointCloud" is
// the returns in scene axes, "frame" the whole sample.
class PH_API PhPointCloudSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointCloudSensorNode();
  ~PhPointCloudSensorNode() override;
  void process() override;
};

// Pose (a camera tracker, a headset): where the tracked thing is, "position" in
// metres and "rotation" as Euler angles in degrees, in the order the property
// panel shows (R = Ry * Rx * Rz), in the tracker's space in scene axes.
class PH_API PhPoseSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPoseSensorNode();
  ~PhPoseSensorNode() override;
  void process() override;
};

// Lens encoder: where a lens's rings are, 0 to 1. "iris" is 0 on a device that
// does not report one.
class PH_API PhLensEncoderSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLensEncoderSensorNode();
  ~PhLensEncoderSensorNode() override;
  void process() override;
};

// Timecode (an LTC reader, Art-Net): where a show's clock is, counted on from
// the newest frame heard at its speed, so it moves smoothly between frames.
// "timecode" is the label as text, "time" its seconds since 00:00:00:00 and
// "frameNumber" its frames; "frame" fires when the label changes, "started"
// and "stopped" when the code does.
class PH_API PhTimecodeSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTimecodeSensorNode();
  ~PhTimecodeSensorNode() override;
  void process() override;
};
