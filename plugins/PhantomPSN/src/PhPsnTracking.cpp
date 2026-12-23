#include "PhPsnTracking.hpp"

#include <algorithm>
#include <format>

namespace {

// A packet this much older than the newest came late; one older still is from
// a server that was started again.
constexpr uint64_t kLateUs = 1'000'000;

} // namespace

void PhPsnTracking::setServer(const std::string &server) {
  if (_wanted == server)
    return;
  _wanted = server;
  letGo();
}

void PhPsnTracking::reset() {
  letGo();
  _servers.clear();
  _heardNs = 0;
}

void PhPsnTracking::letGo() {
  _following.clear();
  _trackers.clear();
  _updated.clear();
  _clock.reset();
  _frame = {};
}

const PhPsnTracking::Server *
PhPsnTracking::namesOf(const std::string &key) const {
  const auto it = _servers.find(key);
  if (it == _servers.end())
    return nullptr;
  if (!it->second.system.empty() || !it->second.names.empty())
    return &it->second;
  for (const auto &[other, server] : _servers)
    if (!server.sendsData && server.address == it->second.address &&
        (!server.system.empty() || !server.names.empty()))
      return &server;
  return &it->second;
}

std::string PhPsnTracking::nameOf(const std::string &key) const {
  const Server *server = namesOf(key);
  if (!server)
    return {};
  return server->system.empty()
             ? server->address
             : std::format("'{}' ({})", server->system, server->address);
}

bool PhPsnTracking::isWanted(const std::string &key) const {
  if (_wanted.empty())
    return true;
  const Server *server = namesOf(key);
  return server && (server->address == _wanted || server->system == _wanted);
}

std::string PhPsnTracking::following() const { return nameOf(_following); }

std::string PhPsnTracking::others() const {
  std::string text;
  for (const auto &[key, server] : _servers)
    if (key != _following && server.sendsData)
      text += (text.empty() ? "" : ", ") + nameOf(key);
  return text;
}

std::string PhPsnTracking::old() const {
  for (const auto &[key, server] : _servers)
    if (server.isOld)
      return server.address;
  return {};
}

const PhPsnTracked *PhPsnTracking::find(const PhPsnTrackerKey &key) const {
  if (key.id >= 0) {
    const auto it = _trackers.find(key.id);
    return it == _trackers.end() ? nullptr : &it->second;
  }
  for (const auto &[id, tracker] : _trackers)
    if (key.isFor(id, tracker.name))
      return &tracker;
  return nullptr;
}

void PhPsnTracking::applyNames() {
  const Server *server = namesOf(_following);
  if (!server)
    return;
  for (auto &[id, tracker] : _trackers)
    if (const auto it = server->names.find(id); it != server->names.end())
      tracker.name = it->second;
}

void PhPsnTracking::apply(int64_t nowNs) {
  const int64_t timeNs = _clock.note(nowNs);
  _updated.clear();
  for (const auto &[said, sentUs] : _frame.trackers) {
    auto &tracker = _trackers[said.id];
    if (tracker.firstNs == 0)
      tracker.firstNs = nowNs;
    tracker.id = said.id;
    tracker.heardNs = nowNs;
    // Where one that is not seen is said to be means nothing.
    tracker.tracked =
        said.validity.value_or(1.0f) > 0.0f && said.position.has_value();
    if (!tracker.tracked)
      continue;
    tracker.position = *said.position;
    tracker.velocity = said.velocity.value_or(PhVector3f::Zero());
    tracker.hasVelocity = said.velocity.has_value();
    tracker.rotation = said.orientation ? phPsnRotation(*said.orientation)
                                        : PhQuaternionf::Identity();
    tracker.timeNs = timeNs;
    tracker.deviceTimeNs =
        static_cast<int64_t>(said.timestampUs.value_or(sentUs)) * 1000;
    _updated.push_back(said.id);
  }
  _frame.trackers.clear();
  applyNames();
}

bool PhPsnTracking::takeFrame(PhPsnPacket packet, int64_t nowNs) {
  const uint64_t sentUs = packet.header.timestampUs;
  const std::pair<uint64_t, int> part(
      sentUs, packet.trackers.empty() ? -1 : packet.trackers.front().id);
  const bool same = packet.header.frameId == _frame.id;
  if (same && std::ranges::find(_frame.parts, part) != _frame.parts.end())
    return false; // it came by another network too
  bool applied = false;
  if (!same || _frame.got >= _frame.packets) {
    if (!same && sentUs < _frame.timestampUs &&
        _frame.timestampUs - sentUs < kLateUs)
      return false; // overtaken by the frame after it
    // One that lost a packet is as good as it gets.
    if (!_frame.trackers.empty()) {
      apply(nowNs);
      applied = true;
    }
    _frame = {};
    _frame.id = packet.header.frameId;
    _frame.packets = packet.header.packets;
  }
  ++_frame.got;
  _frame.timestampUs = std::max(_frame.timestampUs, sentUs);
  _frame.parts.push_back(part);
  for (auto &tracker : packet.trackers)
    _frame.trackers.emplace_back(std::move(tracker), sentUs);
  if (_frame.got < _frame.packets)
    return applied;
  const auto before = std::exchange(_updated, {});
  apply(nowNs);
  if (applied) // what the broken one before it brought is news as well
    for (const int id : before)
      if (std::ranges::find(_updated, id) == _updated.end())
        _updated.push_back(id);
  return true;
}

bool PhPsnTracking::take(std::string_view datagram, const PhEndpoint &from,
                         int64_t nowNs) {
  auto packet = phPsnRead(datagram);
  if (!packet)
    return false;
  _heardNs = nowNs;
  const std::string key = from.toString();
  auto &server = _servers[key];
  server.address = from.address().toString();
  server.heardNs = nowNs;
  // The high version is what two have to agree on.
  server.isOld = packet->header.versionHigh != 2;
  if (server.isOld)
    return false;
  if (packet->kind == PhPsnPacket::Kind::Info) {
    if (!packet->system.empty())
      server.system = packet->system;
    for (auto &[id, name] : packet->names)
      server.names[id] = std::move(name);
    applyNames();
    return false;
  }
  server.sendsData = true;
  if (_following.empty() && isWanted(key))
    _following = key;
  return key == _following && takeFrame(std::move(*packet), nowNs);
}

bool PhPsnTracking::expire(int64_t nowNs) {
  std::erase_if(_servers, [&](const auto &entry) {
    // Names come once a second.
    return entry.first != _following &&
           nowNs - entry.second.heardNs > 3 * kQuietNs;
  });
  bool changed = false;
  for (auto &[id, tracker] : _trackers)
    if (tracker.tracked && nowNs - tracker.heardNs > kLostNs) {
      tracker.tracked = false;
      changed = true;
    }
  changed |= std::erase_if(_trackers, [&](const auto &entry) {
               return nowNs - entry.second.heardNs > kForgottenNs;
             }) > 0;
  if (const auto it = _servers.find(_following);
      it != _servers.end() && nowNs - it->second.heardNs > kQuietNs) {
    // Whoever comes back may be another, or count from elsewhere.
    changed |= !_trackers.empty();
    letGo();
    _servers.erase(it);
  }
  return changed;
}
