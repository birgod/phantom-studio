#pragma once

#include "device/stillcamera/PhStillCamera.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>
#include <string>
#include <vector>

// A DSLR or mirrorless camera as a device asset. Everything every such camera
// needs is here, written once; a plugin derives a type per SDK and implements
// only listCameras() and openCamera().
//
// What it offers:
//   "Live View"  camera sensor: the body's preview, decoded, as fast as it
//   comes "Photo"      camera sensor: the newest picture taken, decoded. Stays
//   empty
//                for a RAW with no JPEG beside it
//   "Still"      service (PhStillCameraAccess): take a picture, focus
//
// While in use it owns one handle and one thread: requests first, then the
// camera's events, then one live view frame. A camera that will not open
// (off, unplugged, held by another program) is tried again every second, and
// `status` says why.
//
// The exposure properties are held on the camera: sent when it opens, when they
// change, and again if the body moves away from them. An empty one leaves that
// setting to the body. What can be chosen depends on the body and on its mode
// dial, so a value it does not offer now is logged and kept, and takes effect
// once the dial allows it.
class PH_API PhStillCameraResource : public PhDeviceResource {
public:
  // Opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhStillCameraResource();
  ~PhStillCameraResource() override;

  // Which camera, by the id listCameras() gave it. Empty takes the first that
  // no other asset is using.
  std::string camera() const;
  void setCamera(const std::string &id);
  // Connected cameras, "id\tname" per line, for the dropdown
  // (PhMeta::OptionsMethod).
  std::string cameraOptions() const;

  bool liveView() const;
  void setLiveView(bool on);

  // Where pictures are saved. Empty saves nothing: the picture is only on the
  // Photo sensor, and a RAW is lost.
  std::string saveDirectory() const;
  void setSaveDirectory(const std::string &directory);
  // Write to the card as well as bringing the picture here.
  bool keepOnCamera() const;
  void setKeepOnCamera(bool keep);

  // The exposure settings, by the names in PhStillControl.
  std::string iso() const;
  void setIso(const std::string &value);
  std::string aperture() const;
  void setAperture(const std::string &value);
  std::string shutterSpeed() const;
  void setShutterSpeed(const std::string &value);
  std::string exposureCompensation() const;
  void setExposureCompensation(const std::string &value);
  std::string whiteBalance() const;
  void setWhiteBalance(const std::string &value);
  // "value\tlabel" per line for each of them, as the body offers now
  // (PhMeta::OptionsMethod). Known once the camera has opened.
  std::string isoOptions() const;
  std::string apertureOptions() const;
  std::string shutterSpeedOptions() const;
  std::string exposureCompensationOptions() const;
  std::string whiteBalanceOptions() const;

  // Everything the body has, for scripts and the MCP tools, which reach
  // settings no property names. Empty until the camera has opened.
  std::vector<PhStillCameraControl> controls() const;
  // Set any of them once, now. Not remembered: an asset's own settings are the
  // properties above. False, with the reason in the log, when it is not open or
  // the body refuses.
  bool setControl(const std::string &name, const std::string &value);

  // Take a picture, for scripts and the MCP tools. The first file's path, empty
  // on failure or when nothing is saved. Waits for the camera.
  std::string takePhoto();

protected:
  // Cameras connected now. Asked from whichever thread shows the dropdown, and
  // while cameras are open, so it may not disturb them.
  virtual std::vector<PhStillCameraInfo> listCameras() const = 0;

  // Open this camera. On the camera thread. Null with the reason in `error`
  // when it cannot be opened now; it is asked again a second later.
  virtual std::unique_ptr<PhStillCamera>
  openCamera(const PhStillCameraInfo &camera, std::string &error) = 0;

  // The thread and the retries are the device's (PhDeviceResource); a
  // derived type's destructor calls stopDriver().
  std::unique_ptr<Driver> openDriver(std::string &why) override;
};
