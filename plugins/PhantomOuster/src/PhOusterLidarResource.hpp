#pragma once

#include <PhLidarResource.hpp>
#include <cstdint>
#include <memory>
#include <string>

// Which of a return's measurements a point's intensity carries. Stored by name.
enum class PhOusterIntensity : uint8_t {
  Reflectivity, // calibrated, independent of range (0-255)
  Signal,       // photons in the return
  NearInfrared, // ambient light, as an infrared camera would see it
};

// An Ouster LiDAR as a project asset (New Asset > Device > Ouster Lidar). What
// every scanner has is the engine's; here is the SDK, and what only these have.
// Each point carries the measurement `intensity` names.
//
// A sensor has a web API: given its hostname, this one asks it for its
// calibration (the metadata) and, unless told not to, sets it to send here in
// the mode asked for. Given a metadata file instead, it only listens. A capture
// needs the metadata too; Ouster's tools save it beside the .pcap.
class PhOusterLidarResource : public PhLidarResource {
public:
  PhOusterLidarResource();
  ~PhOusterLidarResource() override;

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

  // Whether there is an "IMU" sensor.
  bool getImu() const;
  void setImu(bool enabled);

  // What a point's intensity carries. Applies from the next revolution, without
  // reconnecting, as the distances do.
  PhOusterIntensity getIntensity() const;
  void setIntensity(PhOusterIntensity intensity);

  // What the sensor says it is, once its metadata is in. Empty until then.
  std::string getProductLine() const;
  std::string getFirmware() const;

  // Stop every sensor this module is driving. Called by the plugin before it
  // is unloaded: the drivers' threads run this module's code.
  static void stopAll();

protected:
  std::unique_ptr<PhLidar> openLidar(const PhLidarConfig &config,
                                     const PhLidarSensors &sensors,
                                     std::string &why) override;
  std::chrono::seconds
  retryInterval(const PhLidarConfig &config) const override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void configured(const char *property);
};
