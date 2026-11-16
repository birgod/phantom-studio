#pragma once

#include <device/depthcamera/PhDepthCamera.hpp>

#include <vector>

#include <k4a/k4a.h>

// What the SDK's types mean in the engine's, with no camera involved.
namespace PhAzureKinect {

// The camera has a fixed list of modes: there is nothing to ask a device.
std::vector<PhDepthCameraMode> depthModes();
std::vector<PhDepthCameraMode> colorModes();

struct StreamChoice {
  k4a_depth_mode_t depth = K4A_DEPTH_MODE_OFF;
  k4a_color_resolution_t color = K4A_COLOR_RESOLUTION_OFF;
  k4a_fps_t fps = K4A_FRAMES_PER_SECOND_30;
  // Something asked for could not be had as asked: a mode this camera does not
  // have, or two streams at different rates.
  bool fellBack = false;
};

// What to start the camera with. Both streams run at one rate, so it is the
// lower of those asked for, and the highest the chosen modes allow. With
// neither stream wanted, the lightest depth mode: the IMU only runs while a
// camera does.
StreamChoice chooseStreams(bool wantDepth, const PhDepthCameraMode &depthMode,
                           bool wantColor, const PhDepthCameraMode &colorMode);

// A depth mode's working range in metres, as the SDK's viewer has it. Zeros
// when it is off.
struct DepthRange {
  float min = 0.0f;
  float max = 0.0f;
};
DepthRange depthRange(k4a_depth_mode_t mode);

PhCameraIntrinsics intrinsicsOf(const k4a_calibration_camera_t &camera);

// Rotation row-major, translation in millimetres: to = R * from + t.
PhMatrix4f toMatrix(const k4a_calibration_extrinsics_t &extrinsics);

} // namespace PhAzureKinect
