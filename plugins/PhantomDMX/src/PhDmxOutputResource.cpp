#include "PhDmxOutputResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <network/PhArtNet.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhUdpSocket.hpp>
#include <reflection/PhReflection.hpp>
#include "PhDmxFixtures.hpp"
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

const char *protocolName(PhDmxProtocol protocol) {
  return protocol == PhDmxProtocol::ArtNet ? "Art-Net" : "sACN";
}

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
    int index = 0; // in the universe, from 0
    bool fine = false;
    float idle = 0.0f;
    std::shared_ptr<PhActuator> actuator;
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
  std::string fixtures;
  float rate = 40.0f;
  int priority = 100;
  PhDmxOnStop onStop = PhDmxOnStop::Idle;
  int port = 0;
  std::string name;

  std::vector<Channel> channels;
  std::map<int, Written> written;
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

  // With `idle`, as if nothing were commanded or written.
  PhDmxLevels levels(bool idle = false) const {
    std::lock_guard lock(mutex);
    PhDmxLevels out;
    const auto isUniverse = [&](int universe) {
      return universe >= phDmxFirstUniverse(protocol) &&
             universe <= phDmxLastUniverse(protocol);
    };
    for (const auto &[universe, block] : written)
      if (isUniverse(universe))
        out[universe] = idle ? PhDmxUniverse{} : block.levels;
    for (const Channel &c : channels) {
      if (!isUniverse(c.universe))
        continue;
      const float level =
          !idle && c.actuator->hasTarget() ? c.actuator->target() : c.idle;
      PhDmxUniverse &to = out[c.universe];
      if (c.fine) {
        const long value = std::lround(level * 65535.0f);
        to[c.index] = static_cast<uint8_t>(value >> 8);
        to[c.index + 1] = static_cast<uint8_t>(value & 0xFF);
      } else {
        to[c.index] = static_cast<uint8_t>(std::lround(level * 255.0f));
      }
    }
    return out;
  }
};

namespace {

// Sends for as long as it lives, on the device's thread.
class OutputDriver final : public PhDeviceResource::Driver {
public:
  OutputDriver(PhDmxOutputResource::Impl &impl, PhStatus &status,
               PhDmxTransmitter::Settings settings, bool everyone,
               PhEndpoint to, PhUdpSocket socket)
      : _impl(impl), _status(status), _protocol(settings.protocol),
        _everyone(everyone), _to(std::move(to)), _socket(std::move(socket)),
        _transmitter(std::move(settings)) {}

  ~OutputDriver() override {
    bool hold = false;
    {
      std::lock_guard lock(_impl.mutex);
      hold = _impl.onStop == PhDmxOnStop::Hold;
    }
    _transmitter.finish(_impl.levels(!hold), sender());
  }

  std::string describe() const override {
    return std::format("{} to {}", protocolName(_protocol),
                       !_everyone ? _to.address().toString()
                       : _protocol == PhDmxProtocol::Sacn ? "multicast"
                                                          : "broadcast");
  }

  bool pump(std::chrono::milliseconds budget) override {
    const auto end = Clock::now() + budget;
    PhSacnSource source;
    float rate = 0.0f;
    {
      // Released actuators say nothing, so it looks again each turn anyway.
      std::unique_lock lock(_impl.mutex);
      _impl.wake.wait_until(lock, std::min(end, _transmitter.nextDue()),
                            [&] { return _impl.changed; });
    }
    if (const auto frame = _transmitter.nextFrame(); frame > Clock::now()) {
      std::this_thread::sleep_until(std::min(end, frame));
      if (frame > end)
        return true;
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
    _transmitter.step(Clock::now(), levels, sender());
    if (_failures >= kFailing)
      _status.error(
          std::format("Cannot send {}: is the network there?", describe()));
    else
      report(levels);
    return _failures < kMostFailures;
  }

  static std::string sourceName(const std::string &asset) {
    return asset.empty() ? "Phantom Studio" : "Phantom Studio - " + asset;
  }

private:
  PhDmxTransmitter::Send sender() {
    return [this](int universe, const std::string &packet) {
      PhEndpoint to = _to;
      if (_everyone && _protocol == PhDmxProtocol::Sacn)
        to.setAddress(phSacnMulticastAddress(universe));
      const bool sent = _socket.sendTo(packet.data(), packet.size(), to) ==
                        static_cast<long>(packet.size());
      _failures = sent ? 0 : _failures + 1;
    };
  }

  void report(const PhDmxLevels &levels) {
    std::string problem;
    size_t problems = 0;
    {
      std::lock_guard lock(_impl.mutex);
      problem = _impl.problem;
      problems = _impl.problems;
    }
    if (problems > 0) {
      _status.warning(problems == 1
                          ? std::format("Fixtures, {}.", problem)
                          : std::format("Fixtures, {} -- and {} more.", problem,
                                        problems - 1));
      return;
    }
    if (levels.empty()) {
      _status.info("Nothing to send yet: list the fixtures, or write to it "
                   "with a DMX Send node.");
      return;
    }
    _status.ok(std::format("Sending universe{} {} as {}.",
                           levels.size() == 1 ? "" : "s", rangesOf(levels),
                           describe()));
  }

  PhDmxOutputResource::Impl &_impl;
  PhStatus &_status;
  const PhDmxProtocol _protocol;
  const bool _everyone;
  const PhEndpoint _to;
  PhUdpSocket _socket;
  PhDmxTransmitter _transmitter;
  int _failures = 0;
};

} // namespace

PhDmxOutputResource::PhDmxOutputResource() : _impl(std::make_shared<Impl>()) {
  setFixtures("1.1 Light 1: Dimmer");
}

PhDmxOutputResource::~PhDmxOutputResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhDmxOutputResource::openDriver(std::string &why) {
  PhDmxTransmitter::Settings settings;
  std::string host;
  std::string local;
  int port = 0;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->name = name();
    settings.protocol = _impl->protocol;
    settings.source = {_impl->id, OutputDriver::sourceName(_impl->name),
                       _impl->priority};
    settings.rate = _impl->rate;
    host = _impl->host;
    local = _impl->localAddress;
    port = _impl->port;
  }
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
  return std::make_unique<OutputDriver>(
      *_impl, statusReporter(), std::move(settings), everyone,
      PhEndpoint(to, static_cast<uint16_t>(port)), std::move(socket));
}

void PhDmxOutputResource::onDisable() {
  PhDeviceResource::onDisable();
  // It is idle now, and is again when it is next used.
  if (onStop() == PhDmxOnStop::Idle)
    for (const auto &actuator : actuators())
      actuator->reset();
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
  const auto fixtures = phDmxParseFixtures(text, &problems);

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
          fixture.universe, protocolName(protocol),
          phDmxFirstUniverse(protocol), phDmxLastUniverse(protocol)));
    for (const PhDmxChannel &channel : fixture.channels) {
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
      channels.push_back({fixture.universe,
                          fixture.address - 1 + channel.offset, channel.fine,
                          channel.idle, actuator});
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

void PhDmxOutputResource::setPort(int port) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->port = port;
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
      .value("Sacn", PhDmxProtocol::Sacn);
  PhEnum<PhDmxOnStop>("DmxOnStop")
      .module("DMX")
      .value("Idle", PhDmxOnStop::Idle)
      .value("Hold", PhDmxOnStop::Hold);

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
            "What the lights listen for: sACN (E1.31) or Art-Net. sACN's "
            "universes begin at 1, Art-Net's at 0.")
      .property("host", &PhDmxOutputResource::host,
                &PhDmxOutputResource::setHost)
      .meta(PhMeta::Description,
            "Who to send to: a node's address or name. Empty sends to "
            "everyone, by multicast with sACN and by broadcast with Art-Net.")
      .property("localAddress", &PhDmxOutputResource::localAddress,
                &PhDmxOutputResource::setLocalAddress)
      .meta(PhMeta::Description,
            "This computer's address on the lighting network, such as "
            "10.0.0.2, when it is on several networks. Empty lets the system "
            "choose.")
      .property("fixtures", &PhDmxOutputResource::fixtures,
                &PhDmxOutputResource::setFixtures)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "One fixture a line: <universe>.<address> <name> [x<count>]: "
            "<channel> <channel> ... Each channel becomes an actuator called "
            "<fixture>/<channel>. Dimmer is one channel from 0 to 1; Pan:16 is "
            "a coarse and a fine one; Fog:switch is on or off; Shutter=1 is "
            "what it is while nothing commands it; _ is left alone. \"1.101 "
            "Par x8: Dimmer Red Green Blue\" is eight, Par 1 to Par 8.")
      .readOnlyProperty("patch", &PhDmxOutputResource::patch)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The channels each fixture takes, and what is wrong in the list.")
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
