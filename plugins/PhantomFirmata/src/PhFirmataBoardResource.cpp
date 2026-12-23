#include "PhFirmataBoardResource.hpp"

#include <core/PhLog.hpp>
#include <device/pin/PhPinHandles.hpp>
#include <os/PhThread.hpp>
#include <reflection/PhReflection.hpp>
#include <serial/PhSerialPort.hpp>
#include "PhFirmataBoard.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <format>
#include <mutex>
#include <thread>
#include <utility>

namespace {

using Clock = std::chrono::steady_clock;
using Use = PhFirmataBoard::Use;
using Want = PhFirmataBoard::Want;

class SerialPort final : public PhFirmataBoardResource::Port {
public:
  bool open(const std::string &path, int baud) {
    PhSerialConfig config;
    config.baud = baud;
    config.raiseDtr = true;
    return _port.open(path, config);
  }
  bool write(const std::string &bytes) override {
    return _port.write(bytes) == static_cast<long>(bytes.size());
  }
  bool read(std::string &bytes, std::chrono::milliseconds most) override {
    bytes.clear();
    const long size = _port.readFor(bytes, most);
    if (size <= 0)
      bytes.clear();
    return size >= 0;
  }

private:
  PhSerialPort _port;
};

class Line final : public PhGpioLine {
public:
  Line(std::shared_ptr<PhFirmataBoard> board, int pin)
      : _board(std::move(board)), _pin(pin) {}
  ~Line() override { _board->release(_pin); }
  bool write(bool level) override { return _board->setLevel(_pin, level); }
  bool read(bool &level) override { return _board->level(_pin, level); }

private:
  std::shared_ptr<PhFirmataBoard> _board;
  int _pin;
};

class Channel final : public PhPwmChannel {
public:
  Channel(std::shared_ptr<PhFirmataBoard> board, int pin)
      : _board(std::move(board)), _pin(pin) {}
  ~Channel() override { _board->release(_pin); }
  bool setDuty(float duty) override { return _board->setDuty(_pin, duty); }
  bool setFrequency(int frequencyHz) override {
    return _board->setFrequency(_pin, frequencyHz);
  }
  bool enable(bool on) override { return on || _board->setDuty(_pin, 0.0f); }

private:
  std::shared_ptr<PhFirmataBoard> _board;
  int _pin;
};

class AnalogInput final : public PhAnalogInput {
public:
  AnalogInput(std::shared_ptr<PhFirmataBoard> board, int pin)
      : _board(std::move(board)), _pin(pin) {}
  ~AnalogInput() override { _board->release(_pin); }
  bool read(float &level) override { return _board->voltage(_pin, level); }

private:
  std::shared_ptr<PhFirmataBoard> _board;
  int _pin;
};

class Bus final : public PhI2cBus {
public:
  explicit Bus(std::shared_ptr<PhFirmataBoard> board)
      : _board(std::move(board)) {}
  ~Bus() override { _board->releaseI2c(); }
  bool transfer(int address, const std::string &tx, std::string &rx,
                size_t readLength) override {
    return _board->transfer(address, tx, rx, readLength);
  }

private:
  std::shared_ptr<PhFirmataBoard> _board;
};

} // namespace

struct PhFirmataBoardResource::Impl {
  mutable std::mutex mutex;
  std::string port;
  int baud = 57600;
  int sampleInterval = 20;
  Opener opener;

  const std::shared_ptr<PhFirmataBoard> board =
      std::make_shared<PhFirmataBoard>();
};

// Reads on the device's thread, and writes on one of its own: what sets a pin
// (a graph, a servo's command) never waits for the line.
class PhFirmataBoardResource::BoardDriver final : public Driver {
public:
  BoardDriver(std::shared_ptr<PhFirmataBoard> board, std::unique_ptr<Port> port,
              std::string path, int baud, PhStatus &status)
      : _board(std::move(board)), _port(std::move(port)),
        _path(std::move(path)), _baud(baud), _status(status) {
    _board->begin(Clock::now());
    _writer = std::jthread([this](std::stop_token stop) { write(stop); });
  }

  ~BoardDriver() override {
    _writer.request_stop();
    _writer.join();
    const std::string last = _board->end();
    if (!_broken && !last.empty())
      _port->write(last);
  }

  bool pump(std::chrono::milliseconds budget) override {
    if (_broken)
      return false;
    say();
    std::string bytes;
    if (!_port->read(bytes, budget)) {
      _broken = true;
      return false;
    }
    const auto now = Clock::now();
    _board->hear(bytes, now);
    _board->tick(now);
    return true;
  }

  Clock::time_point lastHeard() const override { return _board->heardAt(); }

  std::string describe() const override {
    return _board->isReady()
               ? std::format("{} on {}", _board->firmware(), _path)
               : std::format("the board on {}", _path);
  }

private:
  // Before a turn, so that it comes after what the device's thread says of the
  // last one.
  void say() {
    const std::string trouble = _board->trouble(Clock::now());
    if (trouble == _said)
      return;
    _said = trouble;
    if (trouble.empty())
      _status.ok(describe());
    else
      _status.warning(std::format("{}: {}.", describe(), trouble));
  }

  void write(std::stop_token stop) {
    PhThread::setCurrentThreadName("FirmataWriter");
    std::mutex mutex;
    std::condition_variable_any pause;
    while (!stop.stop_requested()) {
      if (!_board->waitToSend(stop, std::chrono::milliseconds(100)))
        continue;
      const std::string bytes = _board->take(Clock::now());
      if (bytes.empty())
        continue;
      if (!_port->write(bytes)) {
        _broken = true;
        return;
      }
      // As long as they take on the line, 10 bits each: what changes meanwhile
      // is said once, at its newest, rather than queued up behind them.
      std::unique_lock lock(mutex);
      pause.wait_for(lock, stop,
                     std::chrono::microseconds(static_cast<int64_t>(
                         bytes.size() * 10'000'000 / _baud)),
                     [] { return false; });
    }
  }

  std::shared_ptr<PhFirmataBoard> _board;
  std::unique_ptr<Port> _port;
  std::string _path;
  int _baud;
  PhStatus &_status;
  std::string _said;
  std::atomic<bool> _broken{false};
  std::jthread _writer;
};

PhFirmataBoardResource::PhFirmataBoardResource()
    : _impl(std::make_unique<Impl>()) {}

PhFirmataBoardResource::~PhFirmataBoardResource() {
  closePins();
  stopDriver();
}

std::string PhFirmataBoardResource::port() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->port;
}

void PhFirmataBoardResource::setPort(const std::string &port) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->port == port)
      return;
    _impl->port = port;
  }
  restartDriver();
  notifyPropertyChanged("port");
}

int PhFirmataBoardResource::baud() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->baud;
}

void PhFirmataBoardResource::setBaud(int baud) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->baud == baud || baud <= 0)
      return;
    _impl->baud = baud;
  }
  restartDriver();
  notifyPropertyChanged("baud");
}

int PhFirmataBoardResource::sampleInterval() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->sampleInterval;
}

void PhFirmataBoardResource::setSampleInterval(int milliseconds) {
  milliseconds = std::clamp(milliseconds, 1, 10000);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->sampleInterval == milliseconds)
      return;
    _impl->sampleInterval = milliseconds;
  }
  _impl->board->setSampleInterval(milliseconds);
  notifyPropertyChanged("sampleInterval");
}

void PhFirmataBoardResource::setOpener(Opener opener) {
  std::lock_guard lock(_impl->mutex);
  _impl->opener = std::move(opener);
}

void PhFirmataBoardResource::refused(const std::string &why) const {
  PH_LOG_WARN("{}: {}", name().empty() ? "Firmata Board" : name(), why);
}

std::vector<PhPinInfo> PhFirmataBoardResource::pinMap() const {
  return _impl->board->pinMap();
}

std::unique_ptr<PhGpioLine>
PhFirmataBoardResource::openGpio(int pin, const PhGpioConfig &config) {
  Want want;
  if (config.direction == PhPinDirection::Output) {
    if (config.drive != PhPinDrive::PushPull) {
      refused("Firmata drives an output both ways only");
      return nullptr;
    }
    want.use = Use::Output;
    want.level = config.initialLevel;
  } else {
    if (config.pull == PhPinPull::Down) {
      refused("Firmata has no pull-down: use a pull-up, or a resistor");
      return nullptr;
    }
    want.use = config.pull == PhPinPull::Up ? Use::Pullup : Use::Input;
  }
  std::string why;
  if (!_impl->board->claim(pin, want, why)) {
    refused(why);
    return nullptr;
  }
  return std::make_unique<Line>(_impl->board, pin);
}

std::unique_ptr<PhPwmChannel>
PhFirmataBoardResource::openPwm(int pin, const PhPwmConfig &config) {
  Want want;
  want.use = Use::Pwm;
  want.duty = config.duty;
  want.frequency = config.frequencyHz;
  std::string why;
  if (!_impl->board->claim(pin, want, why)) {
    refused(why);
    return nullptr;
  }
  return std::make_unique<Channel>(_impl->board, pin);
}

std::unique_ptr<PhAnalogInput> PhFirmataBoardResource::openAnalog(int pin) {
  Want want;
  want.use = Use::Analog;
  std::string why;
  if (!_impl->board->claim(pin, want, why)) {
    refused(why);
    return nullptr;
  }
  return std::make_unique<AnalogInput>(_impl->board, pin);
}

std::unique_ptr<PhI2cBus> PhFirmataBoardResource::openI2c(const PhI2cConfig &) {
  std::string why;
  if (!_impl->board->claimI2c(why)) {
    refused(why);
    return nullptr;
  }
  return std::make_unique<Bus>(_impl->board);
}

std::unique_ptr<PhDeviceResource::Driver>
PhFirmataBoardResource::openDriver(std::string &why) {
  std::string path;
  int baud;
  Opener opener;
  {
    std::lock_guard lock(_impl->mutex);
    path = _impl->port;
    baud = _impl->baud;
    opener = _impl->opener;
  }
  if (path.empty()) {
    statusReporter().info("Choose the port the board is on.");
    return nullptr;
  }
  std::unique_ptr<Port> port;
  if (opener) {
    port = opener(path, baud);
  } else if (auto serial = std::make_unique<SerialPort>();
             serial->open(path, baud)) {
    port = std::move(serial);
  }
  if (!port) {
    why = std::format("Cannot open serial port {}: it may not be there, or "
                      "another program or asset has it.",
                      path);
    return nullptr;
  }
  return std::make_unique<BoardDriver>(_impl->board, std::move(port), path,
                                       baud, statusReporter());
}

void PhFirmataBoardResource::onEnable() {
  PhPinHeaderResource::onEnable();
  setStreaming(false); // the driver says when it is
  PhSensorSourceResource::onEnable();
}

void PhFirmataBoardResource::onDisable() {
  PhPinHeaderResource::onDisable();
  PhSensorSourceResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhFirmataBoardResource>("FirmataBoardResource")
      .module("Firmata")
      .constructor<>()
      .base<PhPinHeaderResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "Firmata Board")
      .method("pinOptions", &PhFirmataBoardResource::pinOptions)
      .property("port", &PhFirmataBoardResource::port,
                &PhFirmataBoardResource::setPort)
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::Description,
            "The serial port of the board: COM3, /dev/ttyACM0. It has to run "
            "Firmata, such as StandardFirmata from the Arduino IDE's examples.")
      .property("baud", &PhFirmataBoardResource::baud,
                &PhFirmataBoardResource::setBaud)
      .meta(PhMeta::Min, 300)
      .meta(PhMeta::Description,
            "As the sketch sets it. 57600 in StandardFirmata.")
      .property("sampleInterval", &PhFirmataBoardResource::sampleInterval,
                &PhFirmataBoardResource::setSampleInterval)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 10000)
      .meta(PhMeta::Unit, "ms")
      .meta(PhMeta::Description,
            "Between two measurements of the analog inputs. A line of 57600 "
            "baud carries about 19 values in 10 ms.");
}
