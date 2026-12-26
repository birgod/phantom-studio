#include "PhDmxOutputResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <network/PhArtNet.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhUdpSocket.hpp>
#include <reflection/PhReflection.hpp>
#include "PhDmxGdtfResource.hpp"
#include "PhDmxInputResource.hpp"
#include "PhDmxTransmitter.hpp"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <condition_variable>
#include <format>
#include <map>
#include <mutex>
#include <random>
#include <thread>

namespace {

using Clock = PhDeviceResource::Clock;

// Packets in a row that could not be sent: one is a network that was busy, a
// few are one that is not there, and after more the socket is opened again.
constexpr int kFailing = 3;
constexpr int kMostFailures = 10;
// How often a source is looked at, which tells nobody when it has something.
constexpr auto kLook = std::chrono::milliseconds(2);
// A console sends its universes one after the other: they go on together once
// it pauses, or after this long.
constexpr auto kGather = std::chrono::milliseconds(8);

// Made for each asset object and not saved: two computers that run one project
// (a show and its backup) are two sources.
std::array<uint8_t, 16> randomId() {
  std::random_device random;
  std::array<uint8_t, 16> id{};
  for (auto &byte : id)
    byte = static_cast<uint8_t>(random());
  id[6] = (id[6] & 0x0F) | 0x40; // a UUID, version 4
  id[8] = (id[8] & 0x3F) | 0x80;
  return id;
}

// "1-3, 7"
std::string rangesOf(const PhDmxLevels &levels) {
  std::string text;
  for (auto it = levels.begin(); it != levels.end();) {
    const int first = it->first;
    int last = first;
    while (++it != levels.end() && it->first == last + 1)
      last = it->first;
    text += text.empty() ? "" : ", ";
    text += first == last ? std::to_string(first)
                          : std::format("{}-{}", first, last);
  }
  return text;
}

} // namespace

struct PhDmxOutputResource::Impl {
  // A fixture's channel and what commands it.
  struct Channel {
    int universe = 0;
    std::vector<int> indices; // in the universe, from 0; coarse first
    double idle = 0.0;
    std::shared_ptr<PhActuator> actuator; // null: it stays idle
  };
  struct Written {
    PhDmxUniverse levels{};
    std::bitset<kPhDmxChannels> used;
  };

  mutable std::mutex mutex;
  std::condition_variable wake;
  bool changed = false; // since the driver last looked

  PhDmxProtocol protocol = PhDmxProtocol::Sacn;
  std::string host;
  std::string localAddress;
  std::string serialPort;
  int universe = 1; // the one of the USB interface
  PhDmxUsbPro::Opener usbOpener;
  std::vector<PhDmxFixtureType> types;
  // The files of those, and what tells when one is another.
  std::vector<std::pair<std::shared_ptr<PhDmxGdtfResource>,
                        PhSignal<PhResourceChangedEvent>::ConnectionId>>
      files;
  std::string fixtures;
  float rate = 40.0f;
  int priority = 100;
  PhDmxOnStop onStop = PhDmxOnStop::Idle;
  int port = 0;
  std::string name;

  std::vector<Channel> channels;
  std::map<int, Written> written;
  std::shared_ptr<PhSensorSourceResource> source;
  std::string patch;
  std::string problem; // the first of the list's, for the status
  size_t problems = 0;
  const std::array<uint8_t, 16> id = randomId();

  void touch() {
    {
      std::lock_guard lock(mutex);
      changed = true;
    }
    wake.notify_all();
  }

  std::vector<std::shared_ptr<PhDmxSensor>> sourceSensors() const {
    std::shared_ptr<PhSensorSourceResource> from;
    {
      std::lock_guard lock(mutex);
      from = source;
    }
    std::vector<std::shared_ptr<PhDmxSensor>> found;
    if (from)
      for (const auto &sensor : from->sensors())
        if (auto dmx = phSensorCast<PhDmxSensor>(sensor))
          found.push_back(std::move(dmx));
    return found;
  }
  // Another one once the source has said anything.
  uint64_t heard() const {
    uint64_t count = 0;
    for (const auto &sensor : sourceSensors())
      count += sensor->frameCount();
    return count;
  }

  // With `idle`, as if nothing were commanded, written or heard.
  PhDmxLevels levels(bool idle = false) const {
    PhDmxLevels passed;
    for (const auto &sensor : sourceSensors())
      if (const auto frame = sensor->latest())
        passed[frame->universe] = idle ? PhDmxUniverse{} : frame->levels;
    std::lock_guard lock(mutex);
    PhDmxLevels out;
    const auto isUniverse = [&](int universe) {
      return universe >= phDmxFirstUniverse(protocol) &&
             universe <= phDmxLastUniverse(protocol);
    };
    std::erase_if(passed,
                  [&](const auto &each) { return !isUniverse(each.first); });
    out = passed;
    for (const auto &[universe, block] : written)
      if (isUniverse(universe)) {
        PhDmxUniverse &to = out[universe];
        for (size_t i = 0; !idle && i < to.size(); ++i)
          if (block.used[i])
            to[i] = block.levels[i];
      }
    for (const Channel &c : channels) {
      if (!isUniverse(c.universe))
        continue;
      const bool isCommanded = !idle && c.actuator && c.actuator->hasTarget();
      if (!isCommanded && !idle && passed.contains(c.universe))
        continue; // the source's
      const double level = isCommanded ? c.actuator->target() : c.idle;
      PhDmxUniverse &to = out[c.universe];
      const size_t size = c.indices.size();
      const auto most = static_cast<double>((uint64_t{1} << (8 * size)) - 1);
      const auto value = static_cast<uint64_t>(
          std::llround(std::clamp(level, 0.0, 1.0) * most));
      for (size_t i = 0; i < size; ++i)
        to[c.indices[i]] =
            static_cast<uint8_t>(value >> (8 * (size - 1 - i)) & 0xFF);
    }
    return out;
  }
};

namespace {

// Sends for as long as it lives, on the device's thread. How it gets out is a
// derived one's, which calls finish() as it goes.
class OutputDriver : public PhDeviceResource::Driver {
public:
  OutputDriver(PhDmxOutputResource::Impl &impl, PhStatus &status,
               PhDmxTransmitter::Settings settings)
      : _impl(impl), _status(status), _transmitter(std::move(settings)) {}

  bool pump(std::chrono::milliseconds budget) override {
    const auto end = Clock::now() + budget;
    PhSacnSource source;
    float rate = 0.0f;
    // Released actuators say nothing, so it looks again each turn anyway.
    waitUntil(std::min(end, _transmitter.nextDue()));
    if (const auto frame = _transmitter.nextFrame(); frame > Clock::now()) {
      std::this_thread::sleep_until(std::min(end, frame));
      if (frame > end)
        return true;
      gather(); // it may be in the middle of its next
    }
    {
      // Only now: what changed while it waited goes with this frame.
      std::lock_guard lock(_impl.mutex);
      _impl.changed = false;
      source = {_impl.id, sourceName(_impl.name), _impl.priority};
      rate = _impl.rate;
    }
    _transmitter.setSource(source);
    _transmitter.setRate(rate);
    const PhDmxLevels levels = _impl.levels();
    _transmitter.step(Clock::now(), carried(levels), sender());
    if (!isThere())
      return false;
    if (_failures >= kFailing)
      _status.error(
          std::format("Cannot send {}: is the network there?", describe()));
    else
      _status.report(how(levels));
    return _failures < kMostFailures;
  }

  static std::string sourceName(const std::string &asset) {
    return asset.empty() ? "Phantom Studio" : "Phantom Studio - " + asset;
  }

protected:
  virtual bool send(int universe, const std::string &packet) = 0;
  // describe(), as "Sending ..." goes on.
  virtual std::string way() const = 0;
  // What of the levels goes this way.
  virtual PhDmxLevels carried(const PhDmxLevels &levels) const {
    return levels;
  }
  virtual bool isThere() { return true; }
  // What is wrong with the way itself.
  virtual std::string trouble(const PhDmxLevels &levels) const {
    (void)levels;
    return {};
  }

  // What the lights are left with.
  void finish() {
    bool hold = false;
    {
      std::lock_guard lock(_impl.mutex);
      hold = _impl.onStop == PhDmxOnStop::Hold;
    }
    _transmitter.finish(carried(_impl.levels(!hold)), sender());
  }

  PhDmxOutputResource::Impl &_impl;

private:
  // Until then, or something changed or was heard.
  void waitUntil(Clock::time_point due) {
    for (bool isSourced = true; isSourced;) {
      {
        std::unique_lock lock(_impl.mutex);
        isSourced = _impl.source != nullptr;
        const auto until =
            isSourced ? std::min(due, Clock::now() + kLook) : due;
        if (_impl.wake.wait_until(lock, until, [&] { return _impl.changed; }))
          return;
      }
      if (gather() || Clock::now() >= due)
        return;
    }
  }

  // Whether the source has said something, and then all that it says at once.
  bool gather() {
    uint64_t heard = _impl.heard();
    if (heard == _heard)
      return false;
    const auto latest = Clock::now() + kGather;
    do {
      _heard = heard;
      std::this_thread::sleep_for(kLook);
      heard = _impl.heard();
    } while (heard != _heard && Clock::now() < latest);
    _heard = heard;
    return true;
  }

  // What is wrong with the source.
  std::string sourceTrouble() const {
    std::shared_ptr<PhSensorSourceResource> source;
    PhDmxProtocol protocol;
    bool isHeardHere = false; // what is sent comes back to this computer
    {
      std::lock_guard lock(_impl.mutex);
      source = _impl.source;
      protocol = _impl.protocol;
      isHeardHere = protocol != PhDmxProtocol::UsbPro && _impl.host.empty();
    }
    if (!source)
      return {};
    const auto sensors = _impl.sourceSensors();
    if (sensors.empty())
      return "The source has no DMX: choose a DMX Input, or a Sensor Playback "
             "of what one heard.";
    if (const auto *input =
            dynamic_cast<const PhDmxInputResource *>(source.get());
        input && isHeardHere && input->protocol() == protocol)
      return "The source hears what is sent here too, and its levels cannot "
             "go down again: send to a host, or with another protocol.";
    PhDmxLevels left;
    for (const auto &sensor : sensors)
      if (const auto frame = sensor->latest();
          frame && (frame->universe < phDmxFirstUniverse(protocol) ||
                    frame->universe > phDmxLastUniverse(protocol)))
        left[frame->universe];
    if (left.empty())
      return {};
    return std::format("Universe {} of the source is not sent: {} has {} to "
                       "{}.",
                       rangesOf(left), phDmxNameOf(protocol),
                       phDmxFirstUniverse(protocol),
                       phDmxLastUniverse(protocol));
  }

  PhDmxTransmitter::Send sender() {
    return [this](int universe, const std::string &packet) {
      _failures = send(universe, packet) ? 0 : _failures + 1;
    };
  }

  PhDiagnostic how(const PhDmxLevels &levels) const {
    std::string problem;
    size_t problems = 0;
    {
      std::lock_guard lock(_impl.mutex);
      problem = _impl.problem;
      problems = _impl.problems;
    }
    if (problems > 0)
      return PhDiagnostic::warning(
          problems == 1 ? std::format("Fixtures, {}.", problem)
                        : std::format("Fixtures, {} -- and {} more.", problem,
                                      problems - 1));
    if (const std::string wrong = trouble(levels); !wrong.empty())
      return PhDiagnostic::warning(wrong);
    if (const std::string wrong = sourceTrouble(); !wrong.empty())
      return PhDiagnostic::warning(wrong);
    if (levels.empty())
      return PhDiagnostic::info(
          "Nothing to send yet: list the fixtures, choose a source, or write "
          "to it with a DMX Send node.");
    return PhDiagnostic::ok(std::format("Sending universe{} {} {}.",
                                        levels.size() == 1 ? "" : "s",
                                        rangesOf(levels), way()));
  }

  PhStatus &_status;
  PhDmxTransmitter _transmitter;
  int _failures = 0;
  uint64_t _heard = 0; // of the source
};

class NetworkOutput final : public OutputDriver {
public:
  NetworkOutput(PhDmxOutputResource::Impl &impl, PhStatus &status,
                PhDmxTransmitter::Settings settings, bool everyone,
                PhEndpoint to, PhUdpSocket socket)
      : OutputDriver(impl, status, settings), _protocol(settings.protocol),
        _everyone(everyone), _to(std::move(to)), _socket(std::move(socket)) {}
  ~NetworkOutput() override { finish(); }

  std::string describe() const override {
    return std::format("{} to {}", phDmxNameOf(_protocol),
                       !_everyone ? _to.address().toString()
                       : _protocol == PhDmxProtocol::Sacn ? "multicast"
                                                          : "broadcast");
  }

protected:
  std::string way() const override { return "as " + describe(); }
  bool send(int universe, const std::string &packet) override {
    PhEndpoint to = _to;
    if (_everyone && _protocol == PhDmxProtocol::Sacn)
      to.setAddress(phSacnMulticastAddress(universe));
    return _socket.sendTo(packet.data(), packet.size(), to) ==
           static_cast<long>(packet.size());
  }

private:
  const PhDmxProtocol _protocol;
  const bool _everyone;
  const PhEndpoint _to;
  PhUdpSocket _socket;
};

class UsbOutput final : public OutputDriver {
public:
  UsbOutput(PhDmxOutputResource::Impl &impl, PhStatus &status,
            PhDmxTransmitter::Settings settings,
            std::unique_ptr<PhDmxUsbPro::Widget> widget)
      : OutputDriver(impl, status, std::move(settings)),
        _widget(std::move(widget)) {}
  ~UsbOutput() override { finish(); }

  std::string describe() const override { return _widget->name(); }

protected:
  std::string way() const override { return "to " + describe(); }
  bool send(int, const std::string &packet) override {
    _isThere = _isThere && _widget->write(packet);
    return _isThere;
  }
  // Its one universe, dark when nothing is in it: the interface goes on with
  // what it was last told.
  PhDmxLevels carried(const PhDmxLevels &levels) const override {
    const int universe = number();
    const auto found = levels.find(universe);
    return {
        {universe, found == levels.end() ? PhDmxUniverse{} : found->second}};
  }
  bool isThere() override {
    std::vector<PhDmxUsbPro::Message> said;
    return _isThere && _widget->read(said, std::chrono::milliseconds(0));
  }
  std::string trouble(const PhDmxLevels &levels) const override {
    if (_widget->isSilent())
      return _widget->whatIsSilent();
    PhDmxLevels others = levels;
    others.erase(number());
    if (others.empty())
      return {};
    return std::format("Sending universe {} {}; universe{} {} is not sent: it "
                       "has one socket.",
                       number(), way(), others.size() == 1 ? "" : "s",
                       rangesOf(others));
  }

private:
  int number() const {
    std::lock_guard lock(_impl.mutex);
    return _impl.universe;
  }

  std::unique_ptr<PhDmxUsbPro::Widget> _widget;
  bool _isThere = true;
};

} // namespace

PhDmxOutputResource::PhDmxOutputResource() : _impl(std::make_shared<Impl>()) {
  setFixtures("1.1 Light 1: Dimmer");
}

PhDmxOutputResource::~PhDmxOutputResource() {
  letGoOfTypes();
  stopDriver();
}

std::unique_ptr<PhDeviceResource::Driver>
PhDmxOutputResource::openDriver(std::string &why) {
  PhDmxTransmitter::Settings settings;
  std::string host;
  std::string local;
  int port = 0;
  bool usb = false;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->name = name();
    settings.protocol = _impl->protocol;
    settings.source = {_impl->id, OutputDriver::sourceName(_impl->name),
                       _impl->priority};
    settings.rate = _impl->rate;
    usb = settings.protocol == PhDmxProtocol::UsbPro;
    host = _impl->host;
    local = _impl->localAddress;
    port = _impl->port;
  }
  if (usb)
    return openUsb(why);
  const bool artNet = settings.protocol == PhDmxProtocol::ArtNet;
  if (port == 0)
    port = artNet ? kArtNetPort : kPhSacnPort;

  const bool everyone = host.empty();
  settings.discovery = everyone && !artNet;
  // For sACN's everyone, a placeholder: each universe has its own group.
  PhIpAddress to =
      everyone ? *PhIpAddress::fromString("255.255.255.255") : PhIpAddress();
  if (!everyone) {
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
  }

  PhUdpSocket socket;
  if (!socket.open(to.family())) {
    why = "No network socket could be opened.";
    return nullptr;
  }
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
    if (everyone && !artNet && !socket.setMulticastInterface(*from)) {
      why = std::format("Cannot multicast from {}.", local);
      return nullptr;
    }
  }
  // A subnet's own broadcast address may be given as the host, too.
  socket.setBroadcast(true);
  return std::make_unique<NetworkOutput>(
      *_impl, statusReporter(), std::move(settings), everyone,
      PhEndpoint(to, static_cast<uint16_t>(port)), std::move(socket));
}

std::unique_ptr<PhDeviceResource::Driver>
PhDmxOutputResource::openUsb(std::string &why) {
  PhDmxTransmitter::Settings settings;
  settings.protocol = PhDmxProtocol::UsbPro;
  std::string serialPort;
  PhDmxUsbPro::Opener opener;
  {
    std::lock_guard lock(_impl->mutex);
    settings.rate = _impl->rate;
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
  return std::make_unique<UsbOutput>(*_impl, statusReporter(),
                                     std::move(settings), std::move(widget));
}

void PhDmxOutputResource::onDisable() {
  PhDeviceResource::onDisable();
  // It is idle now, and is again when it is next used.
  if (onStop() == PhDmxOnStop::Idle)
    for (const auto &actuator : actuators())
      actuator->reset();
}

std::optional<PhDmxFixtureChannels>
PhDmxOutputResource::channelsOf(const std::string &type,
                                std::string &why) const {
  const auto types = fixtureTypes();
  const auto found = std::ranges::find(types, type, &PhDmxFixtureType::name);
  if (found == types.end()) {
    why = "no such fixture type";
    return std::nullopt;
  }
  const auto file = found->file.shared();
  if (!file) {
    why = "it has no file";
    return std::nullopt;
  }
  const auto fixture = file->fixture();
  if (fixture->modes.empty()) {
    why = "its file cannot be used, and says why";
    return std::nullopt;
  }
  const PhGdtfMode *mode = found->mode.empty() ? &fixture->modes.front()
                                               : fixture->find(found->mode);
  if (!mode) {
    std::string there;
    for (const PhGdtfMode &each : fixture->modes)
      there += (there.empty() ? "" : ", ") + each.name;
    why = std::format("it has no mode '{}', only {}", found->mode, there);
    return std::nullopt;
  }
  PhDmxFixtureChannels channels;
  channels.footprint = mode->footprint;
  for (const PhGdtfChannel &channel : mode->channels)
    if (!channel.name.empty() || channel.idle > 0.0)
      channels.channels.push_back(
          {channel.name, channel.bytes, false, channel.idle});
  return channels;
}

void PhDmxOutputResource::letGoOfTypes() {
  decltype(_impl->files) files;
  {
    std::lock_guard lock(_impl->mutex);
    files.swap(_impl->files);
  }
  for (const auto &[file, connection] : files)
    file->changed().disconnect(connection);
}

void PhDmxOutputResource::rebuild() {
  std::vector<std::string> problems;
  PhDmxProtocol protocol;
  std::string text;
  {
    std::lock_guard lock(_impl->mutex);
    protocol = _impl->protocol;
    text = _impl->fixtures;
  }
  const auto fixtures = phDmxParseFixtures(
      text, &problems, [this](const std::string &type, std::string &why) {
        return channelsOf(type, why);
      });

  // A channel still there keeps its actuator, and so what it was told and
  // whoever holds it.
  std::map<std::string, std::shared_ptr<PhActuator>> previous;
  for (const auto &actuator : actuators())
    previous[actuator->name()] = actuator;
  const std::weak_ptr<Impl> weak = _impl;
  std::vector<Impl::Channel> channels;
  std::vector<std::shared_ptr<PhActuator>> actuators;
  std::string patch;
  for (const PhDmxFixture &fixture : fixtures) {
    patch += std::format("{}.{}-{} {}\n", fixture.universe, fixture.address,
                         fixture.address + fixture.footprint - 1, fixture.name);
    if (fixture.universe < phDmxFirstUniverse(protocol) ||
        fixture.universe > phDmxLastUniverse(protocol))
      problems.push_back(std::format(
          "'{}' is in universe {}, and {} has {} to {}", fixture.name,
          fixture.universe, phDmxNameOf(protocol), phDmxFirstUniverse(protocol),
          phDmxLastUniverse(protocol)));
    for (const PhDmxChannel &channel : fixture.channels) {
      Impl::Channel to;
      to.universe = fixture.universe;
      for (const int byte : channel.bytes)
        to.indices.push_back(fixture.address - 1 + byte);
      to.idle = channel.idle;
      if (channel.name.empty()) {
        channels.push_back(std::move(to));
        continue;
      }
      const std::string name = fixture.name + "/" + channel.name;
      const auto type =
          channel.isSwitch ? PhActuatorType::Switch : PhActuatorType::Level;
      auto actuator = previous[name];
      if (!actuator || actuator->type() != type) {
        actuator = std::make_shared<PhActuator>(type, name);
        actuator->setHandler([weak](float) {
          if (const auto impl = weak.lock())
            impl->touch();
        });
      }
      to.actuator = actuator;
      channels.push_back(std::move(to));
      actuators.push_back(std::move(actuator));
    }
  }
  for (const auto &problem : problems) {
    patch += problem + "\n";
    PH_LOG_WARN("DMX: fixtures, {}", problem);
  }
  {
    std::lock_guard lock(_impl->mutex);
    _impl->channels = std::move(channels);
    _impl->patch = std::move(patch);
    _impl->problem = problems.empty() ? "" : problems.front();
    _impl->problems = problems.size();
  }
  setActuators(std::move(actuators));
  _impl->touch();
  notifyPropertyChanged("patch");
}

// ── Settings ───────────────────────────────────────────────────────────────

PhDmxProtocol PhDmxOutputResource::protocol() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->protocol;
}
void PhDmxOutputResource::setProtocol(PhDmxProtocol protocol) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->protocol == protocol)
      return;
    _impl->protocol = protocol;
  }
  rebuild(); // the universes it may use are others
  restartDriver();
  notifyPropertyChanged("protocol");
  notifyPropertyChanged("isNetworked");
}
bool PhDmxOutputResource::isNetworked() const {
  return protocol() != PhDmxProtocol::UsbPro;
}

std::string PhDmxOutputResource::host() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->host;
}
void PhDmxOutputResource::setHost(const std::string &host) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->host == host)
      return;
    _impl->host = host;
  }
  restartDriver();
  notifyPropertyChanged("host");
}

std::string PhDmxOutputResource::localAddress() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->localAddress;
}
void PhDmxOutputResource::setLocalAddress(const std::string &address) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->localAddress == address)
      return;
    _impl->localAddress = address;
  }
  restartDriver();
  notifyPropertyChanged("localAddress");
}

std::string PhDmxOutputResource::serialPort() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->serialPort;
}
void PhDmxOutputResource::setSerialPort(const std::string &port) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->serialPort == port)
      return;
    _impl->serialPort = port;
  }
  restartDriver();
  notifyPropertyChanged("serialPort");
}

int PhDmxOutputResource::universe() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->universe;
}
void PhDmxOutputResource::setUniverse(int universe) {
  universe = std::clamp(universe, phDmxFirstUniverse(PhDmxProtocol::UsbPro),
                        phDmxLastUniverse(PhDmxProtocol::UsbPro));
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->universe == universe)
      return;
    _impl->universe = universe;
  }
  _impl->touch();
  notifyPropertyChanged("universe");
}

std::string PhDmxFixtureType::modeOptions() const {
  const auto from = file.shared();
  return from ? from->modeOptions() : std::string();
}
bool PhDmxFixtureType::operator==(const PhDmxFixtureType &other) const {
  return name == other.name && file.get() == other.file.get() &&
         mode == other.mode;
}

std::vector<PhDmxFixtureType> PhDmxOutputResource::fixtureTypes() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->types;
}
void PhDmxOutputResource::setFixtureTypes(
    const std::vector<PhDmxFixtureType> &types) {
  if (fixtureTypes() == types)
    return;
  letGoOfTypes();
  decltype(_impl->files) files;
  for (const PhDmxFixtureType &type : types)
    if (auto file = type.file.shared();
        file && std::ranges::none_of(files, [&](const auto &known) {
          return known.first == file;
        })) {
      file->load();
      const auto connection =
          file->changed().connect([this](const PhResourceChangedEvent &event) {
            if (event.status == PhResourceStatus::Ready)
              rebuild();
          });
      files.emplace_back(std::move(file), connection);
    }
  {
    std::lock_guard lock(_impl->mutex);
    _impl->types = types;
    _impl->files = std::move(files);
  }
  rebuild();
  notifyPropertyChanged("fixtureTypes");
}

std::string PhDmxOutputResource::fixtures() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->fixtures;
}
void PhDmxOutputResource::setFixtures(const std::string &fixtures) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->fixtures == fixtures)
      return;
    _impl->fixtures = fixtures;
  }
  rebuild();
  notifyPropertyChanged("fixtures");
}

std::string PhDmxOutputResource::patch() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->patch;
}

float PhDmxOutputResource::rate() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->rate;
}
void PhDmxOutputResource::setRate(float rate) {
  rate = std::isfinite(rate) ? std::clamp(rate, 1.0f, 44.0f) : 40.0f;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->rate == rate)
      return;
    _impl->rate = rate;
  }
  notifyPropertyChanged("rate");
}

int PhDmxOutputResource::priority() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->priority;
}
void PhDmxOutputResource::setPriority(int priority) {
  priority = std::clamp(priority, 0, 200);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->priority == priority)
      return;
    _impl->priority = priority;
  }
  notifyPropertyChanged("priority");
}

PhDmxOnStop PhDmxOutputResource::onStop() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->onStop;
}
void PhDmxOutputResource::setOnStop(PhDmxOnStop onStop) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->onStop == onStop)
      return;
    _impl->onStop = onStop;
  }
  notifyPropertyChanged("onStop");
}

PhRef<PhSensorSourceResource> PhDmxOutputResource::source() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->source;
}
void PhDmxOutputResource::setSource(PhRef<PhSensorSourceResource> source) {
  auto next = source.shared();
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->source == next)
      return;
    // The old one goes once nothing is locked.
    _impl->source.swap(next);
  }
  _impl->touch();
  notifyPropertyChanged("source");
}

void PhDmxOutputResource::setPort(int port) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->port = port;
  }
  restartDriver();
}

void PhDmxOutputResource::setUsbOpener(PhDmxUsbPro::Opener opener) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->usbOpener = std::move(opener);
  }
  restartDriver();
}

// ── Levels as they are ─────────────────────────────────────────────────────

void PhDmxOutputResource::write(int universe, int address,
                                const std::vector<uint8_t> &levels) {
  if (address < 1 || address > kPhDmxChannels || levels.empty())
    return;
  {
    std::lock_guard lock(_impl->mutex);
    auto &block = _impl->written[universe];
    const size_t from = static_cast<size_t>(address - 1);
    const size_t count = std::min(levels.size(), kPhDmxChannels - from);
    for (size_t i = 0; i < count; ++i) {
      block.levels[from + i] = levels[i];
      block.used.set(from + i);
    }
  }
  _impl->touch();
}

void PhDmxOutputResource::clear(int universe, int address, int count) {
  {
    std::lock_guard lock(_impl->mutex);
    const auto it = _impl->written.find(universe);
    if (it == _impl->written.end())
      return;
    const int from = std::max(address, 1) - 1;
    const int end = std::min(address - 1 + count, kPhDmxChannels);
    for (int i = from; i < end; ++i) {
      it->second.levels[i] = 0;
      it->second.used.reset(i);
    }
    if (it->second.used.none())
      _impl->written.erase(it);
  }
  _impl->touch();
}

bool PhDmxOutputResource::setChannel(int universe, int address, float level) {
  const PhDmxProtocol p = protocol();
  if (address < 1 || address > kPhDmxChannels ||
      universe < phDmxFirstUniverse(p) || universe > phDmxLastUniverse(p) ||
      std::isnan(level))
    return false;
  write(universe, address,
        {static_cast<uint8_t>(
            std::lround(std::clamp(level, 0.0f, 1.0f) * 255.0f))});
  return true;
}

void PhDmxOutputResource::clearChannels() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->written.clear();
  }
  _impl->touch();
}

PhDmxLevels PhDmxOutputResource::levels() const { return _impl->levels(); }

PH_REGISTRATION {
  PhEnum<PhDmxProtocol>("DmxProtocol")
      .module("DMX")
      .value("ArtNet", PhDmxProtocol::ArtNet)
      .value("Sacn", PhDmxProtocol::Sacn)
      .value("UsbPro", PhDmxProtocol::UsbPro);
  PhEnum<PhDmxOnStop>("DmxOnStop")
      .module("DMX")
      .value("Idle", PhDmxOnStop::Idle)
      .value("Hold", PhDmxOnStop::Hold);

  using T = PhDmxFixtureType;
  PhType<T>("DmxFixtureType")
      .module("DMX")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "A kind of fixture in the list of a DMX Output: the channels "
                "of a mode of a GDTF file.")
      .property("name", &T::name)
      .meta(PhMeta::Description,
            "What the list calls it, after an @: \"1.1 Wash x4: @Aura\".")
      .property("file", &T::file)
      .meta(PhMeta::Description, "The light's GDTF file, as an asset.")
      .property("mode", &T::mode)
      .meta(PhMeta::OptionsMethod, "modeOptions")
      .meta(PhMeta::Description,
            "The mode the light is set to. Empty is the file's first.")
      .method("modeOptions", &T::modeOptions);

  PhType<PhDmxOutputResource>("DmxOutputResource")
      .module("DMX")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "bulb")
      .typeMeta(PhMeta::Label, "DMX Output")
      .property("protocol", &PhDmxOutputResource::protocol,
                &PhDmxOutputResource::setProtocol)
      .meta(PhMeta::Description,
            "What the lights listen for: sACN (E1.31) or Art-Net on the "
            "network, or DMX itself out of a DMX USB Pro. sACN's universes "
            "begin at 1, Art-Net's at 0.")
      .readOnlyProperty("isNetworked", &PhDmxOutputResource::isNetworked)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("serialPort", &PhDmxOutputResource::serialPort,
                &PhDmxOutputResource::setSerialPort)
      .meta(PhMeta::Widget, "serialPort")
      .meta(PhMeta::EditorVisibleWhen, "protocol")
      .meta(PhMeta::EditorVisibleEquals, PhDmxProtocol::UsbPro)
      .meta(PhMeta::Description,
            "Where the ENTTEC DMX USB Pro is, or one that speaks as it does.")
      .property("universe", &PhDmxOutputResource::universe,
                &PhDmxOutputResource::setUniverse)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 63999)
      .meta(PhMeta::EditorVisibleWhen, "protocol")
      .meta(PhMeta::EditorVisibleEquals, PhDmxProtocol::UsbPro)
      .meta(PhMeta::Description,
            "Which universe of the fixtures comes out of it: it has one "
            "socket.")
      .property("host", &PhDmxOutputResource::host,
                &PhDmxOutputResource::setHost)
      .meta(PhMeta::EditorVisibleWhen, "isNetworked")
      .meta(PhMeta::Description,
            "Who to send to: a node's address or name. Empty sends to "
            "everyone, by multicast with sACN and by broadcast with Art-Net.")
      .property("localAddress", &PhDmxOutputResource::localAddress,
                &PhDmxOutputResource::setLocalAddress)
      .meta(PhMeta::EditorVisibleWhen, "isNetworked")
      .meta(PhMeta::Description,
            "This computer's address on the lighting network, such as "
            "10.0.0.2, when it is on several networks. Empty lets the system "
            "choose.")
      .property("fixtureTypes", &PhDmxOutputResource::fixtureTypes,
                &PhDmxOutputResource::setFixtureTypes)
      .meta(PhMeta::Widget, "records")
      .meta(PhMeta::Description,
            "Kinds of fixtures whose channels come from a GDTF file, for the "
            "list to name.")
      .property("fixtures", &PhDmxOutputResource::fixtures,
                &PhDmxOutputResource::setFixtures)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "One fixture a line: <universe>.<address> <name> [x<count>]: "
            "<channel> <channel> ... Each channel becomes an actuator called "
            "<fixture>/<channel>. Dimmer is one channel from 0 to 1; Pan:16 is "
            "a coarse and a fine one; Fog:switch is on or off; Shutter=1 is "
            "what it is while nothing commands it; _ is left alone. \"1.101 "
            "Par x8: Dimmer Red Green Blue\" is eight, Par 1 to Par 8. "
            "\"@Aura\" in place of the channels is those of that fixture "
            "type.")
      .readOnlyProperty("patch", &PhDmxOutputResource::patch)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The channels each fixture takes, and what is wrong in the list.")
      .property("source", &PhDmxOutputResource::source,
                &PhDmxOutputResource::setSource)
      .meta(PhMeta::Description,
            "A DMX Input, or a Sensor Playback of what one heard, whose "
            "universes are sent on as they are. A fixture's channel is the "
            "source's until something commands it.")
      .property("rate", &PhDmxOutputResource::rate,
                &PhDmxOutputResource::setRate)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Max, 44.0f)
      .meta(PhMeta::Description,
            "The most frames sent a second. 44 is as fast as DMX itself is; "
            "less helps an old fixture that flickers.")
      .property("priority", &PhDmxOutputResource::priority,
                &PhDmxOutputResource::setPriority)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 200)
      .meta(PhMeta::EditorVisibleWhen, "protocol")
      .meta(PhMeta::EditorVisibleEquals, PhDmxProtocol::Sacn)
      .meta(PhMeta::Description,
            "Of two that send the same universe, such as a console and this, "
            "the lights follow the higher.")
      .property("onStop", &PhDmxOutputResource::onStop,
                &PhDmxOutputResource::setOnStop)
      .meta(PhMeta::Description,
            "What the lights are told when nothing uses this any more. Idle: "
            "each channel's value while uncommanded, 0 unless the list says "
            "otherwise. Hold: the last look.")
      .method("setChannel", &PhDmxOutputResource::setChannel)
      .meta(PhMeta::Description,
            "Set a channel that is no fixture's: universe, address from 1, "
            "level from 0 to 1. It stays until clearChannels.")
      .method("clearChannels", &PhDmxOutputResource::clearChannels)
      .meta(PhMeta::Description,
            "Forget every level set by setChannel or a DMX Send node.");
}
