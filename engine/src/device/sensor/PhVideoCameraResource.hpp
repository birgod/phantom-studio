#pragma once

#include "PhApi.hpp"
#include "PhDeviceResource.hpp"
#include "PhRef.hpp"
#include <memory>

class PhMediaResource;

// A video input as a camera device: what makes a webcam -- or any other media
// input: an NDI or SDI feed, a capture card, a movie standing in for a camera
// -- a Camera sensor, so the Camera Sensor node, the 3D view and an ML
// pipeline take it the way they take a depth camera's colour stream. The other
// direction of PhSensorVideoResource.
//
// The video asset stays what it is, and everything that shows it keeps showing
// it; this only reads the same capture. So a webcam on a 2D canvas and the same
// webcam feeding a detector are one device opened once.
//
// What it offers:
//   "Color"  camera sensor (PhCameraSensor): every new frame, RGBA8, with
//            intrinsics -- a pinhole of the given horizontal field of view,
//            or the calibration when one is entered
//
// While in use, a thread of its own watches the video for new frames, so the
// sensor fills at the video's rate whatever reads it. A movie is played,
// looping, from the start.
class PH_API PhVideoCameraResource : public PhDeviceResource {
public:
  // The capture state the watching thread shares. Public so that thread can
  // hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhVideoCameraResource();
  ~PhVideoCameraResource() override;

  PhSharedRef<PhMediaResource> getVideo() const;
  void setVideo(PhSharedRef<PhMediaResource> video);

  // The lens, as a horizontal field of view in degrees: what a webcam's data
  // sheet gives, and enough for a frustum and a rough deprojection.
  float getHorizontalFov() const;
  void setHorizontalFov(float degrees);

  // A calibration, when there is one (OpenCV calibrateCamera, ROS
  // camera_info), at the resolution the video runs at. A focal length of 0
  // means none: the field of view above is used. A principal point of 0 is
  // the middle of the image.
  float getFx() const;
  void setFx(float pixels);
  float getFy() const;
  void setFy(float pixels);
  float getCx() const;
  void setCx(float pixels);
  float getCy() const;
  void setCy(float pixels);
  // Brown-Conrady distortion, OpenCV's k1 k2 p1 p2 k3. All 0 is none.
  float getK1() const;
  void setK1(float k);
  float getK2() const;
  void setK2(float k);
  float getP1() const;
  void setP1(float p);
  float getP2() const;
  void setP2(float p);
  float getK3() const;
  void setK3(float k);

protected:
  void onEnable() override;
  void onDisable() override;
};
