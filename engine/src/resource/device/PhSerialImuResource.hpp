#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <chrono>
#include <memory>
#include <string>

// An IMU on a microcontroller that prints its samples over serial, one a line,
// as a device with an "Imu" sensor (PhImuFrame): a robot's body IMU read by a
// small board beside it, the same on every computer that has a USB port.
//
//   gx gy gz ax ay az            rad/s, m/s^2
//   t_us gx gy gz ax ay az       the board's microseconds first
//
// separated by spaces, commas, semicolons or tabs. The board's microseconds,
// when there, become the samples' device time (counted on across its wrap at
// 2^32). A line that is not 6 or 7 numbers (a greeting after reset, half a line
// on opening) is skipped.
//
// The samples are turned into the body's axes (`axes`) and the gyro's bias is
// taken off (`gyroBias`, which captureGyroBias() measures while the body is
// still), so whoever reads the sensor gets the body's own rates.
class PH_API PhSerialImuResource : public PhDeviceResource {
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
  PhSerialImuResource();
  ~PhSerialImuResource() override;

  // COM3, /dev/ttyACM0.
  std::string getPort() const;
  void setPort(const std::string &port);

  int getBaud() const;
  void setBaud(int baud);

  // The body's x, y and z, each as a signed axis of the IMU: "x y z" when its
  // axes are the body's, "-y x z" when the body's x is the IMU's -y (and its
  // y the IMU's x). Anything else that is not a turn keeps the last good one.
  std::string getAxes() const;
  void setAxes(const std::string &axes);

  // The gyro's reading at rest in the body's axes, "bx, by, bz" rad/s, taken
  // off every sample.
  std::string getGyroBias() const;
  void setGyroBias(const std::string &bias);

  // The mean gyro of the last second becomes the bias (the body still). False
  // with less than half a second of samples.
  bool captureGyroBias();

protected:
  // Open the line to the device, on its thread; null when it cannot be opened
  // now. Virtual so a test can feed it text.
  virtual std::unique_ptr<Link> openLink(const std::string &port, int baud);

  std::unique_ptr<Driver> openDriver(std::string &why) override;
  // A body IMU that stops is noticed at once: the policy needs it every step.
  std::chrono::milliseconds silenceTimeout() const override {
    return std::chrono::milliseconds(200);
  }
};
