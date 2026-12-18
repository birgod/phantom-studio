#include "PhPanasonicPtzResource.hpp"

#include <network/PhHttpClient.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;
constexpr int kCentre = 0x8000;
constexpr int kRingLow = 0x555;
constexpr int kRingHigh = 0xFFF;

int parseHex(const std::string &text, size_t at, size_t count, bool &ok) {
  if (at + count > text.size()) {
    ok = false;
    return 0;
  }
  int value = 0;
  for (size_t i = 0; i < count; ++i) {
    const char c = text[at + i];
    int digit;
    if (c >= '0' && c <= '9')
      digit = c - '0';
    else if (c >= 'A' && c <= 'F')
      digit = c - 'A' + 10;
    else if (c >= 'a' && c <= 'f')
      digit = c - 'a' + 10;
    else {
      ok = false;
      return 0;
    }
    value = value * 16 + digit;
  }
  return value;
}

float ringOf(int raw) {
  return std::clamp(static_cast<float>(raw - kRingLow) /
                        static_cast<float>(kRingHigh - kRingLow),
                    0.0f, 1.0f);
}

int rawOf(float ring) {
  return static_cast<int>(
      std::lround(kRingLow + static_cast<double>(std::clamp(ring, 0.0f, 1.0f)) *
                                 (kRingHigh - kRingLow)));
}

// A turn as one of the 49 speeds each way around 50.
int speedOf(double degreesPerSecond, double fastest) {
  if (degreesPerSecond == 0.0 || fastest <= 0.0)
    return 50;
  const int step = std::clamp(
      static_cast<int>(std::lround(std::abs(degreesPerSecond) / fastest * 49)),
      1, 49);
  return degreesPerSecond > 0.0 ? 50 + step : 50 - step;
}

} // namespace

namespace PhPanasonicPtz {

std::string path(const std::string &command) {
  // '#' starts a fragment in a URL: it goes as %23.
  return "/cgi-bin/aw_ptz?cmd=%23" + command + "&res=1";
}

std::string position(int value) {
  return std::format("{:04X}", std::clamp(value, 0, 0xFFFF));
}

std::string ring(int value) {
  return std::format("{:03X}", std::clamp(value, kRingLow, kRingHigh));
}

std::optional<std::string> answer(const std::string &body,
                                  const std::string &name) {
  // The answer sits in the body, sometimes quoted and with a line end.
  std::string text = body;
  std::erase_if(text, [](char c) {
    return c == '"' || c == '\r' || c == '\n' || c == ' ';
  });
  if (text.size() < name.size() || text.compare(0, name.size(), name) != 0)
    return std::nullopt;
  return text.substr(name.size());
}

} // namespace PhPanasonicPtz

struct PhPanasonicPtzResource::Settings {
  std::string host = "192.168.0.10";
  int port = 80;
  double unitsPerDegree = 65536.0 / 540.0;
  double fastestPan = 60.0;
  double fastestTilt = 60.0;
  int gapMs = 130;
};

namespace {

class PanasonicCamera : public PhPtzCamera {
  PhPanasonicPtzResource::Settings _settings;
  PhHttpClient _http;
  std::string _source;
  Clock::time_point _lastSent{};
  int _round = 0;
  double _pan = 0.0;
  double _tilt = 0.0;

  // One command and its answer, no sooner than the gap after the last.
  bool send(const std::string &command, std::string &body, std::string &error) {
    const auto due = _lastSent + std::chrono::milliseconds(_settings.gapMs);
    if (const auto now = Clock::now(); now < due)
      std::this_thread::sleep_until(due);
    const auto response = _http.get(PhPanasonicPtz::path(command));
    _lastSent = Clock::now();
    if (response.status == 0) {
      error = "no answer";
      return false;
    }
    if (!response.ok()) {
      error = std::format("HTTP {}", response.status);
      return false;
    }
    body = response.body;
    return true;
  }

  // A command whose answer is only its echo: an error answer is the head
  // refusing it (ER3: not now), not the link failing.
  bool tell(const std::string &command, std::string &error) {
    std::string body;
    return send(command, body, error);
  }

  int panUnits(double degrees) const {
    return kCentre +
           static_cast<int>(std::lround(degrees * _settings.unitsPerDegree));
  }
  int tiltUnits(double degrees) const {
    // Tilt grows downwards.
    return kCentre -
           static_cast<int>(std::lround(degrees * _settings.unitsPerDegree));
  }

public:
  PanasonicCamera(PhPanasonicPtzResource::Settings settings)
      : _settings(std::move(settings)),
        _http(std::format("http://{}:{}", _settings.host, _settings.port)) {
    _http.setConnectionTimeout(1);
    _http.setReadTimeout(1);
    _source = std::format("Panasonic PTZ at {}", _settings.host);
  }

  const std::string &source() const override { return _source; }

  bool apply(const PhPtzCommand &command, std::string &error) override {
    if (command.pan || command.tilt) {
      const double pan = command.pan.value_or(_pan);
      const double tilt = command.tilt.value_or(_tilt);
      if (!tell("APC" + PhPanasonicPtz::position(panUnits(pan)) +
                    PhPanasonicPtz::position(tiltUnits(tilt)),
                error))
        return false;
    }
    if (command.panSpeed || command.tiltSpeed) {
      const double sense = _settings.unitsPerDegree < 0.0 ? -1.0 : 1.0;
      const int pan =
          speedOf(sense * command.panSpeed.value_or(0.0), _settings.fastestPan);
      const int tilt = speedOf(sense * command.tiltSpeed.value_or(0.0),
                               _settings.fastestTilt);
      if (!tell(std::format("PTS{:02d}{:02d}", pan, tilt), error))
        return false;
    }
    if (command.zoom &&
        !tell("AXZ" + PhPanasonicPtz::ring(rawOf(*command.zoom)), error))
      return false;
    if (command.autoFocus &&
        !tell(std::format("D1{}", *command.autoFocus ? 1 : 0), error))
      return false;
    if (command.focus &&
        !tell("AXF" + PhPanasonicPtz::ring(rawOf(*command.focus)), error))
      return false;
    if (command.iris &&
        !tell("AXI" + PhPanasonicPtz::ring(rawOf(*command.iris)), error))
      return false;
    return true;
  }

  // One question a round: the head is to be asked no faster than the gap.
  // Where it points, then its lens, and now and then its focus mode.
  bool read(PhPtzReading &reading, std::string &error) override {
    const int round = _round++;
    std::string body;
    if (round % 10 == 9) {
      if (!send("D1", body, error))
        return false;
      if (auto data = PhPanasonicPtz::answer(body, "d1");
          data && !data->empty())
        reading.autoFocus = (*data)[0] == '1';
      return true;
    }
    if (round % 2 == 0) {
      if (!send("APC", body, error))
        return false;
      const auto data = PhPanasonicPtz::answer(body, "aPC");
      bool ok = data.has_value();
      const int pan = ok ? parseHex(*data, 0, 4, ok) : 0;
      const int tilt = ok ? parseHex(*data, 4, 4, ok) : 0;
      if (ok && _settings.unitsPerDegree != 0.0) {
        reading.pan = _pan = (pan - kCentre) / _settings.unitsPerDegree;
        reading.tilt = _tilt = (kCentre - tilt) / _settings.unitsPerDegree;
      }
      return true;
    }
    if (!send("LPI", body, error))
      return false;
    if (const auto data = PhPanasonicPtz::answer(body, "lPI")) {
      // "---" while the camera stands by: nothing to say.
      bool ok = true;
      const int zoom = parseHex(*data, 0, 3, ok);
      const int focus = parseHex(*data, 3, 3, ok);
      const int iris = parseHex(*data, 6, 3, ok);
      if (ok) {
        reading.zoom = ringOf(zoom);
        reading.focus = ringOf(focus);
        reading.iris = ringOf(iris);
      }
    }
    return true;
  }

  // The gap is kept per command, so a round may start at once.
  std::chrono::milliseconds interval() const override {
    return std::chrono::milliseconds(0);
  }
};

} // namespace

struct PhPanasonicPtzResource::Impl {
  mutable std::mutex mutex;
  Settings settings;
};

PhPanasonicPtzResource::PhPanasonicPtzResource()
    : _impl(std::make_unique<Impl>()) {}

PhPanasonicPtzResource::~PhPanasonicPtzResource() { stopDriver(); }

std::unique_ptr<PhPtzCamera>
PhPanasonicPtzResource::openCamera(std::string &why) {
  Settings settings;
  {
    std::lock_guard lock(_impl->mutex);
    settings = _impl->settings;
  }
  if (settings.host.empty()) {
    why = "No camera: Host names it";
    return nullptr;
  }
  return std::make_unique<PanasonicCamera>(std::move(settings));
}

#define PH_PANASONIC_SETTING(Type, Get, Set, field, property)                  \
  Type PhPanasonicPtzResource::Get() const {                                   \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhPanasonicPtzResource::Set(Type value) {                               \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->settings.field == value)                                      \
        return;                                                                \
      _impl->settings.field = value;                                           \
    }                                                                          \
    restartDriver();                                                           \
    notifyPropertyChanged(property);                                           \
  }
PH_PANASONIC_SETTING(int, port, setPort, port, "port")
PH_PANASONIC_SETTING(double, unitsPerDegree, setUnitsPerDegree, unitsPerDegree,
                     "unitsPerDegree")
PH_PANASONIC_SETTING(double, fastestPan, setFastestPan, fastestPan,
                     "fastestPan")
PH_PANASONIC_SETTING(double, fastestTilt, setFastestTilt, fastestTilt,
                     "fastestTilt")
#undef PH_PANASONIC_SETTING

// Returned by reference, so read without the lock: only the asset's own thread
// writes it.
const std::string &PhPanasonicPtzResource::host() const {
  return _impl->settings.host;
}
void PhPanasonicPtzResource::setHost(const std::string &host) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->settings.host == host)
      return;
    _impl->settings.host = host;
  }
  restartDriver();
  notifyPropertyChanged("host");
}

void PhPanasonicPtzResource::setCommandGap(int milliseconds) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->settings.gapMs = std::max(milliseconds, 0);
  }
  restartDriver();
}

PH_REGISTRATION {
  using R = PhPanasonicPtzResource;
  PhType<R>("PanasonicPtzResource")
      .module("PanasonicPTZ")
      .constructor<>()
      .base_class<PhPtzCameraResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "camera")
      .type_meta("label", std::string("Panasonic PTZ Camera"))
      .property(
          "host", [](const R &r) { return r.host(); },
          [](R &r, const std::string &v) { r.setHost(v); })
      .meta(PhMeta::Description, "The camera's address or name.")
      .property("port", &R::port, &R::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description, "The camera's HTTP port: 80.")
      .property("unitsPerDegree", &R::unitsPerDegree, &R::setUnitsPerDegree)
      .meta(PhMeta::Description,
            "Pan and tilt position units in a degree: 121.36 (65536 / 540) for "
            "the AW-HE and AW-UE heads. Negative if the head counts the other "
            "way (hung upside down).")
      .property("fastestPan", &R::fastestPan, &R::setFastestPan)
      .meta(PhMeta::Unit, "deg/s")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description,
            "The head's fastest pan, degrees a second: what its top speed "
            "means.")
      .property("fastestTilt", &R::fastestTilt, &R::setFastestTilt)
      .meta(PhMeta::Unit, "deg/s")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description, "The head's fastest tilt, degrees a second.");
}
