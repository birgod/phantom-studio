#pragma once

#include <PhDepthCameraResource.hpp>
#include <memory>

// An Intel RealSense camera as a project asset (New Asset > Device > Realsense
// Device). What every depth camera has is the engine's; here is librealsense,
// and what only a RealSense has: the projector and the colour sensor's
// exposure.
class PhRealsenseDeviceResource : public PhDepthCameraResource {
public:
  PhRealsenseDeviceResource();
  ~PhRealsenseDeviceResource() override;

  // The IR projector, which gives the stereo matcher texture on blank walls.
  bool getEmitterEnabled() const;
  void setEmitterEnabled(bool enabled);
  // Its power in milliwatts (0-360 on a D400).
  float getLaserPower() const;
  void setLaserPower(float milliwatts);
  // Colour at its own frame rate in the dark (see the property).
  bool getSteadyColorRate() const;
  void setSteadyColorRate(bool steady);

  // Stop every camera this module is driving. Called by the plugin before it is
  // unloaded: the drivers' threads run this module's code.
  static void stopAll();

protected:
  std::vector<PhDepthCameraInfo> listCameras() const override;
  std::unique_ptr<PhDepthCamera> openCamera(const PhDepthCameraConfig &config,
                                            const PhDepthCameraSensors &sensors,
                                            std::string &why) override;
  void applyLiveSettings(PhDepthCamera &camera) override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
