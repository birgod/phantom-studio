#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <chrono>
#include <memory>
#include <string>

// A serial device that prints numbers, one sample a line ("84213" or
// "0.51, 12.1"), as a device: a "Values" sensor (PhValuesFrame), named and
// scaled by its settings and stamped as each line arrives, so a recorder logs
// it on the same clock as the robot's own sensors. A load cell's amplifier on
// a microcontroller, a power monitor, a thermometer.
//
// Each value is (number - zero) * scale; tare() takes the latest numbers as
// the zeros (a load cell with nothing on it). A line that is not all numbers
// (a greeting after reset, half a line on opening) is skipped.
class PH_API PhSerialValuesResource : public PhDeviceResource {
public:
  // Opaque (defined in the .cpp).
  struct Impl;

  // Where the lines come from: a serial port, or a test's text.
  class Link {
  public:
    virtual ~Link() = default;
    // As PhSerialPort::readFor: bytes read, 0 on timeout, -1 when gone.
    virtual long readFor(std::string &out,
                         std::chrono::milliseconds timeout) = 0;
  };

private:
  std::shared_ptr<Impl> _impl;

public:
  PhSerialValuesResource();
  ~PhSerialValuesResource() override;

  // COM3, /dev/ttyACM0.
  std::string getPort() const;
  void setPort(const std::string &port);

  int getBaud() const;
  void setBaud(int baud);

  // Comma separated, one per value in the line's order; a value with no name
  // is "value<i>".
  std::string getNames() const;
  void setNames(const std::string &names);

  // Comma separated, one per value; a missing one is 1.
  std::string getScales() const;
  void setScales(const std::string &scales);

  // Comma separated, one per value, in the line's own units; a missing one
  // is 0.
  std::string getZeros() const;
  void setZeros(const std::string &zeros);

  // The latest numbers become the zeros. False before the first line.
  bool tare();

protected:
  // Open the line to the device, on its thread; null when it cannot be opened
  // now. Virtual so a test can feed it text.
  virtual std::unique_ptr<Link> openLink(const std::string &port, int baud);

  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds silenceTimeout() const override {
    return std::chrono::seconds(2);
  }
};
