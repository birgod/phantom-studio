#include "resource/device/PhSerialImuResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhHostClock.hpp"
#include "device/sensor/PhSensors.hpp"
#include "reflection/PhReflection.hpp"
#include "serial/PhSerialPort.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <deque>
#include <format>
#include <mutex>
#include <string_view>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// A half line longer than this is not a sample: dropped, so a device that
// never sends a newline does not grow it without end.
constexpr size_t kLongestLine = 4096;
// Samples kept for the sensor's readers (a second at 500 Hz).
constexpr size_t kHistory = 512;
// How far back captureGyroBias() averages, and the least it takes.
constexpr int64_t kBiasWindowNs = 1'000'000'000;
constexpr int64_t kBiasLeastNs = 500'000'000;

std::string_view trimmed(std::string_view text) {
  const auto first = text.find_first_not_of(" \t\r");
  if (first == std::string_view::npos)
    return {};
  const auto last = text.find_last_not_of(" \t\r");
  return text.substr(first, last - first + 1);
}

// The numbers on a line, split at commas, semicolons, spaces and tabs. False
// when any field is not a number.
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
  return true;
}

// The body's axes as signed IMU axes: for each body axis, which IMU axis and
// its sign.
struct Axes {
  std::array<int, 3> from = {0, 1, 2};
  std::array<float, 3> sign = {1.0f, 1.0f, 1.0f};

  PhVector3f body(const PhVector3f &imu) const {
    return {sign[0] * imu[from[0]], sign[1] * imu[from[1]],
            sign[2] * imu[from[2]]};
  }
};

// "x y z", "-y x z": false unless it is a turn (each axis once, and not a
// mirror).
bool parseAxes(std::string_view text, Axes &out) {
  Axes axes;
  int count = 0;
  bool used[3] = {false, false, false};
  size_t at = 0;
  while (at < text.size()) {
    const size_t end = text.find_first_of(", \t", at);
    std::string_view word =
        text.substr(at, end == std::string_view::npos ? end : end - at);
    if (!word.empty()) {
      if (count == 3)
        return false;
      float sign = 1.0f;
      if (word.front() == '-' || word.front() == '+') {
        sign = word.front() == '-' ? -1.0f : 1.0f;
        word.remove_prefix(1);
      }
      if (word.size() != 1 || word[0] < 'x' || word[0] > 'z')
        return false;
      const int axis = word[0] - 'x';
      if (used[axis])
        return false;
      used[axis] = true;
      axes.from[count] = axis;
      axes.sign[count] = sign;
      ++count;
    }
    if (end == std::string_view::npos)
      break;
    at = end + 1;
  }
  if (count != 3)
    return false;
  // The determinant of a signed permutation: the signs' product times the
  // permutation's parity.
  int inversions = 0;
  for (int i = 0; i < 3; ++i)
    for (int j = i + 1; j < 3; ++j)
      inversions += axes.from[i] > axes.from[j] ? 1 : 0;
  const float det = axes.sign[0] * axes.sign[1] * axes.sign[2] *
                    (inversions % 2 ? -1.0f : 1.0f);
  if (det < 0.0f)
    return false;
  out = axes;
  return true;
}

bool parseBias(std::string_view text, PhVector3f &out) {
  std::vector<double> numbers;
  if (!parseNumbers(trimmed(text), numbers))
    return false;
  if (numbers.empty()) {
    out = PhVector3f::Zero();
    return true;
  }
  if (numbers.size() != 3)
    return false;
  out =
      PhVector3f(static_cast<float>(numbers[0]), static_cast<float>(numbers[1]),
                 static_cast<float>(numbers[2]));
  return true;
}

class PortLink final : public PhSerialImuResource::Link {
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

struct PhSerialImuResource::Impl {
  PhSerialImuResource *owner = nullptr;
  std::shared_ptr<PhImuSensor> sensor =
      std::make_shared<PhImuSensor>("Imu", kHistory);

  mutable std::mutex mutex;
  std::string port;
  int baud = 115200;
  std::string axesText = "x y z";
  Axes axes;
  std::string biasText = "0, 0, 0";
  PhVector3f bias = PhVector3f::Zero();
  // The body's gyro before the bias, for captureGyroBias().
  std::deque<std::pair<int64_t, PhVector3f>> recent;

  // The driver is outside the class, where status() is out of reach.
  PhStatus &statusReporter() const { return owner->statusReporter(); }

  void publish(const std::vector<double> &numbers, uint64_t sequence,
               int64_t deviceTimeNs) {
    const size_t first = numbers.size() == 7 ? 1 : 0;
    const PhVector3f gyro(static_cast<float>(numbers[first]),
                          static_cast<float>(numbers[first + 1]),
                          static_cast<float>(numbers[first + 2]));
    const PhVector3f accel(static_cast<float>(numbers[first + 3]),
                           static_cast<float>(numbers[first + 4]),
                           static_cast<float>(numbers[first + 5]));
    const int64_t now = PhHostClock::now();
    PhImuFrame frame;
    {
      std::lock_guard<std::mutex> lock(mutex);
      const PhVector3f bodyGyro = axes.body(gyro);
      recent.emplace_back(now, bodyGyro);
      while (!recent.empty() && recent.front().first < now - kBiasWindowNs)
        recent.pop_front();
      frame.gyro = bodyGyro - bias;
      frame.accel = axes.body(accel);
    }
    frame.hasGyro = frame.hasAccel = true;
    frame.stamp.sequence = sequence;
    frame.stamp.deviceTimeNs = deviceTimeNs;
    frame.stamp.hostTimeNs = now;
    sensor->publish(std::move(frame));
  }
};

namespace {

class ImuDriver final : public PhDeviceResource::Driver {
public:
  using Impl = PhSerialImuResource::Impl;

  ImuDriver(Impl &impl, std::unique_ptr<PhSerialImuResource::Link> link,
            std::string where)
      : _impl(impl), _link(std::move(link)), _where(std::move(where)) {}

  bool pump(std::chrono::milliseconds budget) override {
    std::string chunk;
    const long got =
        _link->readFor(chunk, std::min(budget, std::chrono::milliseconds(20)));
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
      if (_lines++ > 0 && parseNumbers(line, _numbers) &&
          (_numbers.size() == 6 || _numbers.size() == 7)) {
        _impl.publish(_numbers, ++_sequence, deviceTime());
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
  // The board's microseconds as nanoseconds, counted on across the wrap of
  // its 32-bit counter; 0 for a line without them.
  int64_t deviceTime() {
    if (_numbers.size() != 7 || _numbers[0] < 0.0)
      return 0;
    const auto raw = static_cast<uint64_t>(_numbers[0]);
    if (_hasRaw && raw < _lastRaw && _lastRaw - raw > (1ull << 31))
      _wraps += 1ull << 32;
    _hasRaw = true;
    _lastRaw = raw;
    return static_cast<int64_t>((_wraps + raw) * 1000ull);
  }

  Impl &_impl;
  std::unique_ptr<PhSerialImuResource::Link> _link;
  std::string _where;
  std::string _pending;
  std::vector<double> _numbers;
  size_t _lines = 0;
  uint64_t _sequence = 0;
  bool _hasRaw = false;
  uint64_t _lastRaw = 0;
  uint64_t _wraps = 0;
  bool _reading = false;
  Clock::time_point _heard = Clock::now();
};

} // namespace

PhSerialImuResource::PhSerialImuResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->sensor});
}

PhSerialImuResource::~PhSerialImuResource() { stopDriver(); }

std::unique_ptr<PhSerialImuResource::Link>
PhSerialImuResource::openLink(const std::string &port, int baud) {
  auto link = std::make_unique<PortLink>();
  return link->open(port, baud) ? std::move(link) : nullptr;
}

std::unique_ptr<PhDeviceResource::Driver>
PhSerialImuResource::openDriver(std::string &why) {
  std::string where;
  int bps;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    where = _impl->port;
    bps = _impl->baud;
  }
  if (where.empty()) {
    statusReporter().info("Choose the port the IMU's board is on.");
    return nullptr;
  }
  auto link = openLink(where, bps);
  if (!link) {
    why = std::format("{} will not open (unplugged, or in use)", where);
    return nullptr;
  }
  statusReporter().info(std::format("{} is open; waiting for samples.", where));
  return std::make_unique<ImuDriver>(*_impl, std::move(link), where);
}

std::string PhSerialImuResource::port() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->port;
}

void PhSerialImuResource::setPort(const std::string &port) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->port == port)
      return;
    _impl->port = port;
  }
  restartDriver();
  notifyPropertyChanged("port");
}

int PhSerialImuResource::baud() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->baud;
}

void PhSerialImuResource::setBaud(int baud) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->baud == baud || baud <= 0)
      return;
    _impl->baud = baud;
  }
  restartDriver();
  notifyPropertyChanged("baud");
}

std::string PhSerialImuResource::axes() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->axesText;
}

void PhSerialImuResource::setAxes(const std::string &axes) {
  Axes parsed;
  if (!parseAxes(axes, parsed))
    return;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->axesText == axes)
      return;
    _impl->axesText = axes;
    _impl->axes = parsed;
    _impl->recent.clear(); // in the old axes
  }
  notifyPropertyChanged("axes");
}

std::string PhSerialImuResource::gyroBias() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->biasText;
}

void PhSerialImuResource::setGyroBias(const std::string &bias) {
  PhVector3f parsed;
  if (!parseBias(bias, parsed))
    return;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->biasText == bias)
      return;
    _impl->biasText = bias;
    _impl->bias = parsed;
  }
  notifyPropertyChanged("gyroBias");
}

bool PhSerialImuResource::captureGyroBias() {
  PhVector3f mean = PhVector3f::Zero();
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    const auto &recent = _impl->recent;
    if (recent.empty() ||
        recent.back().first - recent.front().first < kBiasLeastNs)
      return false;
    for (const auto &[time, gyro] : recent)
      mean += gyro;
    mean /= static_cast<float>(recent.size());
  }
  setGyroBias(
      std::format("{:.6f}, {:.6f}, {:.6f}", mean.x(), mean.y(), mean.z()));
  return true;
}

PH_REGISTRATION {
  PhType<PhSerialImuResource>("SerialImuResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "rotate-clockwise")
      .type_meta(PhMeta::Label, "Serial IMU")
      .type_meta(PhMeta::Description,
                 "An IMU on a microcontroller printing a sample a line over "
                 "serial (gyro rad/s, accel m/s^2, the board's microseconds "
                 "first if it likes), in the body's axes with the gyro's bias "
                 "taken off.")
      .method("captureGyroBias", &PhSerialImuResource::captureGyroBias)
      .meta(PhMeta::Description,
            "Take the mean gyro of the last second as the bias: hold the body "
            "still first.")
      .property("port", &PhSerialImuResource::port,
                &PhSerialImuResource::setPort)
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::Description,
            "The serial port the board prints on: COM3, /dev/ttyACM0.")
      .property("baud", &PhSerialImuResource::baud,
                &PhSerialImuResource::setBaud)
      .meta(PhMeta::Min, 300)
      .meta(PhMeta::Description,
            "The line's speed, as the firmware sets it. A USB microcontroller "
            "ignores it.")
      .property("axes", &PhSerialImuResource::axes,
                &PhSerialImuResource::setAxes)
      .meta(PhMeta::Description,
            "The body's x, y and z as the IMU's signed axes: \"x y z\" when "
            "they agree, \"-y x z\" when the body's x is the IMU's -y. Only a "
            "turn is taken, not a mirror.")
      .property("gyroBias", &PhSerialImuResource::gyroBias,
                &PhSerialImuResource::setGyroBias)
      .meta(PhMeta::Description,
            "The gyro at rest in the body's axes, \"bx, by, bz\" rad/s, taken "
            "off every sample; captureGyroBias measures it.");
}
