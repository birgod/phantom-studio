#pragma once

#include "PhApi.hpp"
#include "PhDeviceResource.hpp"
#include "PhStillCamera.hpp"
#include <functional>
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
  // The camera thread and its state. Public so the registry stopAll() walks can
  // hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhStillCameraResource();
  ~PhStillCameraResource() override;

  // Which camera, by the id listCameras() gave it. Empty takes the first that
  // no other asset is using.
  std::string getCamera() const;
  void setCamera(const std::string &id);
  // Connected cameras, "id\tname" per line, for the dropdown (options_method).
  std::string getCameraListStr() const;

  // What the thread is doing, for the property panel: the camera it has, or why
  // it has none.
  std::string getStatus() const;

  bool getLiveView() const;
  void setLiveView(bool on);

  // Where pictures are saved. Empty saves nothing: the picture is only on the
  // Photo sensor, and a RAW is lost.
  std::string getSaveDirectory() const;
  void setSaveDirectory(const std::string &directory);
  // Write to the card as well as bringing the picture here.
  bool getKeepOnCamera() const;
  void setKeepOnCamera(bool keep);

  // The exposure settings, by the names in PhStillControl.
  std::string getIso() const;
  void setIso(const std::string &value);
  std::string getAperture() const;
  void setAperture(const std::string &value);
  std::string getShutterSpeed() const;
  void setShutterSpeed(const std::string &value);
  std::string getExposureCompensation() const;
  void setExposureCompensation(const std::string &value);
  std::string getWhiteBalance() const;
  void setWhiteBalance(const std::string &value);
  // "value\tlabel" per line for each of them, as the body offers now
  // (options_method). Known once the camera has opened.
  std::string getIsoListStr() const;
  std::string getApertureListStr() const;
  std::string getShutterSpeedListStr() const;
  std::string getExposureCompensationListStr() const;
  std::string getWhiteBalanceListStr() const;

  // Everything the body has, for scripts and the MCP tools, which reach
  // settings no property names. Empty until the camera has opened.
  std::vector<PhStillCameraControl> getControls() const;
  // Set any of them once, now. Not remembered: an asset's own settings are the
  // properties above. False, with the reason in the log, when it is not open or
  // the body refuses.
  bool setControl(const std::string &name, const std::string &value);

  // Take a picture, for scripts and the MCP tools. The first file's path, empty
  // on failure or when nothing is saved. Waits for the camera.
  std::string takePhoto();

  // Stop the camera threads of every live resource `which` picks. A plugin
  // calls this from finalize() for its own types: the handles and the code
  // their threads run are the plugin's, and it is unmapped right after.
  static void
  stopAll(const std::function<bool(PhStillCameraResource &)> &which);

protected:
  // Cameras connected now. Asked from whichever thread shows the dropdown, and
  // while cameras are open, so it may not disturb them.
  virtual std::vector<PhStillCameraInfo> listCameras() const = 0;

  // Open this camera. On the camera thread. Null with the reason in `error`
  // when it cannot be opened now; it is asked again a second later.
  virtual std::unique_ptr<PhStillCamera>
  openCamera(const PhStillCameraInfo &camera, std::string &error) = 0;

  // Stop the thread now. A derived type's destructor calls this first, since
  // the thread calls openCamera() and the handle's methods -- code that is gone
  // once the derived part is destroyed.
  void stopCamera();

  void onEnable() override;
  void onDisable() override;
};
