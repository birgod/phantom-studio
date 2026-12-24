#include "resource/device/PhTuioReceiverResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhHostClock.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhNetworkServer.hpp"
#include "network/PhTuio.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace {

std::string listed(const std::vector<std::string> &names) {
  constexpr size_t kMost = 4;
  std::string out;
  for (size_t i = 0; i < std::min(names.size(), kMost); ++i)
    out += (i ? ", " : "") + names[i];
  if (names.size() > kMost)
    out += std::format(" and {} more", names.size() - kMost);
  return out;
}

std::string counted(size_t count, const char *one, const char *more) {
  return std::format("{} {}", count, count == 1 ? one : more);
}

} // namespace

struct PhTuioReceiverResource::Impl {
  mutable std::mutex mutex;
  int port = kPhTuioPort;
  std::string source;
  PhTuioArea area;
  double timeout = 5.0;
  PhNetworkServer *injected = nullptr;

  std::shared_ptr<PhObjectSensor> touches =
      std::make_shared<PhObjectSensor>("Touches");
  std::shared_ptr<PhObjectSensor> markers =
      std::make_shared<PhObjectSensor>("Markers");
  PhTuioReader reader;
  bool listening = false;
  uint64_t touchFrames = 0;
  uint64_t markerFrames = 0;

  // With the mutex held.
  void publish(PhTuioReader::News news, int64_t now) {
    const auto frameOf = [&](const std::vector<PhTuioReader::Thing> &things,
                             bool numbered, uint64_t sequence) {
      PhObjectFrame frame;
      frame.stamp.sequence = sequence;
      frame.stamp.hostTimeNs = now;
      for (const PhTuioReader::Thing &thing : things) {
        PhTrackedObject object = area.object(thing);
        object.id = thing.id;
        object.age = static_cast<float>(now - thing.firstNs) * 1e-9f;
        if (numbered)
          object.label = std::to_string(thing.marker);
        frame.objects.push_back(std::move(object));
      }
      return frame;
    };
    if (news.touches)
      touches->publish(frameOf(reader.touches(now), false, ++touchFrames));
    if (news.markers)
      markers->publish(frameOf(reader.markers(now), true, ++markerFrames));
  }

  // On the network's thread.
  void receive(const std::string &data, const PhEndpoint &from) {
    const int64_t now = PhHostClock::now();
    std::lock_guard lock(mutex);
    if (listening)
      publish(reader.take(data, from.address().toString(), now), now);
  }

  // Whoever was there is not any more: with the mutex held.
  void clear() {
    const int64_t now = PhHostClock::now();
    const PhTuioReader::News had{!reader.touches(now).empty(),
                                 !reader.markers(now).empty()};
    reader.reset();
    publish(had, now);
  }

  // How things stand, having let go of who went silent.
  PhDiagnostic look(bool &live) {
    const int64_t now = PhHostClock::now();
    std::lock_guard lock(mutex);
    if (timeout > 0.0)
      publish(reader.expire(now, static_cast<int64_t>(timeout * 1e9)), now);
    const auto sources = reader.sources();
    const auto others = reader.others();
    live = !sources.empty();
    if (live)
      return PhDiagnostic::ok(std::format(
          "From {}: {}, {}.", listed(sources),
          counted(reader.touches(now).size(), "touch", "touches"),
          counted(reader.markers(now).size(), "marker", "markers")));
    if (!others.empty())
      return PhDiagnostic::warning(std::format(
          "'{}' is not heard. There is {}.", source, listed(others)));
    return PhDiagnostic::info(
        std::format("Listening on UDP port {}; nothing heard now.", port));
  }
};

namespace {

using Impl = PhTuioReceiverResource::Impl;

// Packets arrive on the network's thread; a turn here finds who went silent
// and says what is heard.
class TuioDriver final : public PhDeviceResource::Driver {
public:
  TuioDriver(Impl &impl, PhStatus &status) : _impl(impl), _status(status) {}
  ~TuioDriver() override {
    if (_server && _subscription)
      _server->unsubscribeUdp(_subscription);
    std::lock_guard lock(_impl.mutex);
    _impl.listening = false;
    _impl.clear();
  }

  bool open(std::string &why) {
    {
      std::lock_guard lock(_impl.mutex);
      _server = _impl.injected;
      _port = _impl.port;
      _impl.listening = true;
    }
    if (!_server)
      _server = PhEngine::instance().findSubsystem<PhNetworkServer>();
    if (!_server) {
      why = "No network.";
      return false;
    }
    _subscription = _server->subscribeUdp(
        static_cast<uint16_t>(_port),
        [impl = &_impl](const std::string &data, const PhEndpoint &from) {
          impl->receive(data, from);
        });
    if (!_subscription)
      why = std::format("Cannot listen on UDP port {}: another program may "
                        "hold it.",
                        _port);
    return _subscription != 0;
  }

  std::string describe() const override {
    return std::format("UDP port {}", _port);
  }
  bool streams() const override { return _live; }

  bool pump(std::chrono::milliseconds) override {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    _status.report(_impl.look(_live));
    return true;
  }

private:
  Impl &_impl;
  PhStatus &_status;
  PhNetworkServer *_server = nullptr;
  PhNetworkServer::UdpSubscription _subscription = 0;
  int _port = kPhTuioPort;
  bool _live = false;
};

} // namespace

PhTuioReceiverResource::PhTuioReceiverResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->touches->setToDevice(phSensorOpticalToScene());
  _impl->markers->setToDevice(phSensorOpticalToScene());
  setSensors({_impl->touches, _impl->markers});
}

PhTuioReceiverResource::~PhTuioReceiverResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhTuioReceiverResource::openDriver(std::string &why) {
  auto driver = std::make_unique<TuioDriver>(*_impl, statusReporter());
  if (!driver->open(why))
    return nullptr;
  return driver;
}

int PhTuioReceiverResource::port() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->port;
}
void PhTuioReceiverResource::setPort(int port) {
  port = std::clamp(port, 1, 65535);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->port == port)
      return;
    _impl->port = port;
  }
  restartDriver();
  notifyPropertyChanged("port");
}

std::string PhTuioReceiverResource::source() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->source;
}
void PhTuioReceiverResource::setSource(const std::string &source) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->source == source)
      return;
    _impl->source = source;
    _impl->reader.setSource(source);
    if (_impl->listening)
      _impl->publish({true, true}, PhHostClock::now());
  }
  notifyPropertyChanged("source");
}

PhVector2f PhTuioReceiverResource::areaMin() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->area.min;
}
void PhTuioReceiverResource::setAreaMin(const PhVector2f &corner) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->area.min = corner;
  }
  notifyPropertyChanged("areaMin");
}

PhVector2f PhTuioReceiverResource::areaMax() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->area.max;
}
void PhTuioReceiverResource::setAreaMax(const PhVector2f &corner) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->area.max = corner;
  }
  notifyPropertyChanged("areaMax");
}

double PhTuioReceiverResource::timeout() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->timeout;
}
void PhTuioReceiverResource::setTimeout(double seconds) {
  seconds = std::clamp(seconds, 0.0, 3600.0);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->timeout == seconds)
      return;
    _impl->timeout = seconds;
  }
  notifyPropertyChanged("timeout");
}

void PhTuioReceiverResource::setNetworkServer(PhNetworkServer *server) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->injected = server;
  }
  restartDriver();
}

PH_REGISTRATION {
  using R = PhTuioReceiverResource;
  PhType<R>("TuioReceiverResource")
      .module("Resource")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "target")
      .typeMeta(PhMeta::Label, "TUIO Receiver")
      .property("port", &R::port, &R::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "The UDP port the tracker sends to: 3333 as a rule.")
      .property("source", &R::source, &R::setSource)
      .meta(PhMeta::Description,
            "Which tracker to follow when there are several: its name, its "
            "address or both, as name@address. Empty: all of them.")
      .property("areaMin", &R::areaMin, &R::setAreaMin)
      .meta(PhMeta::Description,
            "x and z, in metres, of the surface's top-left corner.")
      .property("areaMax", &R::areaMax, &R::setAreaMax)
      .meta(PhMeta::Description,
            "x and z of its bottom-right corner. With 0, 0 and 1, 1 a place "
            "is a part of the surface, as Canvas Touch takes it.")
      .property("timeout", &R::timeout, &R::setTimeout)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Seconds without a packet before what a tracker told of is gone. "
            "0: it stays until the tracker says so.");
}
