#pragma once

#include <PhDepthCameraResource.hpp>
#include <cstdint>
#include <memory>
#include <string>

// Where the frames come from. Stored in assets by name.
enum class PhAzureKinectInput : uint8_t {
  Camera,    // a camera on USB
  Recording, // an .mkv recorded from one (k4arecorder, the Azure Kinect Viewer)
};

// A camera's part in a rig wired through its sync jacks. Stored in assets by
// name.
enum class PhAzureKinectSync : uint8_t {
  Standalone,
  Master,      // sends the signal out of its sync-out jack
  Subordinate, // takes it from its sync-in jack, and waits for it
};

// The mains frequency, which the colour camera's auto exposure keeps in step
// with so lights do not flicker in the picture. Stored in assets by name.
enum class PhAzureKinectPowerline : uint8_t {
  Hz50,
  Hz60,
};

// An Azure Kinect DK as a project asset (New Asset > Device > Azure Kinect
// Device). What every depth camera has is the engine's; here is the Sensor SDK,
// and what only these have: the sync jacks, the colour camera's exposure, and
// playing back a recording.
//
// It is a time-of-flight camera, so it has one infrared imager and publishes
// "Infrared 1" only, from the same imager as depth. Colour and depth share one
// frame rate, the lower of the two modes when they differ. The SDK's depth
// engine runs on the GPU and needs OpenGL 4.4 and a desktop session; on Linux
// that means X11 and a DISPLAY, and the udev rules in the bundle's resources/
// so a user other than root can open the camera.
//
// To follow a body, give a Body Tracker this asset with registerColor on. The
// SDK's own Body Tracking SDK is not used: it is a separate 1.8 GB download
// with its own ONNX Runtime.
class PhAzureKinectDeviceResource : public PhDepthCameraResource {
public:
  PhAzureKinectDeviceResource();
  ~PhAzureKinectDeviceResource() override;

  PhAzureKinectInput getInput() const;
  void setInput(PhAzureKinectInput input);

  // Recording. The .mkv, and whether it plays again from the start when it
  // ends.
  std::string getRecordingPath() const;
  void setRecordingPath(const std::string &path);
  bool getRecordingRepeat() const;
  void setRecordingRepeat(bool repeat);

  PhAzureKinectSync getSyncMode() const;
  void setSyncMode(PhAzureKinectSync mode);
  // How long after the master this camera captures, in microseconds. Several
  // cameras in one room are kept from seeing each other's lasers by at least
  // 160 apart.
  int getSubordinateDelay() const;
  void setSubordinateDelay(int microseconds);
  // The white light on the front while it streams.
  bool getStreamingLight() const;
  void setStreamingLight(bool on);

  bool getAutoExposure() const;
  void setAutoExposure(bool automatic);
  // In microseconds, when not automatic. A rig keeps its colour cameras in step
  // only with this fixed and the same on each.
  int getExposureTime() const;
  void setExposureTime(int microseconds);
  PhAzureKinectPowerline getPowerline() const;
  void setPowerline(PhAzureKinectPowerline frequency);

  // Stop every camera this module is driving and let the SDK's log go. Called
  // by the plugin before it is unloaded: the drivers' threads, and the log
  // callback, run code that is unmapped right after.
  static void stopAll();

protected:
  std::vector<PhDepthCameraInfo> listCameras() const override;
  std::unique_ptr<PhDepthCamera> openCamera(const PhDepthCameraConfig &config,
                                            const PhDepthCameraSensors &sensors,
                                            std::string &why) override;
  void applyLiveSettings(PhDepthCamera &camera) override;
  bool repeatsWhenEnded() const override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
