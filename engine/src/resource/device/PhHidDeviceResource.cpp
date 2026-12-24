#include "resource/device/PhHidDeviceResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "device/hid/PhHidReport.hpp"
#include "device/sensor/PhValues.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <mutex>
#include <utility>
#include <vector>

namespace {

// Every press kept for a graph stepping far slower than the device tells.
constexpr size_t kHistory = 256;
// Of a device that never stops telling, before others get their turn.
constexpr int kMostAtOnce = 64;

} // namespace

struct PhHidDeviceResource::Impl {
  PhHidDeviceResource *owner = nullptr;
  std::shared_ptr<PhValuesSensor> sensor =
      std::make_shared<PhValuesSensor>("Values", kHistory);
  std::atomic<bool> scaled = true;

  mutable std::mutex mutex;
  std::string device;
  std::string names;

  // The driver is outside the class, where status() is out of reach.
  PhStatus &statusReporter() const { return owner->statusReporter(); }

  void name(const std::vector<std::string> &all) {
    std::string text;
    for (const std::string &each : all)
      text += (text.empty() ? "" : ", ") + each;
    const std::lock_guard<std::mutex> lock(mutex);
    names = std::move(text);
  }
};

namespace {

class HidDriver final : public PhDeviceResource::Driver {
public:
  using Impl = PhHidDeviceResource::Impl;

  HidDriver(Impl &impl, std::unique_ptr<PhHidAccess::Link> link)
      : _impl(impl), _link(std::move(link)), _report(_link->descriptor()),
        _isScaled(impl.scaled) {
    _impl.name(_report.names());
    _named = _report.names().size();
    _impl.statusReporter().info(std::format(
        "{} is open. It tells its values when something on it is moved.",
        _link->name()));
  }

  bool pump(std::chrono::milliseconds budget) override {
    // Told anew in the other scale at its next report; what moved stays.
    _isScaled = _impl.scaled;
    auto wait = std::min(budget, std::chrono::milliseconds(50));
    for (int i = 0; i < kMostAtOnce; ++i) {
      const int got = _link->read(_bytes, wait);
      if (got < 0) {
        _impl.statusReporter().error(
            std::format("{} was unplugged.", _link->name()));
        return false;
      }
      if (got == 0)
        return true;
      wait = std::chrono::milliseconds(0);
      if (_report.take(std::span(_bytes).first(static_cast<size_t>(got)),
                       _isScaled))
        publish();
    }
    return true;
  }

  std::string describe() const override { return _link->name(); }

private:
  void publish() {
    PhValuesFrame frame;
    frame.names = _report.names();
    frame.values = _report.values();
    _impl.sensor->publish(std::move(frame));
    if (_isReading && _named == _report.names().size())
      return;
    _isReading = true;
    _named = _report.names().size();
    _impl.name(_report.names());
    _impl.statusReporter().ok(
        std::format("Reading {}: {} values.", _link->name(), _named));
  }

  Impl &_impl;
  std::unique_ptr<PhHidAccess::Link> _link;
  PhHidReport _report;
  std::array<uint8_t, 4097> _bytes{};
  bool _isScaled;
  bool _isReading = false;
  size_t _named = 0;
};

} // namespace

PhHidDeviceResource::PhHidDeviceResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->sensor});
}

PhHidDeviceResource::~PhHidDeviceResource() { stopDriver(); }

std::unique_ptr<PhHidAccess::Link>
PhHidDeviceResource::openLink(const std::string &id, std::string &why) {
  return PhHidAccess::open(id, why);
}

std::unique_ptr<PhDeviceResource::Driver>
PhHidDeviceResource::openDriver(std::string &why) {
  const std::string id = device();
  if (id.empty()) {
    statusReporter().info("Choose the device.");
    return nullptr;
  }
  auto link = openLink(id, why);
  return link ? std::make_unique<HidDriver>(*_impl, std::move(link)) : nullptr;
}

std::string PhHidDeviceResource::device() const {
  const std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->device;
}
void PhHidDeviceResource::setDevice(const std::string &id) {
  {
    const std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->device == id)
      return;
    _impl->device = id;
    _impl->names.clear();
  }
  restartDriver();
  notifyPropertyChanged("device");
}

std::string PhHidDeviceResource::deviceOptions() const {
  // A panel asks again and again, and the system takes its time to look.
  static std::mutex mutex;
  static std::vector<PhHidAccess::Info> all;
  static Clock::time_point looked{};
  const std::lock_guard<std::mutex> lock(mutex);
  if (looked == Clock::time_point{} ||
      Clock::now() - looked > std::chrono::seconds(2)) {
    all = PhHidAccess::list();
    looked = Clock::now();
  }
  const std::string chosen = device();
  std::string text;
  const auto add = [&](const std::string &id, const std::string &label) {
    text += std::format("{}{}\t{}", text.empty() ? "" : "\n", id, label);
  };
  add("", "None");
  const PhHidAccess::Info *held = PhHidAccess::find(all, chosen);
  if (!chosen.empty() && !held)
    add(chosen, std::format("Not plugged in ({})", chosen));
  for (const PhHidAccess::Info &info : all) {
    // Two of one name are told apart by the rest.
    const bool isAlone =
        std::ranges::count(all, info.name, &PhHidAccess::Info::name) == 1;
    add(&info == held ? chosen : info.id,
        isAlone ? info.name : std::format("{} ({})", info.name, info.id));
  }
  return text;
}

bool PhHidDeviceResource::scaled() const { return _impl->scaled; }
void PhHidDeviceResource::setScaled(bool scaled) {
  if (_impl->scaled.exchange(scaled) != scaled)
    notifyPropertyChanged("scaled");
}

std::string PhHidDeviceResource::valueNames() const {
  const std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->names;
}

PH_REGISTRATION {
  using R = PhHidDeviceResource;
  PhType<R>("HidDeviceResource")
      .module("Resource")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "hand-click")
      .typeMeta(PhMeta::Label, "USB HID")
      .typeMeta(PhMeta::Description,
                "A jog wheel, a space mouse, pedals, a joystick or a box of "
                "buttons, over USB or Bluetooth: its values by name, for a "
                "Values Sensor node. For a game controller there is the "
                "Gamepad.")
      .property("device", &R::device, &R::setDevice)
      .meta(PhMeta::OptionsMethod, "deviceOptions")
      .meta(PhMeta::Description,
            "One that is plugged in. The project finds it again on another "
            "computer. Keyboards are not listed: what is typed is not read.")
      .property("scaled", &R::scaled, &R::setScaled)
      .meta(PhMeta::Description,
            "Values go from 0 to 1, or from -1 to 1 where the device counts "
            "from below 0, and a hat is its degrees or -1. Off, they are as "
            "the device counts. Wheels and dials add up either way.")
      .readOnlyProperty("valueNames", &R::valueNames)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "What it has, to be named in a Values Sensor node. A button that "
            "is only told while it is held comes in when it is first pressed.")
      .method("deviceOptions", &R::deviceOptions);
}
