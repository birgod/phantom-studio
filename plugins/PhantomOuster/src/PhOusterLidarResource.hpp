#pragma once

#include <PhDeviceResource.hpp>
#include <cstdint>
#include <memory>
#include <string>

// Where the packets come from. Stored in assets by name.
enum class PhOusterInput : uint8_t {
  Network, // the sensor itself, over UDP
  Capture, // a packet capture (.pcap) recorded from one, with its metadata
};

// Which of a return's measurements a point's intensity carries. Stored by name.
enum class PhOusterIntensity : uint8_t {
  Reflectivity, // calibrated, independent of range (0-255)
  Signal,       // photons in the return
  NearInfrared, // ambient light, as an infrared camera would see it
};

// An Ouster LiDAR as a project asset (New Asset > Device > Ouster Lidar). Its
// settings are this sensor's, as properties; what it measures goes out through
// the engine's sensor interfaces, so the Point Cloud Sensor node, the 3D Sensor
// component and everything else that reads a sensor work with it unchanged.
//
// Sensors:
//   "Points"  one revolution, in the sensor's frame -- x forward, y left, z up
//             -- each point carrying the measurement `intensity` names
//   "IMU"     acceleration and angular velocity, in the same frame
//
// A sensor has a web API: given its hostname, this one asks it for its
// calibration (the metadata) and, unless told not to, sets it to send here in
// the mode asked for. Given a metadata file instead, it only listens. A capture
// needs the metadata too; Ouster's tools save it beside the .pcap.
class PhOusterLidarResource : public PhDeviceResource {
public:
  // The driver and its settings. Public so the module's registry of running
  // drivers (stopAll) can hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhOusterLidarResource();
  ~PhOusterLidarResource() override;

  PhOusterInput getInput() const;
  void setInput(PhOusterInput input);

  // Network. The sensor's hostname or address (os-122201000123.local).
  const std::string &getHostname() const;
  void setHostname(const std::string &hostname);
  // Set the sensor to send to this computer, on these ports, in `lidarMode`.
  // Off: listen only, for a sensor already configured (or shared with another
  // program).
  bool getConfigureSensor() const;
  void setConfigureSensor(bool configure);
  // Columns per revolution x revolutions per second ("1024x10"); empty keeps
  // what the sensor is set to.
  const std::string &getLidarMode() const;
  void setLidarMode(const std::string &mode);
  // The modes, "mode\tlabel" per line, keep-as-is first (options_method).
  std::string lidarModeChoices() const;
  int getLidarPort() const;
  void setLidarPort(int port);
  int getImuPort() const;
  void setImuPort(int port);

  // The sensor's calibration, as a JSON file. For a capture, empty finds the
  // one beside it; for the network, given, the sensor is not contacted at all.
  const std::string &getMetadataPath() const;
  void setMetadataPath(const std::string &path);

  // Capture. The file, whether it plays again from the start when it ends, and
  // how fast (1 is as recorded).
  const std::string &getCapturePath() const;
  void setCapturePath(const std::string &path);
  bool getCaptureRepeat() const;
  void setCaptureRepeat(bool repeat);
  float getCaptureRate() const;
  void setCaptureRate(float rate);

  // Whether there is an "IMU" sensor.
  bool getImu() const;
  void setImu(bool enabled);

  // Returns closer or further than these are dropped, in metres. 0: no bound.
  // Apply from the next revolution, without reconnecting -- as does intensity.
  float getMinDistance() const;
  void setMinDistance(float metres);
  float getMaxDistance() const;
  void setMaxDistance(float metres);
  PhOusterIntensity getIntensity() const;
  void setIntensity(PhOusterIntensity intensity);

  // What the sensor says it is, once its metadata is in. Empty until then.
  std::string getSerialNumber() const;
  std::string getProductLine() const;
  std::string getFirmware() const;

  // Stop every sensor this module is driving. Called by the plugin before it
  // is unloaded: the drivers' threads run this module's code.
  static void stopAll();

protected:
  void onEnable() override;
  void onDisable() override;

private:
  void declareSensors();
  void configured(const char *property, bool redeclare);
};
