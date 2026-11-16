#pragma once

#include <resource/device/PhDeviceResource.hpp>

#include <cstdint>
#include <memory>
#include <string>

// How an RPLIDAR is connected. Stored in assets by name.
enum class PhRPLidarConnection : uint8_t {
  Serial, // USB (the adapter is a serial port) or a UART
  Udp,    // Ethernet models: the T1, an S2E
  Tcp,    // a serial-to-Ethernet bridge
};

// A Slamtec RPLIDAR as a device asset. It publishes one "Scan" sensor
// (LaserScan), which the Laser Scan Sensor node, the 3D Sensor component and
// the Object Tracker all read. A scan is one turn, from the scanner's 0 degrees
// (its datasheet's front) round, positive to its left: the scanner itself
// counts clockwise, which is turned around here.
//
// While anything uses the asset the scanner's motor turns and its laser is on;
// after that it is told to stop. A scanner that goes away, or stops sending
// scans, is tried again every second.
class PhRPLidarResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhRPLidarResource();
  ~PhRPLidarResource() override;

  PhRPLidarConnection getConnection() const;
  void setConnection(PhRPLidarConnection connection);
  // Not a setting: whether the connection is over a network, which is when the
  // address and port are shown.
  bool isNetworked() const;
  std::string getSerialPort() const;
  void setSerialPort(const std::string &port);
  // 0 tries the rates RPLIDARs use, from 115200 up, and keeps the one it
  // answers at.
  int getBaudRate() const;
  void setBaudRate(int baud);
  std::string getAddress() const;
  void setAddress(const std::string &address);
  int getNetworkPort() const;
  void setNetworkPort(int port);
  // The name of a scan mode the scanner offers ("Standard", "Sensitivity",
  // ...). Empty is its own choice, its typical mode.
  std::string getScanMode() const;
  void setScanMode(const std::string &mode);

  // What the scanner says it is, once it has been opened.
  std::string getProduct() const;
  std::string getSerialNumber() const;
  std::string getFirmware() const;
  // The scan modes it offers, as a dropdown's choices (options_method).
  std::string getScanModeList() const;
  // Turns a second, measured from the scans.
  float getFrequency() const;

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  // A turn comes twice a second at least; one silent for two is not streaming.
  std::chrono::milliseconds silenceTimeout() const override {
    return std::chrono::seconds(2);
  }
};
