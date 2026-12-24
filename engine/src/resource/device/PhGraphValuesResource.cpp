#include "resource/device/PhGraphValuesResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "device/sensor/PhValues.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

struct PhGraphValuesResource::Impl {
  using Clock = std::chrono::steady_clock;

  struct Written {
    const void *writer = nullptr;
    std::vector<std::string> names;
    std::vector<double> values;
  };

  // More than a second of it, for whoever looks less often than graphs step.
  std::shared_ptr<PhValuesSensor> sensor =
      std::make_shared<PhValuesSensor>("Values", 256);

  mutable std::mutex mutex;
  std::vector<Written> written; // in the order they first wrote
  uint64_t samples = 0;
  size_t count = 0; // of the last sample
  Clock::time_point last{};

  // With the mutex held, so that samples come in the order they were made.
  void send() {
    PhValuesFrame frame;
    frame.stamp.sequence = ++samples;
    if (written.size() == 1) {
      frame.names = written.front().names;
      frame.values = written.front().values;
    } else {
      std::unordered_map<std::string, size_t> places;
      for (const Written &each : written)
        for (size_t i = 0; i < each.names.size(); ++i) {
          const auto [place, isNew] =
              places.try_emplace(each.names[i], frame.names.size());
          if (isNew) {
            frame.names.push_back(each.names[i]);
            frame.values.push_back(each.values[i]);
          } else {
            frame.values[place->second] = each.values[i];
          }
        }
    }
    count = frame.names.size();
    last = Clock::now();
    sensor->publish(std::move(frame));
  }
};

namespace {

// Nothing is opened: it only says whether anything is written.
class GraphValuesDriver final : public PhSensorSourceResource::Driver {
public:
  GraphValuesDriver(PhGraphValuesResource::Impl &impl, PhStatus &status)
      : _impl(impl), _status(status) {}

  bool streams() const override { return _live; }

  bool pump(std::chrono::milliseconds) override {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::unique_lock lock(_impl.mutex);
    const size_t count = _impl.count;
    const bool isWritten = !_impl.written.empty();
    _live =
        isWritten && PhGraphValuesResource::Impl::Clock::now() - _impl.last <
                         std::chrono::seconds(1);
    lock.unlock();
    if (_live)
      _status.ok(std::format("{} {}.", count, count == 1 ? "value" : "values"));
    else
      _status.info(isWritten
                       ? "The graph that publishes values stands still."
                       : "Nothing is published: a Publish Values node of a "
                         "graph that plays does.");
    return true;
  }

private:
  PhGraphValuesResource::Impl &_impl;
  PhStatus &_status;
  bool _live = false;
};

} // namespace

PhGraphValuesResource::PhGraphValuesResource()
    : _impl(std::make_shared<Impl>()) {
  setSensors({_impl->sensor});
}

PhGraphValuesResource::~PhGraphValuesResource() { stopDriver(); }

void PhGraphValuesResource::publish(const void *writer,
                                    std::span<const std::string> names,
                                    std::span<const double> values) {
  const size_t count = std::min(names.size(), values.size());
  std::lock_guard lock(_impl->mutex);
  auto at = std::ranges::find(_impl->written, writer, &Impl::Written::writer);
  if (at == _impl->written.end())
    at = _impl->written.insert(at, Impl::Written{writer, {}, {}});
  // The names are the same step after step.
  if (!std::ranges::equal(at->names, names.first(count)))
    at->names.assign(names.begin(),
                     names.begin() + static_cast<std::ptrdiff_t>(count));
  at->values.assign(values.begin(),
                    values.begin() + static_cast<std::ptrdiff_t>(count));
  _impl->send();
}

void PhGraphValuesResource::withdraw(const void *writer) {
  std::lock_guard lock(_impl->mutex);
  if (std::erase_if(_impl->written,
                    [&](const Impl::Written &each) {
                      return each.writer == writer;
                    }) > 0 &&
      !_impl->written.empty())
    _impl->send();
}

std::unique_ptr<PhSensorSourceResource::Driver>
PhGraphValuesResource::openDriver(std::string &) {
  return std::make_unique<GraphValuesDriver>(*_impl, statusReporter());
}

PH_REGISTRATION {
  PhType<PhGraphValuesResource>("GraphValuesResource")
      .module("Resource")
      .constructor<>()
      .base<PhSensorSourceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::AssetIcon, "adjustments")
      .typeMeta(PhMeta::Label, "Graph Values")
      .typeMeta(PhMeta::Description,
                "Numbers of a graph as a device: what its Publish Values nodes "
                "give it, for a Sensor Recorder to record or another graph to "
                "read.");
}
