#include "PhRttrpmReceiverResource.hpp"

#include <PhEngine.hpp>
#include <asset/PhAssetMeta.hpp>
#include <core/PhHostClock.hpp>
#include <device/sensor/PhTrackedObjects.hpp>
#include <network/PhNetworkServer.hpp>
#include <network/PhUdpSocket.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace {

using Clock = PhDeviceResource::Clock;

// Long enough to look a good second back at the usual rate.
constexpr size_t kHistory = 128;
// Hearing nothing, the group is joined again this often: a cable that was
// pulled and put back, or another network, may have ended it.
constexpr auto kJoinAgain = 10s;
// Slower than this it stands still, m/s.
constexpr float kStill = 0.05f;
constexpr size_t kMostNamed = 6;

std::string_view trimmed(std::string_view text) {
  const size_t from = text.find_first_not_of(" \t\r");
  return from == std::string_view::npos
             ? std::string_view()
             : text.substr(from, text.find_last_not_of(" \t\r") - from + 1);
}

} // namespace

struct PhRttrpmReceiverResource::Impl {
  mutable std::mutex mutex;
  int port = kPhRttrpmPort;
  std::string group;
  std::string localAddress;
  std::string server;
  std::string trackersText;
  PhRttrpmSpace space;
  PhNetworkServer *injected = nullptr;
  std::shared_ptr<PhObjectSensor> objects =
      std::make_shared<PhObjectSensor>("Trackers");
  std::vector<std::shared_ptr<PhPoseSensor>> followed; // by their names
  PhRttrpmTracking tracking;
  uint64_t sequence = 0;

  // With the mutex held.
  void publishObjects(int64_t nowNs) {
    PhObjectFrame frame;
    frame.stamp.sequence = ++sequence;
    for (const auto &[name, tracker] : tracking.trackables()) {
      if (tracker.timeNs == 0)
        continue; // it was never seen
      frame.stamp.hostTimeNs = std::max(frame.stamp.hostTimeNs, tracker.timeNs);
      PhTrackedObject object;
      object.id = tracker.id;
      object.label = name;
      object.position = tracker.position;
      object.velocity = tracker.velocity;
      object.yaw = tracker.rotation.toEulerYXZ().y();
      object.motion = tracker.hasVelocity && tracker.velocity.norm() < kStill
                          ? PhObjectMotion::Stopped
                          : PhObjectMotion::Moving;
      object.seen = tracker.tracked;
      object.age = static_cast<float>(nowNs - tracker.firstNs) * 1e-9f;
      frame.objects.push_back(std::move(object));
    }
    objects->publish(std::move(frame));
  }

  // True when the sender's axes are others now. What is heard next is in them.
  template <typename Change> bool change(Change &&to) {
    std::lock_guard lock(mutex);
    const PhRttrpmSpace before = space;
    to(space);
    tracking.setSpace(space);
    return !(space == before);
  }

  // Listens afresh, or to another: whoever was followed is not there any
  // more. With the mutex held.
  void follow(bool afresh) {
    const bool had = !tracking.trackables().empty();
    if (afresh)
      tracking.reset();
    tracking.setServer(server);
    tracking.setSpace(space);
    if (had && tracking.trackables().empty())
      publishObjects(PhHostClock::now());
  }

  // On the network's thread.
  void receive(const std::string &data, const PhEndpoint &from) {
    const int64_t now = PhHostClock::now();
    std::lock_guard lock(mutex);
    if (!tracking.take(data, from, now))
      return;
    for (const std::string &name : tracking.updated())
      for (const auto &sensor : followed) {
        if (sensor->name() != name)
          continue;
        const PhRttrpmTracked &tracker = *tracking.find(name);
        PhPoseFrame pose;
        pose.stamp.sequence = sequence + 1;
        pose.stamp.hostTimeNs = tracker.timeNs;
        pose.position = tracker.position;
        pose.rotation = tracker.rotation;
        sensor->publish(std::move(pose));
      }
    publishObjects(now);
  }

  // How things stand, having let go of who went silent.
  PhDiagnostic look(const std::string &where, const std::string &hint,
                    bool &live) {
    const int64_t now = PhHostClock::now();
    std::lock_guard lock(mutex);
    if (tracking.expire(now))
      publishObjects(now);
    live = tracking.isFollowing();
    const std::string others = tracking.others();
    if (!live) {
      if (!server.empty() && !others.empty())
        return PhDiagnostic::warning(
            std::format("'{}' is not heard. There is {}.", server, others));
      if (const std::string from = tracking.foreign(); !from.empty())
        return PhDiagnostic::warning(std::format(
            "{} sends RTTrPM as Protobuf or Thrift: set it to raw.", from));
      if (const std::string from = tracking.lighting(); !from.empty())
        return PhDiagnostic::warning(
            std::format("{} sends RTTrPL, which is for lights: add an RTTrPM "
                        "output to it.",
                        from));
      return PhDiagnostic::info(std::format(
          "{}; {}{}", where,
          tracking.heardNs() ? "it has gone quiet." : "nothing heard yet.",
          hint));
    }
    std::string names;
    size_t named = 0;
    for (const auto &[name, tracker] : tracking.trackables())
      if (++named <= kMostNamed)
        names += (names.empty() ? "" : ", ") + name;
    if (named > kMostNamed)
      names += std::format(" and {} more", named - kMostNamed);
    for (const auto &sensor : followed)
      if (!tracking.find(sensor->name()))
        return PhDiagnostic::warning(
            std::format("No tracker '{}' is heard{}.", sensor->name(),
                        names.empty() ? std::string() : ", only " + names));
    std::string text = std::format("From {}", tracking.following());
    if (const double rate = tracking.rateHz(); rate > 0.0)
      text += std::format(" at {:.0f} Hz", rate);
    text += named == 0 ? std::string(": no trackers.")
                       : std::format(": {}.", names);
    if (!others.empty())
      text += std::format(" Also heard {}: Server chooses.", others);
    return PhDiagnostic::ok(text);
  }
};

namespace {

using Impl = PhRttrpmReceiverResource::Impl;

// Packets arrive on the network's thread; a turn here finds who went silent
// and says what is heard.
class RttrpmReceiverDriver final : public PhDeviceResource::Driver {
public:
  RttrpmReceiverDriver(Impl &impl, PhStatus &status)
      : _impl(impl), _status(status) {}
  ~RttrpmReceiverDriver() override { close(); }

  bool open(std::string &why) {
    std::string group;
    std::string local;
    int port = 0;
    {
      std::lock_guard lock(_impl.mutex);
      _server = _impl.injected;
      group = _impl.group;
      local = _impl.localAddress;
      port = _impl.port;
      _impl.follow(true);
    }
    std::optional<PhIpAddress> to;
    PhIpAddress from;
    if (!group.empty()) {
      to = PhIpAddress::fromString(group);
      if (!to || to->family() != PhIpAddress::Family::IPv4 ||
          (to->bytes()[0] & 0xF0) != 0xE0) {
        why = std::format("The group '{}' is not a multicast address like "
                          "238.210.10.3.",
                          group);
        return false;
      }
    }
    if (!local.empty()) {
      const auto address = PhIpAddress::fromString(local);
      if (!address || address->family() != PhIpAddress::Family::IPv4) {
        why = std::format("The local address '{}' is not an address like "
                          "10.0.0.2.",
                          local);
        return false;
      }
      from = *address;
    }
    if (!_server)
      _server = PhEngine::instance().findSubsystem<PhNetworkServer>();
    if (!_server) {
      why = "No network.";
      return false;
    }
    _subscription = _server->subscribeUdp(
        static_cast<uint16_t>(port),
        [impl = &_impl](const std::string &data, const PhEndpoint &sender) {
          impl->receive(data, sender);
        });
    if (!_subscription) {
      why = std::format("Cannot listen on UDP port {}: another program may "
                        "hold it.",
                        port);
      return false;
    }
    _heardAt = Clock::now();
    _joins = to.has_value();
    _what = to ? std::format("Listening to {} on UDP port {}", group, port)
               : std::format("Listening on UDP port {}", port);
    if (!to)
      return true;
    if (!_server->joinUdpMulticast(_subscription, *to, from)) {
      close();
      why = local.empty()
                ? "Cannot listen to multicast: no network, or set the local "
                  "address to this computer's on the tracking one."
                : std::format("Cannot listen on the network of {}: is it this "
                              "computer's address there?",
                              local);
      return false;
    }
    if (local.empty())
      if (const auto networks = PhUdpSocket::multicastInterfaces();
          networks.size() > 1) {
        std::string list;
        for (const auto &network : networks)
          list += (list.empty() ? "" : ", ") + network.toString();
        _hint =
            std::format(" This computer is on several networks: set the "
                        "local address to its own on the tracking one ({}).",
                        list);
      }
    return true;
  }

  std::string describe() const override { return _what; }
  bool streams() const override { return _live; }

  bool pump(std::chrono::milliseconds) override {
    std::this_thread::sleep_for(50ms);
    _status.report(_impl.look(_what, _hint, _live));
    const auto now = Clock::now();
    if (_live)
      _heardAt = now;
    else if (_joins && now - _heardAt > kJoinAgain) {
      close();
      if (std::string why; !open(why)) {
        _status.error(why);
        return false;
      }
    }
    return true;
  }

private:
  void close() {
    if (_server && _subscription)
      _server->unsubscribeUdp(_subscription);
    _subscription = 0;
  }

  Impl &_impl;
  PhStatus &_status;
  PhNetworkServer *_server = nullptr;
  PhNetworkServer::UdpSubscription _subscription = 0;
  std::string _what;
  std::string _hint;
  bool _joins = false;
  bool _live = false;
  Clock::time_point _heardAt; // or since when it listens
};

} // namespace

PhRttrpmReceiverResource::PhRttrpmReceiverResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->objects->setToDevice(phSensorOpticalToScene());
  rebuild();
}

PhRttrpmReceiverResource::~PhRttrpmReceiverResource() { stopDriver(); }

// The sensors for the trackers as they are listed now. One that was there
// stays, with what it heard.
void PhRttrpmReceiverResource::rebuild() {
  std::vector<std::shared_ptr<PhSensor>> sensors = {_impl->objects};
  {
    std::lock_guard lock(_impl->mutex);
    const auto before = std::exchange(_impl->followed, {});
    std::string_view rest = _impl->trackersText;
    while (!rest.empty()) {
      const size_t end = std::min(rest.find('\n'), rest.size());
      const std::string name(trimmed(rest.substr(0, end)));
      rest.remove_prefix(std::min(end + 1, rest.size()));
      const auto isNamed = [&](const std::shared_ptr<PhPoseSensor> &each) {
        return each->name() == name;
      };
      if (name.empty() || std::ranges::any_of(_impl->followed, isNamed))
        continue;
      const auto known = std::ranges::find_if(before, isNamed);
      auto sensor = known != before.end()
                        ? *known
                        : std::make_shared<PhPoseSensor>(name, kHistory);
      sensor->setToDevice(phSensorOpticalToScene());
      sensors.push_back(sensor);
      _impl->followed.push_back(std::move(sensor));
    }
  }
  setSensors(std::move(sensors));
}

std::unique_ptr<PhDeviceResource::Driver>
PhRttrpmReceiverResource::openDriver(std::string &why) {
  auto driver =
      std::make_unique<RttrpmReceiverDriver>(*_impl, statusReporter());
  if (!driver->open(why))
    return nullptr;
  return driver;
}

int PhRttrpmReceiverResource::port() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->port;
}
void PhRttrpmReceiverResource::setPort(int port) {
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

std::string PhRttrpmReceiverResource::group() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->group;
}
void PhRttrpmReceiverResource::setGroup(const std::string &group) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->group == group)
      return;
    _impl->group = group;
  }
  restartDriver();
  notifyPropertyChanged("group");
}

std::string PhRttrpmReceiverResource::localAddress() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->localAddress;
}
void PhRttrpmReceiverResource::setLocalAddress(const std::string &address) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->localAddress == address)
      return;
    _impl->localAddress = address;
  }
  restartDriver();
  notifyPropertyChanged("localAddress");
}

std::string PhRttrpmReceiverResource::server() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->server;
}
void PhRttrpmReceiverResource::setServer(const std::string &server) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->server == server)
      return;
    _impl->server = server;
    _impl->follow(false);
  }
  notifyPropertyChanged("server");
}

std::string PhRttrpmReceiverResource::trackers() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->trackersText;
}
void PhRttrpmReceiverResource::setTrackers(const std::string &trackers) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->trackersText == trackers)
      return;
    _impl->trackersText = trackers;
  }
  rebuild();
  notifyPropertyChanged("trackers");
}

void PhRttrpmReceiverResource::listHeard() {
  std::string text;
  {
    std::lock_guard lock(_impl->mutex);
    text = _impl->trackersText;
    for (const auto &[name, tracker] : _impl->tracking.trackables()) {
      if (std::ranges::any_of(_impl->followed, [&](const auto &each) {
            return each->name() == name;
          }))
        continue;
      if (!text.empty() && !text.ends_with('\n'))
        text += '\n';
      text += name;
    }
  }
  setTrackers(text);
}

std::optional<PhRttrpmTracked>
PhRttrpmReceiverResource::tracker(const std::string &name) const {
  std::lock_guard lock(_impl->mutex);
  const PhRttrpmTracked *found = _impl->tracking.find(name);
  return found ? std::optional(*found) : std::nullopt;
}

std::string PhRttrpmReceiverResource::trackerOptions() const {
  std::lock_guard lock(_impl->mutex);
  std::string text;
  for (const auto *each :
       {&_impl->tracking.trackables(), &_impl->tracking.points()})
    for (const auto &[name, tracker] : *each)
      text += (text.empty() ? "" : "\n") + name;
  return text;
}

PhRttrpmAxes PhRttrpmReceiverResource::axes() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->space.axes;
}
void PhRttrpmReceiverResource::setAxes(PhRttrpmAxes axes) {
  if (_impl->change([&](PhRttrpmSpace &space) { space.axes = axes; }))
    notifyPropertyChanged("axes");
}
bool PhRttrpmReceiverResource::mirrorsX() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->space.mirrorsX;
}
void PhRttrpmReceiverResource::setMirrorsX(bool mirrors) {
  if (_impl->change([&](PhRttrpmSpace &space) { space.mirrorsX = mirrors; }))
    notifyPropertyChanged("mirrorsX");
}
bool PhRttrpmReceiverResource::mirrorsDepth() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->space.mirrorsDepth;
}
void PhRttrpmReceiverResource::setMirrorsDepth(bool mirrors) {
  if (_impl->change(
          [&](PhRttrpmSpace &space) { space.mirrorsDepth = mirrors; }))
    notifyPropertyChanged("mirrorsDepth");
}
double PhRttrpmReceiverResource::scale() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->space.scale;
}
void PhRttrpmReceiverResource::setScale(double scale) {
  if (!std::isfinite(scale))
    return;
  scale = std::clamp(scale, 1e-6, 1e6);
  if (_impl->change([&](PhRttrpmSpace &space) { space.scale = scale; }))
    notifyPropertyChanged("scale");
}

void PhRttrpmReceiverResource::setNetworkServer(PhNetworkServer *server) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->injected = server;
  }
  restartDriver();
}

PH_REGISTRATION {
  PhEnum<PhRttrpmAxes>("RttrpmAxes")
      .module("RTTrP")
      .value("ZUp", PhRttrpmAxes::ZUp)
      .value("YUp", PhRttrpmAxes::YUp);

  using R = PhRttrpmReceiverResource;
  PhType<R>("RttrpmReceiverResource")
      .module("RTTrP")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "target")
      .typeMeta(PhMeta::Label, "RTTrPM Receiver")
      .property("port", &R::port, &R::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "The UDP port the tracking system sends to: 24002 as a rule.")
      .property("group", &R::group, &R::setGroup)
      .meta(PhMeta::Description,
            "The multicast address it sends to, when it does. Empty hears "
            "what is sent to this computer itself.")
      .property("localAddress", &R::localAddress, &R::setLocalAddress)
      .meta(PhMeta::Description,
            "This computer's address on the tracking network, such as "
            "10.0.0.2, for multicast on a computer with several networks. "
            "Empty lets the system choose.")
      .property("server", &R::server, &R::setServer)
      .meta(PhMeta::Description,
            "The address of the tracking system to follow when there are "
            "several. Empty: the first heard.")
      .property("axes", &R::axes, &R::setAxes)
      .meta(PhMeta::Description,
            "Which of its axes is up. Z Up: y goes into the depth of the "
            "stage. Y Up: z does.")
      .property("mirrorsX", &R::mirrorsX, &R::setMirrorsX)
      .meta(PhMeta::Label, "Mirror X")
      .meta(PhMeta::Description,
            "Turn it on when who goes right is seen to go left.")
      .property("mirrorsDepth", &R::mirrorsDepth, &R::setMirrorsDepth)
      .meta(PhMeta::Label, "Mirror Depth")
      .meta(PhMeta::Description,
            "Turn it on when who goes upstage is seen to come forward.")
      .property("scale", &R::scale, &R::setScale)
      .meta(PhMeta::Min, 0.000001)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "Metres in one of its units: 1 for metres, 0.001 for millimetres, "
            "0.3048 for feet.")
      .property("trackers", &R::trackers, &R::setTrackers)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "Names to have a Pose sensor for each, one a line: a Tracked Pose "
            "component follows one. Anna:2 is point 2 of Anna. All of them are "
            "in the Trackers sensor, listed or not.")
      .method("listHeard", &R::listHeard)
      .meta(PhMeta::AssetAction, "List All Heard")
      .meta(PhMeta::Description,
            "Adds everyone heard now to the list of trackers.");
}
