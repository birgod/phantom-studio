#include "resource/device/PhSerialValuesResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "device/sensor/PhValues.hpp"
#include "reflection/PhReflection.hpp"
#include "serial/PhSerialPort.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <mutex>
#include <string_view>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// A half line longer than this is not a sample: dropped, so a device that
// never sends a newline does not grow it without end.
constexpr size_t kLongestLine = 4096;

std::string_view trimmed(std::string_view text) {
  const auto first = text.find_first_not_of(" \t\r");
  if (first == std::string_view::npos)
    return {};
  const auto last = text.find_last_not_of(" \t\r");
  return text.substr(first, last - first + 1);
}

// The numbers on a line, split at commas, semicolons, spaces and tabs. False
// when any field is not a number, or there is none.
bool parseNumbers(std::string_view line, std::vector<double> &out) {
  out.clear();
  size_t at = 0;
  while (at < line.size()) {
    const size_t end = line.find_first_of(",; \t\r", at);
    const std::string_view field =
        line.substr(at, end == std::string_view::npos ? end : end - at);
    if (!field.empty()) {
      double value = 0.0;
      const char *last = field.data() + field.size();
      const auto [ptr, ec] = std::from_chars(field.data(), last, value);
      if (ec != std::errc() || ptr != last)
        return false;
      out.push_back(value);
    }
    if (end == std::string_view::npos)
      break;
    at = end + 1;
  }
  return !out.empty();
}

std::vector<std::string> splitList(const std::string &text) {
  std::vector<std::string> out;
  size_t at = 0;
  while (at <= text.size()) {
    const size_t end = std::min(text.find(',', at), text.size());
    out.emplace_back(trimmed(std::string_view(text).substr(at, end - at)));
    at = end + 1;
  }
  return out;
}

// A per-value setting: the list's entry, or `fallback` where it has none or
// it is not a number.
double entry(const std::vector<std::string> &list, size_t i, double fallback) {
  if (i >= list.size() || list[i].empty())
    return fallback;
  std::vector<double> number;
  return parseNumbers(list[i], number) && number.size() == 1 ? number[0]
                                                             : fallback;
}

class PortLink final : public PhSerialValuesResource::Link {
public:
  bool open(const std::string &port, int baud) {
    PhSerialConfig config;
    config.baud = baud;
    return _port.open(port, config);
  }
  long readFor(std::string &out, std::chrono::milliseconds timeout) override {
    return _port.readFor(out, timeout);
  }

private:
  PhSerialPort _port;
};

} // namespace

struct PhSerialValuesResource::Impl {
  PhSerialValuesResource *owner = nullptr;
  std::shared_ptr<PhValuesSensor> sensor =
      std::make_shared<PhValuesSensor>("Values", 256);

  mutable std::mutex mutex;
  std::string port;
  int baud = 115200;
  std::string names;
  std::string scales;
  std::string zeros;
  std::vector<double> latest; // the last line's numbers, as printed

  // The driver is outside the class, where status() is out of reach.
  PhStatus &statusReporter() const { return owner->statusReporter(); }

  std::string get(std::string Impl::*field) const {
    std::lock_guard<std::mutex> lock(mutex);
    return this->*field;
  }
  // False when it already was.
  bool set(std::string Impl::*field, const std::string &value) {
    std::lock_guard<std::mutex> lock(mutex);
    if (this->*field == value)
      return false;
    this->*field = value;
    return true;
  }

  void publish(const std::vector<double> &numbers) {
    PhValuesFrame frame;
    {
      std::lock_guard<std::mutex> lock(mutex);
      latest = numbers;
      const auto nameList = splitList(names);
      const auto scaleList = splitList(scales);
      const auto zeroList = splitList(zeros);
      for (size_t i = 0; i < numbers.size(); ++i) {
        frame.names.push_back(i < nameList.size() && !nameList[i].empty()
                                  ? nameList[i]
                                  : std::format("value{}", i));
        frame.values.push_back((numbers[i] - entry(zeroList, i, 0.0)) *
                               entry(scaleList, i, 1.0));
      }
    }
    sensor->publish(std::move(frame));
  }
};

namespace {

class ValuesDriver final : public PhDeviceResource::Driver {
public:
  using Impl = PhSerialValuesResource::Impl;

  ValuesDriver(Impl &impl, std::unique_ptr<PhSerialValuesResource::Link> link,
               std::string where)
      : _impl(impl), _link(std::move(link)), _where(std::move(where)) {}

  bool pump(std::chrono::milliseconds budget) override {
    std::string chunk;
    const long got =
        _link->readFor(chunk, std::min(budget, std::chrono::milliseconds(50)));
    if (got < 0) {
      _impl.statusReporter().error(std::format("{} closed", _where));
      return false;
    }
    _pending += chunk;
    size_t newline;
    while ((newline = _pending.find('\n')) != std::string::npos) {
      const std::string_view line =
          trimmed(std::string_view(_pending).substr(0, newline));
      // The first line after opening may be the tail of one sent before.
      if (_lines++ > 0 && parseNumbers(line, _numbers)) {
        _impl.publish(_numbers);
        _heard = Clock::now();
        if (!_reading) {
          _reading = true;
          _impl.statusReporter().ok(std::format("Reading {}", _where));
        }
      }
      _pending.erase(0, newline + 1);
    }
    if (_pending.size() > kLongestLine)
      _pending.clear();
    return true;
  }

  Clock::time_point lastHeard() const override { return _heard; }
  std::string describe() const override { return _where; }

private:
  Impl &_impl;
  std::unique_ptr<PhSerialValuesResource::Link> _link;
  std::string _where;
  std::string _pending;
  std::vector<double> _numbers;
  size_t _lines = 0;
  bool _reading = false;
  Clock::time_point _heard = Clock::now();
};

} // namespace

PhSerialValuesResource::PhSerialValuesResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->sensor});
}

PhSerialValuesResource::~PhSerialValuesResource() { stopDriver(); }

std::unique_ptr<PhSerialValuesResource::Link>
PhSerialValuesResource::openLink(const std::string &port, int baud) {
  auto link = std::make_unique<PortLink>();
  return link->open(port, baud) ? std::move(link) : nullptr;
}

std::unique_ptr<PhDeviceResource::Driver>
PhSerialValuesResource::openDriver(std::string &why) {
  std::string where;
  int bps;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    where = _impl->port;
    bps = _impl->baud;
  }
  if (where.empty()) {
    statusReporter().info("Choose the port the device is on.");
    return nullptr;
  }
  auto link = openLink(where, bps);
  if (!link) {
    why = std::format("{} will not open (unplugged, or in use)", where);
    return nullptr;
  }
  statusReporter().info(
      std::format("{} is open; waiting for a line of numbers.", where));
  return std::make_unique<ValuesDriver>(*_impl, std::move(link), where);
}

std::string PhSerialValuesResource::port() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->port;
}

void PhSerialValuesResource::setPort(const std::string &port) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->port == port)
      return;
    _impl->port = port;
  }
  restartDriver();
  notifyPropertyChanged("port");
}

int PhSerialValuesResource::baud() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->baud;
}

void PhSerialValuesResource::setBaud(int baud) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->baud == baud || baud <= 0)
      return;
    _impl->baud = baud;
  }
  restartDriver();
  notifyPropertyChanged("baud");
}

std::string PhSerialValuesResource::names() const {
  return _impl->get(&Impl::names);
}
void PhSerialValuesResource::setNames(const std::string &names) {
  if (_impl->set(&Impl::names, names))
    notifyPropertyChanged("names");
}

std::string PhSerialValuesResource::scales() const {
  return _impl->get(&Impl::scales);
}
void PhSerialValuesResource::setScales(const std::string &scales) {
  if (_impl->set(&Impl::scales, scales))
    notifyPropertyChanged("scales");
}

std::string PhSerialValuesResource::zeros() const {
  return _impl->get(&Impl::zeros);
}
void PhSerialValuesResource::setZeros(const std::string &zeros) {
  if (_impl->set(&Impl::zeros, zeros))
    notifyPropertyChanged("zeros");
}

bool PhSerialValuesResource::tare() {
  std::string zeros;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->latest.empty())
      return false;
    for (size_t i = 0; i < _impl->latest.size(); ++i)
      zeros += std::format("{}{}", i ? ", " : "", _impl->latest[i]);
  }
  setZeros(zeros);
  return true;
}

PH_REGISTRATION {
  PhType<PhSerialValuesResource>("SerialValuesResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "gauge")
      .type_meta(PhMeta::Label, "Serial Values")
      .method("tare", &PhSerialValuesResource::tare)
      .meta(PhMeta::Description,
            "Take the latest numbers as the zeros: a load cell with nothing "
            "on it reads 0 from now on.")
      .property("port", &PhSerialValuesResource::port,
                &PhSerialValuesResource::setPort)
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::Description,
            "The serial port the device prints on: COM3, /dev/ttyACM0.")
      .property("baud", &PhSerialValuesResource::baud,
                &PhSerialValuesResource::setBaud)
      .meta(PhMeta::Min, 300)
      .meta(PhMeta::Description,
            "The line's speed, as the firmware sets it. A USB microcontroller "
            "ignores it.")
      .property("names", &PhSerialValuesResource::names,
                &PhSerialValuesResource::setNames)
      .meta(PhMeta::Description,
            "A name for each number on a line, comma separated, in order "
            "(force_n, raw). One without a name is value<i>.")
      .property("scales", &PhSerialValuesResource::scales,
                &PhSerialValuesResource::setScales)
      .meta(PhMeta::Description,
            "What each number is multiplied by after its zero is taken off, "
            "comma separated (a load cell's newtons per count). Missing: 1.")
      .property("zeros", &PhSerialValuesResource::zeros,
                &PhSerialValuesResource::setZeros)
      .meta(PhMeta::Description,
            "What each number reads at zero, in its printed units, comma "
            "separated; tare sets them. Missing: 0.");
}
