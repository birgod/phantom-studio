#pragma once

#include <resource/device/PhDeviceResource.hpp>

#include <cstdint>
#include <memory>
#include <string>

// How the picture comes from the camera.
enum class PhAxisStream : uint8_t {
  Mjpeg, // Motion JPEG over HTTP: each picture whole, more bytes
  H264,  // H.264 over RTSP: a tenth of the bytes, decoded here
};

// An AXIS network camera as a device asset, over VAPIX.
//
// What it offers:
//   "Color"  camera sensor (PhCameraSensor): the camera's video at the
//            resolution, rate and compression asked for, with intrinsics from
//            the horizontal field of view. Either Motion JPEG over HTTP
//            (axis-cgi/mjpg/video.cgi; RGB8), or H.264 over RTSP
//            (axis-media/media.amp), decoded on the GPU where it can be --
//            a tenth of the bytes at 1080p, which two cameras over Wi-Fi
//            want
//   "Lens"   lens encoder sensor: a motorised lens's zoom (0 at its widest,
//            1 at its longest) and focus, 0 to 1, read every two seconds
//            while the asset is in use
//
// Actuators, for a camera with a motorised lens (Optics Control; a P1475-LE,
// not a PTZ dome), named as a PTZ head's are (PhPtzCameraResource):
//   "Zoom"        Level: 0 its widest, 1 its longest
//   "Focus"       Level: the focus, 0 to 1, as the camera counts it
//   "Auto Focus"  Switch: on searches for the focus
// The asset's own `zoom` is the magnification the camera is put at whenever
// it is connected -- the framing, kept with the project -- and Autofocus is a
// button on it. A lens request goes on a thread of its own, so the picture
// does not wait for the motor.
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

  std::string host() const;
  void setHost(const std::string &host);
  int port() const;
  void setPort(int port);
  std::string user() const;
  void setUser(const std::string &user);
  PhAxisStream stream() const;
  void setStream(PhAxisStream stream);
  // The camera's RTSP port, for H.264 (554 unless changed on the camera).
  int rtspPort() const;
  void setRtspPort(int port);

  // "1920x1080"; empty is the camera's own default.
  std::string resolution() const;
  void setResolution(const std::string &resolution);
  // Pictures a second asked for; 0 is as many as the camera sends.
  int frameRate() const;
  void setFrameRate(int fps);
  // AXIS's compression, 0 (best) to 100 (smallest); -1 is the camera's.
  int compression() const;
  void setCompression(int compression);
  // Which of the camera's video sources (1 for a single-sensor camera).
  int channel() const;
  void setChannel(int channel);

  float horizontalFov() const;
  void setHorizontalFov(float degrees);

  // The magnification to put a motorised lens at, 1 to its longest; 0 leaves
  // the lens where it is. Applied when it is set and on every connection.
  float zoom() const;
  void setZoom(float magnification);
  // Whether the focus is searched for once Phantom has moved the zoom.
  bool focusAfterZoom() const;
  void setFocusAfterZoom(bool focus);
  // Search for the focus now (the camera's own autofocus).
  void autofocus();
  // What the lens says, once read: its longest magnification, where it is,
  // and its focus (0 to 1). 0 (and -1 for the focus) until it is known.
  float maxZoom() const;
  float currentZoom() const;
  float currentFocus() const;
  // The last lens request's failure, empty when it went through.
  std::string lensProblem() const;

  // What the camera said it is, once connected.
  std::string model() const;
  std::string firmware() const;
  std::string serial() const;
  // Pictures received since it was opened.
  uint64_t frameCount() const;

  // The request the picture comes from, path and query: video.cgi's or
  // media.amp's, as the stream is.
  std::string videoUri() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
