#pragma once

#include <resource/device/PhDepthCameraResource.hpp>

#include <cstdint>
#include <memory>
#include <string>

// Where the frames come from. Stored in assets by name.
enum class PhOrbbecInput : uint8_t {
  Camera,    // a camera on USB or the network
  Recording, // a .bag recorded from one (Orbbec Viewer, ob_device_record)
};

// An Orbbec depth camera as a project asset (New Asset > Device > Orbbec
// Device): Femto, Gemini, Astra and the rest the Orbbec SDK drives. What every
// depth camera has is the engine's; here is the SDK, and what only these have:
// a camera on the network, and playing back a recording.
//
// A ToF camera has one infrared imager and publishes "Infrared 1" only. Its
// modes are known once it has streamed, since the SDK only says of an open
// camera.
class PhOrbbecDeviceResource : public PhDepthCameraResource {
public:
  PhOrbbecDeviceResource();
  ~PhOrbbecDeviceResource() override;

  PhOrbbecInput getInput() const;
  void setInput(PhOrbbecInput input);

  // A network camera's IP address, for one not found on its own (another
  // subnet). Wins over the serial number.
  std::string getAddress() const;
  void setAddress(const std::string &address);

  // Recording. The .bag, and whether it plays again from the start when it
  // ends.
  std::string getRecordingPath() const;
  void setRecordingPath(const std::string &path);
  bool getRecordingRepeat() const;
  void setRecordingRepeat(bool repeat);

  // Let the SDK go. Called by the plugin before it is unloaded, once the
  // engine has stopped the cameras: the SDK's threads run code that is
  // unmapped right after.
  static void shutdown();

protected:
  std::vector<PhDepthCameraInfo> listCameras() const override;
  std::unique_ptr<PhDepthCamera> openCamera(const PhDepthCameraConfig &config,
                                            const PhDepthCameraSensors &sensors,
                                            std::string &why) override;
  bool repeatsWhenEnded() const override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
