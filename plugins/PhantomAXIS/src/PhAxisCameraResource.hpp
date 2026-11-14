#pragma once

#include <PhDeviceResource.hpp>
#include <functional>
#include <memory>
#include <string>

// An AXIS network camera as a device asset, over VAPIX.
//
// What it offers:
//   "Color"  camera sensor (PhCameraSensor): the camera's Motion JPEG
//            (axis-cgi/mjpg/video.cgi) at the resolution, rate and
//            compression asked for, as decoded (RGB8), with intrinsics from
//            the horizontal field of view
//
// The connection is opened while anything uses the asset, and opened again
// when it drops: a camera rebooting, a cable pulled. The model and AXIS OS
// version are read on connecting (basicdeviceinfo.cgi), for the panel and the
// log -- what a P1455-LE and a P1465-LE can do on board differs.
//
// The password is not part of the asset (assets are committed): it is looked
// up in the user's AXIS settings under "user@host", then "host", and failing
// both in the PHANTOM_AXIS_PASSWORD environment variable.
class PhAxisCameraResource : public PhDeviceResource {
public:
  // Shared with the capture thread; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhAxisCameraResource();
  ~PhAxisCameraResource() override;

  PhAxisCameraResource(const PhAxisCameraResource &) = delete;
  PhAxisCameraResource &operator=(const PhAxisCameraResource &) = delete;

  std::string getHost() const;
  void setHost(const std::string &host);
  int getPort() const;
  void setPort(int port);
  std::string getUser() const;
  void setUser(const std::string &user);

  // "1920x1080"; empty is the camera's own default.
  std::string getResolution() const;
  void setResolution(const std::string &resolution);
  // Pictures a second asked for; 0 is as many as the camera sends.
  int getFrameRate() const;
  void setFrameRate(int fps);
  // AXIS's compression, 0 (best) to 100 (smallest); -1 is the camera's.
  int getCompression() const;
  void setCompression(int compression);
  // Which of the camera's video sources (1 for a single-sensor camera).
  int getChannel() const;
  void setChannel(int channel);

  float getHorizontalFov() const;
  void setHorizontalFov(float degrees);

  // What the camera said it is, once connected.
  std::string getModel() const;
  std::string getFirmware() const;
  std::string getSerial() const;
  // What it is doing, or why it is not.
  std::string getStatus() const;
  // Pictures received since it was opened.
  uint64_t getFrameCount() const;

  // The request the picture comes from, path and query.
  std::string videoUri() const;

  // Stops every camera's capture, for the plugin's unload: their threads run
  // this module's code.
  static void stopAll();

protected:
  void onEnable() override;
  void onDisable() override;
};
