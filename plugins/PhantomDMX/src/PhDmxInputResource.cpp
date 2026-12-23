#include "PhDmxInputResource.hpp"

#include <PhEngine.hpp>
#include <asset/PhAssetMeta.hpp>
#include <core/PhHostClock.hpp>
#include <network/PhArtNet.hpp>
#include <network/PhNetworkServer.hpp>
#include <network/PhUdpSocket.hpp>
#include <reflection/PhReflection.hpp>
#include "PhDmxMerger.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

using namespace std::chrono_literals;

namespace {

using Clock = PhDmxMerger::Clock;

constexpr size_t kHistory = 8;
// A source is gone after this silence: E1.31's, and what Art-Net has a node
// wait before it stops merging one.
constexpr auto kSacnLost = 2500ms;
constexpr auto kArtNetLost = 10s;
// Hearing nothing, the groups are joined again this often: a cable that was
// pulled and put back, or another network, may have ended it.
constexpr auto kJoinAgain = 10s;

std::string joined(const std::set<std::string> &names) {
  std::string text;
  for (const auto &name : names)
    text += (text.empty() ? "" : ", ") + name;
  return text;
}

} // namespace

PhSensorFields phSensorFields(const PhDmxFrame &frame) {
  PhSensorFields fields = {{"universe", int64_t{frame.universe}},
                           {"live", frame.live}};
  for (size_t i = 0; i < frame.levels.size(); ++i)
    fields.push_back({std::format("ch{}", i + 1), int64_t{frame.levels[i]}});
  return fields;
}

struct PhDmxInputResource::Impl {
  struct Universe {
    PhDmxMerger merger;
    std::shared_ptr<PhDmxSensor> sensor;
    uint64_t sequence = 0; // 0: nothing heard yet
    PhDmxUniverse shown{};
  };

  mutable std::mutex mutex;
  PhDmxProtocol protocol = PhDmxProtocol::Sacn;
  std::string universesText = "1";
  std::string problem; // with that
  std::string localAddress;
  std::string serialPort;
  PhDmxUsbPro::Opener usbOpener;
  bool holdLast = true;
  int port = 0;
  PhNetworkServer *injected = nullptr;
  std::string name; // as the console is told
  std::map<int, Universe> universes;

  uint16_t portNow() const {
    return static_cast<uint16_t>(port ? port
                                 : protocol == PhDmxProtocol::ArtNet
                                     ? kArtNetPort
                                     : kPhSacnPort);
  }

  void publish(int number, Universe &universe) {
    PhDmxFrame frame;
    frame.stamp.sequence = ++universe.sequence;
    frame.stamp.hostTimeNs = PhHostClock::now();
    frame.universe = number;
    frame.live = universe.merger.isLive();
    if (frame.live || holdLast)
      frame.levels = universe.merger.levels();
    universe.shown = frame.levels;
    universe.sensor->publish(std::move(frame));
  }

  // On the network's thread.
  void receive(const std::string &data, const PhEndpoint &from) {
    std::unique_lock lock(mutex);
    if (protocol == PhDmxProtocol::ArtNet && phIsArtPoll(data)) {
      std::vector<int> numbers;
      for (const auto &[number, universe] : universes)
        numbers.push_back(number);
      const std::string as = name.empty() ? "Phantom Studio" : name;
      const auto own = PhIpAddress::fromString(localAddress);
      const PhEndpoint usual(from.address(), portNow());
      lock.unlock();
      const PhIpAddress address =
          own ? *own : PhUdpSocket::localAddressTo(from.address());
      PhUdpSocket socket;
      for (const auto &reply : phArtPollReplyPackets(address, as, numbers)) {
        // Art-Net's port is where consoles listen, wherever they ask from; a
        // program that shares its computer with one may hear only the other.
        socket.sendTo(reply.data(), reply.size(), usual);
        if (from.port() != usual.port())
          socket.sendTo(reply.data(), reply.size(), from);
      }
      return;
    }
    auto packet = protocol == PhDmxProtocol::ArtNet ? phArtDmxRead(data)
                                                    : phSacnRead(data);
    if (!packet)
      return;
    const auto it = universes.find(packet->universe);
    if (it == universes.end())
      return;
    if (protocol == PhDmxProtocol::ArtNet)
      packet->source = packet->name = from.address().toString();
    if (it->second.merger.take(*packet, Clock::now()))
      publish(it->first, it->second);
  }

  // Its one universe, on the device's thread.
  void receive(PhDmxPacket packet, const std::string &from) {
    std::lock_guard lock(mutex);
    if (universes.empty())
      return;
    auto &[number, universe] = *universes.begin();
    packet.source = packet.name = from;
    packet.universe = number;
    if (universe.merger.take(packet, Clock::now()))
      publish(number, universe);
  }

  // How things stand, having let go of who went silent.
  PhDiagnostic look(bool &live) {
    std::lock_guard lock(mutex);
    const auto now = Clock::now();
    std::set<std::string> sources;
    std::string both; // universes with several
    std::string lost;
    size_t heard = 0;
    size_t sent = 0;
    for (auto &[number, universe] : universes) {
      if (universe.merger.expire(now, protocol == PhDmxProtocol::ArtNet
                                          ? Clock::duration(kArtNetLost)
                                          : Clock::duration(kSacnLost)))
        publish(number, universe);
      const auto names = universe.merger.names();
      sources.insert(names.begin(), names.end());
      heard += universe.sequence > 0;
      sent += !names.empty();
      if (names.size() > 1)
        both += (both.empty() ? "" : ", ") + std::to_string(number);
      if (names.empty() && universe.sequence > 0)
        lost += (lost.empty() ? "" : ", ") + std::to_string(number);
    }
    live = sent > 0;
    if (heard == 0)
      return PhDiagnostic::info(
          protocol == PhDmxProtocol::UsbPro
              ? "Listening to the DMX USB Pro on " + serialPort +
                    "; nothing heard yet."
              : std::format("Listening for {}; nothing heard yet.",
                            phDmxNameOf(protocol)));
    std::string text;
    if (live)
      text = std::format("Receiving {} of {} universes from {}.", sent,
                         universes.size(), joined(sources));
    if (!lost.empty())
      return PhDiagnostic::warning(std::format(
          "{}{}Universe {} is no longer sent{}.", text, text.empty() ? "" : " ",
          lost, holdLast ? ": held as it was" : ""));
    if (!both.empty())
      text += std::format(" Merged from several: universe {}.", both);
    return PhDiagnostic::ok(text);
  }
};

namespace {

using Impl = PhDmxInputResource::Impl;

// Packets arrive on the network's thread; a turn here finds who went silent
// and says what is heard.
class DmxInputDriver final : public PhDeviceResource::Driver {
public:
  DmxInputDriver(Impl &impl, PhStatus &status) : _impl(impl), _status(status) {}
  ~DmxInputDriver() override { close(); }

  bool open(std::string &why) {
    PhDmxProtocol protocol;
    std::optional<PhIpAddress> local;
    std::vector<int> universes;
    uint16_t port = 0;
    {
      std::lock_guard lock(_impl.mutex);
      _server = _impl.injected;
      protocol = _impl.protocol;
      port = _impl.portNow();
      for (const auto &[number, universe] : _impl.universes)
        universes.push_back(number);
      if (!_impl.localAddress.empty()) {
        local = PhIpAddress::fromString(_impl.localAddress);
        if (!local || local->family() != PhIpAddress::Family::IPv4) {
          why = std::format("localAddress '{}' is not an IPv4 address.",
                            _impl.localAddress);
          return false;
        }
      }
    }
    if (!_server)
      _server = PhEngine::instance().findSubsystem<PhNetworkServer>();
    if (!_server) {
      why = "No network.";
      return false;
    }
    _subscription = _server->subscribeUdp(
        port, [impl = &_impl](const std::string &data, const PhEndpoint &from) {
          impl->receive(data, from);
        });
    if (!_subscription) {
      why = std::format("Cannot listen on UDP port {}: another program may "
                        "hold it.",
                        port);
      return false;
    }
    _joinedAt = Clock::now();
    _what = std::format("Listening for {} on UDP port {}",
                        phDmxNameOf(protocol), port);
    if (protocol != PhDmxProtocol::Sacn)
      return true;
    _joins = true;
    for (const int universe : universes)
      if (!_server->joinUdpMulticast(_subscription,
                                     phSacnMulticastAddress(universe),
                                     local.value_or(PhIpAddress()))) {
        close();
        why = local ? std::format("Cannot listen on the network of {}: is it "
                                  "this computer's address there?",
                                  local->toString())
                    : "Cannot listen to multicast: no network, or set "
                      "localAddress to this computer's address on the "
                      "lighting one.";
        return false;
      }
    return true;
  }

  std::string describe() const override { return _what; }
  bool streams() const override { return _live; }

  bool pump(std::chrono::milliseconds) override {
    std::this_thread::sleep_for(50ms);
    const PhDiagnostic status = _impl.look(_live);
    const auto now = Clock::now();
    if (_live)
      _joinedAt = now;
    else if (_joins && now - _joinedAt > kJoinAgain) {
      close();
      if (std::string why; !open(why)) {
        _status.error(why);
        return false;
      }
    }
    _status.report(status);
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
  bool _joins = false;
  bool _live = false;
  Clock::time_point _joinedAt; // or last heard something
};

class UsbInputDriver final : public PhDeviceResource::Driver {
public:
  UsbInputDriver(Impl &impl, PhStatus &status,
                 std::unique_ptr<PhDmxUsbPro::Widget> widget)
      : _impl(impl), _status(status), _widget(std::move(widget)) {}

  std::string describe() const override { return _widget->name(); }
  bool streams() const override { return _live; }

  bool pump(std::chrono::milliseconds) override {
    std::vector<PhDmxUsbPro::Message> messages;
    // As long as frames come it is asked again and again, so how it stands is
    // looked at by the clock.
    const auto end = Clock::now() + 50ms;
    for (auto now = Clock::now(); now < end; now = Clock::now()) {
      if (!_widget->read(messages, std::chrono::ceil<std::chrono::milliseconds>(
                                       end - now)))
        return false;
      for (const auto &message : messages)
        if (auto packet = PhDmxUsbPro::received(message))
          _impl.receive(std::move(*packet), _widget->name());
    }
    const PhDiagnostic status = _impl.look(_live);
    _status.report(_widget->isSilent()
                       ? PhDiagnostic::warning(_widget->whatIsSilent())
                       : status);
    return true;
  }

private:
  Impl &_impl;
  PhStatus &_status;
  std::unique_ptr<PhDmxUsbPro::Widget> _widget;
  bool _live = false;
};

} // namespace

PhDmxInputResource::PhDmxInputResource() : _impl(std::make_shared<Impl>()) {
  rebuild();
}

PhDmxInputResource::~PhDmxInputResource() { stopDriver(); }

std::string PhDmxInputResource::sensorNameOf(int universe) {
  return std::format("Universe {}", universe);
}

// The sensors for the universes as they are written now. One that was there
// stays, with what was heard of it.
void PhDmxInputResource::rebuild() {
  std::vector<std::shared_ptr<PhSensor>> sensors;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->problem.clear();
    std::map<int, Impl::Universe> next;
    for (const int number : phDmxReadUniverses(
             _impl->universesText, _impl->protocol, _impl->problem)) {
      if (auto known = _impl->universes.extract(number))
        next.insert(std::move(known));
      else
        next[number].sensor =
            std::make_shared<PhDmxSensor>(sensorNameOf(number), kHistory);
      sensors.push_back(next[number].sensor);
    }
    _impl->universes = std::move(next);
  }
  setSensors(std::move(sensors));
  restartDriver();
}

std::unique_ptr<PhDeviceResource::Driver>
PhDmxInputResource::openDriver(std::string &why) {
  std::string problem;
  bool usb = false;
  {
    std::lock_guard lock(_impl->mutex);
    problem = _impl->problem;
    usb = _impl->protocol == PhDmxProtocol::UsbPro;
    _impl->name = name();
    // Who was heard before may be gone, or count from elsewhere.
    for (auto &[number, universe] : _impl->universes)
      universe.merger.expire(Clock::time_point::max(), Clock::duration(0));
  }
  if (!problem.empty()) {
    statusReporter().info(problem);
    return nullptr;
  }
  if (usb)
    return openUsb(why);
  auto driver = std::make_unique<DmxInputDriver>(*_impl, statusReporter());
  if (!driver->open(why))
    return nullptr;
  return driver;
}

std::unique_ptr<PhDeviceResource::Driver>
PhDmxInputResource::openUsb(std::string &why) {
  std::string serialPort;
  PhDmxUsbPro::Opener opener;
  {
    std::lock_guard lock(_impl->mutex);
    serialPort = _impl->serialPort;
    opener = _impl->usbOpener;
  }
  if (serialPort.empty()) {
    statusReporter().info("Choose the serial port the DMX USB Pro is on.");
    return nullptr;
  }
  auto widget = PhDmxUsbPro::Widget::open(opener, serialPort, why);
  if (!widget)
    return nullptr;
  if (!widget->write(PhDmxUsbPro::listen())) {
    why = std::format("Cannot write to serial port {}.", serialPort);
    return nullptr;
  }
  return std::make_unique<UsbInputDriver>(*_impl, statusReporter(),
                                          std::move(widget));
}

PhDmxProtocol PhDmxInputResource::protocol() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->protocol;
}
void PhDmxInputResource::setProtocol(PhDmxProtocol protocol) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->protocol == protocol)
      return;
    _impl->protocol = protocol;
    _impl->universes.clear(); // the other protocol's
  }
  rebuild();
  notifyPropertyChanged("protocol");
  notifyPropertyChanged("isNetworked");
}
bool PhDmxInputResource::isNetworked() const {
  return protocol() != PhDmxProtocol::UsbPro;
}

std::string PhDmxInputResource::serialPort() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->serialPort;
}
void PhDmxInputResource::setSerialPort(const std::string &port) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->serialPort == port)
      return;
    _impl->serialPort = port;
  }
  restartDriver();
  notifyPropertyChanged("serialPort");
}

std::string PhDmxInputResource::universes() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->universesText;
}
void PhDmxInputResource::setUniverses(const std::string &universes) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->universesText == universes)
      return;
    _impl->universesText = universes;
  }
  rebuild();
  notifyPropertyChanged("universes");
}

std::string PhDmxInputResource::localAddress() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->localAddress;
}
void PhDmxInputResource::setLocalAddress(const std::string &address) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->localAddress == address)
      return;
    _impl->localAddress = address;
  }
  restartDriver();
  notifyPropertyChanged("localAddress");
}

bool PhDmxInputResource::holdLast() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->holdLast;
}
void PhDmxInputResource::setHoldLast(bool hold) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->holdLast == hold)
      return;
    _impl->holdLast = hold;
    for (auto &[number, universe] : _impl->universes)
      if (universe.sequence > 0 && !universe.merger.isLive())
        _impl->publish(number, universe);
  }
  notifyPropertyChanged("holdLast");
}

float PhDmxInputResource::channel(int universe, int address) const {
  std::lock_guard lock(_impl->mutex);
  const auto it = _impl->universes.find(universe);
  if (it == _impl->universes.end() || it->second.sequence == 0 || address < 1 ||
      address > kPhDmxChannels)
    return std::numeric_limits<float>::quiet_NaN();
  return static_cast<float>(
             it->second.shown[static_cast<size_t>(address - 1)]) /
         255.0f;
}

void PhDmxInputResource::setPort(int port) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->port = port;
  }
  restartDriver();
}

void PhDmxInputResource::setUsbOpener(PhDmxUsbPro::Opener opener) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->usbOpener = std::move(opener);
  }
  restartDriver();
}

void PhDmxInputResource::setNetworkServer(PhNetworkServer *server) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->injected = server;
  }
  restartDriver();
}

PH_REGISTRATION {
  using R = PhDmxInputResource;
  PhType<R>("DmxInputResource")
      .module("DMX")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "adjustments")
      .typeMeta(PhMeta::Label, "DMX Input")
      .property("protocol", &R::protocol, &R::setProtocol)
      .meta(PhMeta::Description,
            "What the console sends: sACN (E1.31) or Art-Net on the network, "
            "or DMX itself into a DMX USB Pro. sACN's universes begin at 1, "
            "Art-Net's at 0.")
      .readOnlyProperty("isNetworked", &R::isNetworked)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("serialPort", &R::serialPort, &R::setSerialPort)
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::EditorVisibleWhen, "protocol")
      .meta(PhMeta::EditorVisibleEquals, PhDmxProtocol::UsbPro)
      .meta(PhMeta::Description,
            "Where the ENTTEC DMX USB Pro is, or one that speaks as it does.")
      .property("universes", &R::universes, &R::setUniverses)
      .meta(PhMeta::Description,
            "The universes to listen to, such as 1-4, 7. Each is a sensor of "
            "this asset. A DMX USB Pro hears one, by any number.")
      .property("localAddress", &R::localAddress, &R::setLocalAddress)
      .meta(PhMeta::EditorVisibleWhen, "isNetworked")
      .meta(PhMeta::Description,
            "This computer's address on the lighting network, such as "
            "10.0.0.2, when it is on several networks. Empty lets the system "
            "choose.")
      .property("holdLast", &R::holdLast, &R::setHoldLast)
      .meta(PhMeta::Description,
            "Whether a universe nobody sends any more stays as it was. Off, "
            "it goes to 0.")
      .method("channel", &R::channel)
      .params({"universe", "address"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "A channel as it is now, 0 to 1: its universe and its address, 1 "
            "to 512. NaN before the universe was heard.");
}
