#include "PhPsnSenderResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhHostClock.hpp>
#include <network/PhUdpSocket.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace {

using Clock = PhDeviceResource::Clock;

constexpr double kMostRate = 250.0;
constexpr auto kNamesEvery = 1s;
// How long the speed takes to follow: a step's worth of jitter in the time
// between two positions is not a jerk.
constexpr double kSpeedSeconds = 0.05;
// Told nothing new for this long, it stands still.
constexpr int64_t kStillNs = 250'000'000;
// Closer together than this, two positions say nothing of a speed.
constexpr int64_t kSoonestNs = 1'000'000;
// Failing for this many packets, the socket is opened again.
constexpr int kMostFailures = 100;

} // namespace

struct PhPsnSenderResource::Impl {
  struct Sent {
    int id = 0;
    std::string name;
    PhVector3f position = PhVector3f::Zero();
    PhQuaternionf rotation = PhQuaternionf::Identity();
    PhVector3f velocity = PhVector3f::Zero();
    int64_t setNs = 0;
    // What the speed was last worked out from.
    PhVector3f from = PhVector3f::Zero();
    int64_t fromNs = 0;
  };

  mutable std::mutex mutex;
  std::string host = kPhPsnGroup;
  int port = kPhPsnPort;
  std::string localAddress;
  std::string systemName;
  double rate = 60.0;
  std::map<const void *, Sent> sent;
  // Who sends as each number: the first to do so.
  std::map<int, const void *> owners;

  void forget(const void *owner) {
    const auto it = sent.find(owner);
    if (it == sent.end())
      return;
    const int id = it->second.id;
    sent.erase(it);
    if (const auto had = owners.find(id);
        had != owners.end() && had->second == owner) {
      owners.erase(had);
      for (const auto &[other, tracker] : sent)
        if (tracker.id == id) {
          owners[id] = other;
          break;
        }
    }
  }
};

namespace {

using Impl = PhPsnSenderResource::Impl;

class PsnSenderDriver final : public PhDeviceResource::Driver {
public:
  PsnSenderDriver(Impl &impl, PhStatus &status, std::string assetName,
                  PhUdpSocket socket, PhEndpoint to, std::string where)
      : _impl(impl), _status(status), _assetName(std::move(assetName)),
        _socket(std::move(socket)), _to(std::move(to)),
        _where(std::move(where)), _startNs(PhHostClock::now()),
        _next(Clock::now()) {}

  std::string describe() const override { return _where; }

  bool pump(std::chrono::milliseconds) override {
    if (const auto now = Clock::now(); now < _next) {
      std::this_thread::sleep_until(std::min(_next, now + 50ms));
      return true;
    }
    std::vector<PhPsnTracker> trackers;
    std::map<int, std::string> names;
    std::string system;
    double rate = 0.0;
    size_t doubled = 0;
    const int64_t nowNs = PhHostClock::now();
    {
      std::lock_guard lock(_impl.mutex);
      rate = _impl.rate;
      system = _impl.systemName.empty() ? _assetName : _impl.systemName;
      doubled = _impl.sent.size() - _impl.owners.size();
      for (const auto &[id, owner] : _impl.owners) {
        const Impl::Sent &sent = _impl.sent.at(owner);
        PhPsnTracker tracker;
        tracker.id = id;
        tracker.position = sent.position;
        tracker.velocity =
            nowNs - sent.setNs > kStillNs ? PhVector3f::Zero() : sent.velocity;
        tracker.orientation = phPsnOrientation(sent.rotation);
        tracker.validity = 1.0f;
        tracker.timestampUs = since(sent.setNs);
        trackers.push_back(tracker);
        names[id] = sent.name;
      }
    }
    const auto now = Clock::now();
    const auto period = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(1.0 / rate));
    // On the beat, unless it is so late that beats were missed.
    _next = std::max(_next + period, now);
    PhPsnHeader header;
    header.timestampUs = since(nowNs);
    header.frameId = _dataFrame = (_dataFrame + 1) & 0xFF;
    send(phPsnWriteData(header, trackers));
    if (now - _namedAt >= kNamesEvery || names != _named || system != _system) {
      header.frameId = _infoFrame = (_infoFrame + 1) & 0xFF;
      send(phPsnWriteInfo(header, system, names));
      _namedAt = now;
      _named = std::move(names);
      _system = std::move(system);
    }
    if (_failures > 0)
      _status.error(
          std::format("Cannot send {}: is the network there?", _where));
    else if (doubled > 0)
      _status.warning(
          std::format("{} {} the number of another and {} not sent.", doubled,
                      doubled == 1 ? "tracker has" : "trackers have",
                      doubled == 1 ? "is" : "are"));
    else if (trackers.empty())
      _status.info("Nothing to send yet: put a PSN Tracker component on a "
                   "node, or a PSN Send node in a graph.");
    else
      _status.ok(std::format("Sending {} tracker{} {} at {:g} Hz.",
                             trackers.size(), trackers.size() == 1 ? "" : "s",
                             _where, rate));
    return _failures < kMostFailures;
  }

private:
  uint64_t since(int64_t timeNs) const {
    return static_cast<uint64_t>(std::max<int64_t>(timeNs - _startNs, 0)) /
           1000;
  }

  void send(const std::vector<std::string> &packets) {
    for (const auto &packet : packets) {
      const bool sent = _socket.sendTo(packet.data(), packet.size(), _to) ==
                        static_cast<long>(packet.size());
      _failures = sent ? 0 : _failures + 1;
    }
  }

  Impl &_impl;
  PhStatus &_status;
  std::string _assetName;
  PhUdpSocket _socket;
  PhEndpoint _to;
  std::string _where;
  int64_t _startNs = 0;
  Clock::time_point _next;
  Clock::time_point _namedAt{};
  std::map<int, std::string> _named;
  std::string _system;
  int _dataFrame = 0;
  int _infoFrame = 0;
  int _failures = 0;
};

} // namespace

PhPsnSenderResource::PhPsnSenderResource() : _impl(std::make_shared<Impl>()) {}
PhPsnSenderResource::~PhPsnSenderResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhPsnSenderResource::openDriver(std::string &why) {
  std::string host;
  std::string local;
  int port = 0;
  {
    std::lock_guard lock(_impl->mutex);
    host = _impl->host;
    local = _impl->localAddress;
    port = _impl->port;
  }
  if (host.empty()) {
    statusReporter().info(std::format(
        "Say where to send: {}, or one machine's address.", kPhPsnGroup));
    return nullptr;
  }
  PhIpAddress to;
  if (const auto literal = PhIpAddress::fromString(host))
    to = *literal;
  else if (const auto found =
               PhIpAddress::resolve(host, PhIpAddress::Family::IPv4);
           !found.empty())
    to = found.front();
  else {
    why = std::format("Cannot find the host '{}'.", host);
    return nullptr;
  }
  PhUdpSocket socket;
  if (!socket.open(to.family())) {
    why = "No network socket could be opened.";
    return nullptr;
  }
  const bool isGroup = to.family() == PhIpAddress::Family::IPv4 &&
                       (to.bytes()[0] & 0xF0) == 0xE0;
  if (!local.empty()) {
    const auto from = PhIpAddress::fromString(local);
    if (!from || from->family() != to.family()) {
      why = std::format("The local address '{}' is not an address like "
                        "10.0.0.2.",
                        local);
      return nullptr;
    }
    if (!socket.bind(PhEndpoint(*from, 0))) {
      why = std::format("This computer has no address {} now: is the network "
                        "plugged in?",
                        local);
      return nullptr;
    }
    if (isGroup && !socket.setMulticastInterface(*from)) {
      why = std::format("Cannot multicast from {}.", local);
      return nullptr;
    }
  }
  // A subnet's broadcast address may be given as the host, too.
  if (to.family() == PhIpAddress::Family::IPv4)
    socket.setBroadcast(true);
  return std::make_unique<PsnSenderDriver>(
      *_impl, statusReporter(), name().empty() ? "Phantom Studio" : name(),
      std::move(socket), PhEndpoint(to, static_cast<uint16_t>(port)),
      std::format("to {}:{}", host, port));
}

bool PhPsnSenderResource::setTracker(const void *owner, int id,
                                     const std::string &name,
                                     const PhVector3f &position,
                                     const PhQuaternionf &rotation) {
  id = std::clamp(id, 0, kPhPsnMostTrackerId);
  const int64_t now = PhHostClock::now();
  std::lock_guard lock(_impl->mutex);
  if (const auto it = _impl->sent.find(owner);
      it != _impl->sent.end() && it->second.id != id)
    _impl->forget(owner);
  auto &sent = _impl->sent[owner];
  sent.id = id;
  sent.name = name;
  if (position.toEigen().allFinite() &&
      rotation.toEigen().coeffs().allFinite()) {
    sent.position = position;
    sent.rotation = rotation;
    if (const int64_t passed = now - sent.fromNs;
        sent.fromNs == 0 || passed > kStillNs) {
      sent.velocity = PhVector3f::Zero();
      sent.from = position;
      sent.fromNs = now;
    } else if (passed >= kSoonestNs) {
      const double seconds = static_cast<double>(passed) * 1e-9;
      const auto share =
          static_cast<float>(1.0 - std::exp(-seconds / kSpeedSeconds));
      const PhVector3f speed =
          (position - sent.from) / static_cast<float>(seconds);
      sent.velocity = sent.velocity + (speed - sent.velocity) * share;
      sent.from = position;
      sent.fromNs = now;
    }
    sent.setNs = now;
  }
  return _impl->owners.try_emplace(id, owner).first->second == owner;
}

void PhPsnSenderResource::removeTracker(const void *owner) {
  std::lock_guard lock(_impl->mutex);
  _impl->forget(owner);
}

std::string PhPsnSenderResource::host() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->host;
}
void PhPsnSenderResource::setHost(const std::string &host) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->host == host)
      return;
    _impl->host = host;
  }
  restartDriver();
  notifyPropertyChanged("host");
}

int PhPsnSenderResource::port() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->port;
}
void PhPsnSenderResource::setPort(int port) {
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

std::string PhPsnSenderResource::localAddress() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->localAddress;
}
void PhPsnSenderResource::setLocalAddress(const std::string &address) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->localAddress == address)
      return;
    _impl->localAddress = address;
  }
  restartDriver();
  notifyPropertyChanged("localAddress");
}

std::string PhPsnSenderResource::systemName() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->systemName;
}
void PhPsnSenderResource::setSystemName(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->systemName == name)
      return;
    _impl->systemName = name;
  }
  notifyPropertyChanged("systemName");
}

double PhPsnSenderResource::rate() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->rate;
}
void PhPsnSenderResource::setRate(double rate) {
  rate = std::isfinite(rate) ? std::clamp(rate, 1.0, kMostRate) : 60.0;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->rate == rate)
      return;
    _impl->rate = rate;
  }
  notifyPropertyChanged("rate");
}

PH_REGISTRATION {
  using R = PhPsnSenderResource;
  PhType<R>("PsnSenderResource")
      .module("PSN")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "broadcast")
      .typeMeta(PhMeta::Label, "PSN Sender")
      .property("host", &R::host, &R::setHost)
      .meta(PhMeta::Description,
            "Where to send: 236.10.10.10, the multicast address PosiStageNet "
            "listens on, or one machine's name or address.")
      .property("port", &R::port, &R::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description, "The UDP port to send to: 56565 as a rule.")
      .property("localAddress", &R::localAddress, &R::setLocalAddress)
      .meta(PhMeta::Description,
            "This computer's address on the network to send by, such as "
            "10.0.0.2, when it is on several networks. Empty lets the system "
            "choose.")
      .property("systemName", &R::systemName, &R::setSystemName)
      .meta(PhMeta::Description,
            "What the receiving machines see it as. Empty: this asset's name.")
      .property("rate", &R::rate, &R::setRate)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, kMostRate)
      .meta(PhMeta::Description, "How many times a second positions are sent.");
}
