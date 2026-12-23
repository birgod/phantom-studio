#pragma once

#include <resource/device/PhPinHeaderResource.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <string>

// A microcontroller that runs Firmata, on a serial port, as a pin header: an
// Arduino's digital pins, analog inputs, PWM, servos and I2C, used by the same
// nodes and actuators as a Raspberry Pi's header. The board says itself which
// pins it has.
class PhFirmataBoardResource : public PhPinHeaderResource {
public:
  // The line to it, read by one thread and written by another.
  class Port {
  public:
    virtual ~Port() = default;
    // False when it is gone.
    virtual bool write(const std::string &bytes) = 0;
    // Waits for some at most this long; none is no failure.
    virtual bool read(std::string &bytes, std::chrono::milliseconds most) = 0;
  };
  using Opener =
      std::function<std::unique_ptr<Port>(const std::string &path, int baud)>;

private:
  struct Impl;
  class BoardDriver;
  std::unique_ptr<Impl> _impl;

public:
  PhFirmataBoardResource();
  ~PhFirmataBoardResource() override;

  // COM3, /dev/ttyACM0.
  std::string port() const;
  void setPort(const std::string &port);
  int baud() const;
  void setBaud(int baud);
  // Between two measurements of the analog inputs, in milliseconds.
  int sampleInterval() const;
  void setSampleInterval(int milliseconds);

  // For a test, in place of a serial port. Before it is used.
  void setOpener(Opener opener);

protected:
  std::vector<PhPinInfo> pinMap() const override;
  std::unique_ptr<PhGpioLine> openGpio(int pin,
                                       const PhGpioConfig &config) override;
  std::unique_ptr<PhPwmChannel> openPwm(int pin,
                                        const PhPwmConfig &config) override;
  std::unique_ptr<PhAnalogInput> openAnalog(int pin) override;
  std::unique_ptr<PhI2cBus> openI2c(const PhI2cConfig &config) override;

  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds silenceTimeout() const override {
    return std::chrono::seconds(8);
  }
  void onEnable() override;
  void onDisable() override;

private:
  void refused(const std::string &why) const;
};
