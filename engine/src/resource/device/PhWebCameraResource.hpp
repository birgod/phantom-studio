#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhVideoInputResource.hpp"

#include <memory>
#include <string>

// A webcam as a device asset: any camera SDL can open (USB / UVC cameras, a
// laptop's built-in one, a capture card that presents as a camera). It names
// the camera by the name the OS gives it, which survives replugging.
//
// What it offers:
//   "Color"  camera sensor (PhCameraSensor): every frame, RGBA8, with
//            intrinsics -- a pinhole of the given horizontal field of view,
//            or the calibration when one is entered
//
// Like every device, it is shown wherever a picture goes (a Media Player, a
// Media Texture) and read by everything that reads a camera (the Camera
// Sensor node, the 3D Sensor component, an ML pipeline) -- one capture for
// all of them. A colour space is for where the picture is shown; the sensor
// gives it as the camera sends it.
class PH_API PhWebCameraResource : public PhVideoInputResource {
public:
  // Shared with the capture thread. Public so its listener can hold it;
  // opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhWebCameraResource();
  ~PhWebCameraResource() override;

  void setDeviceName(const std::string &name);
  std::string deviceName() const;

  // Resolution, pixel format and rate, as the camera lists them
  // ("1280x720 MJPG 30fps"); empty takes the first the engine decodes well.
  void setFormatKey(const std::string &key);
  std::string formatKey() const;

  std::string deviceOptions() const;
  std::string formatOptions() const;

  // Whether the OS let the camera be read. False until the first frame.
  bool hasPermission() const;

  // The lens, as a horizontal field of view in degrees: what a webcam's data
  // sheet gives, and enough for a frustum and a rough deprojection.
  float horizontalFov() const;
  void setHorizontalFov(float degrees);

  // A calibration, when there is one (OpenCV calibrateCamera, ROS
  // camera_info), at the resolution the camera runs at. A focal length of 0
  // means none: the field of view above is used. A principal point of 0 is
  // the middle of the image.
  float fx() const;
  void setFx(float pixels);
  float fy() const;
  void setFy(float pixels);
  float cx() const;
  void setCx(float pixels);
  float cy() const;
  void setCy(float pixels);
  // Brown-Conrady distortion, OpenCV's k1 k2 p1 p2 k3. All 0 is none.
  float k1() const;
  void setK1(float k);
  float k2() const;
  void setK2(float k);
  float p1() const;
  void setP1(float p);
  float p2() const;
  void setP2(float p);
  float k3() const;
  void setK3(float k);

  // What a frame of this size is published with, from the settings above.
  PhCameraIntrinsics intrinsicsFor(int width, int height) const;

protected:
  void onEnable() override;
  void onDisable() override;
};
