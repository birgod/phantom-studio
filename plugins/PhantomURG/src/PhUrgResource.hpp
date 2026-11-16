#pragma once

#include <resource/device/PhDeviceResource.hpp>

#include <cstdint>
#include <memory>
#include <string>

// How a Hokuyo is connected. Stored in assets by name.
enum class PhUrgConnection : uint8_t { Serial, Ethernet };

// A Hokuyo 2D LiDAR as a device asset, over USB (a serial port) or Ethernet. It
// publishes one "Scan" sensor (LaserScan), which the Laser Scan Sensor node,
// the 3D Sensor component and the Object Tracker all read. Angle 0 is straight
// ahead of the scanner, positive to its left, seen from above with the cable at
// the back.
//
// While anything uses the asset the scanner is open and its laser on; after
// that it is told to stop. A scanner that goes away is tried again every
// second.
class PhUrgResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhUrgResource();
  ~PhUrgResource() override;

  PhUrgConnection getConnection() const;
  void setConnection(PhUrgConnection connection);
  // Empty is the first port that says it is a Hokuyo.
  std::string getSerialPort() const;
  void setSerialPort(const std::string &port);
  int getBaudRate() const;
  void setBaudRate(int baud);
  std::string getAddress() const;
  void setAddress(const std::string &address);
  int getNetworkPort() const;
  void setNetworkPort(int port);
  // Ask for how strong each return is as well, which not every model can give.
  bool getIntensity() const;
  void setIntensity(bool intensity);
  // Degrees of the scan to keep, both 0 for all it has.
  float getMinAngle() const;
  void setMinAngle(float degrees);
  float getMaxAngle() const;
  void setMaxAngle(float degrees);

  // What the scanner says it is, once it has been opened.
  std::string getProduct() const;
  std::string getSerialNumber() const;

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  // A scan comes every 25 ms; a scanner silent for a second is not streaming.
  std::chrono::milliseconds silenceTimeout() const override {
    return std::chrono::seconds(1);
  }
};
