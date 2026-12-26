#include "PhRttrpmTracking.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <limits>

namespace {

// A packet numbered this much lower than the last came late; one lower still is
// from a system that was started again.
constexpr uint32_t kLate = 1000;
// So is one whose packets are all late.
constexpr int kMostLate = 20;
// More names than any system follows: somebody sends nonsense.
constexpr size_t kMostNames = 4096;

std::optional<int> numberIn(const std::string &name) {
  int value = 0;
  const char *end = name.data() + name.size();
  const auto read = std::from_chars(name.data(), end, value);
  return read.ec == std::errc() && read.ptr == end && value >= 0
             ? std::optional(value)
             : std::nullopt;
}

} // namespace

void PhRttrpmTracking::setServer(const std::string &address) {
  if (_wanted == address)
    return;
  _wanted = address;
  letGo();
}

void PhRttrpmTracking::reset() {
  letGo();
  _senders.clear();
  _numbers.clear();
  _heardNs = 0;
}

void PhRttrpmTracking::letGo() {
  _following.clear();
  _packet.reset();
  _late = 0;
  _trackables.clear();
  _points.clear();
  _updated.clear();
  _clock.reset();
}

std::string PhRttrpmTracking::others() const {
  std::string text;
  for (const auto &[address, sender] : _senders)
    if (address != _following && sender.kind == PhRttrpmPacket::Kind::Motion)
      text += (text.empty() ? "" : ", ") + address;
  return text;
}

std::string PhRttrpmTracking::anyOf(PhRttrpmPacket::Kind kind) const {
  for (const auto &[address, sender] : _senders)
    if (sender.kind == kind)
      return address;
  return {};
}
std::string PhRttrpmTracking::lighting() const {
  return anyOf(PhRttrpmPacket::Kind::Lighting);
}
std::string PhRttrpmTracking::foreign() const {
  return anyOf(PhRttrpmPacket::Kind::Foreign);
}

const PhRttrpmTracked *PhRttrpmTracking::find(const std::string &name) const {
  if (const auto it = _trackables.find(name); it != _trackables.end())
    return &it->second;
  const auto it = _points.find(name);
  return it == _points.end() ? nullptr : &it->second;
}

int PhRttrpmTracking::numberFor(const std::string &name) {
  if (const auto it = _numbers.find(name); it != _numbers.end())
    return it->second;
  const auto isTaken = [&](int number) {
    return std::ranges::any_of(
        _numbers, [&](const auto &each) { return each.second == number; });
  };
  int number = numberIn(name).value_or(1);
  while (isTaken(number))
    number = number == std::numeric_limits<int>::max() ? 1 : number + 1;
  return _numbers[name] = number;
}

PhRttrpmTracked &
PhRttrpmTracking::entry(std::map<std::string, PhRttrpmTracked> &in,
                        const std::string &name, int id, int64_t nowNs) {
  PhRttrpmTracked &tracked = in[name];
  if (tracked.firstNs == 0)
    tracked.firstNs = nowNs;
  tracked.id = id;
  tracked.name = name;
  tracked.heardNs = nowNs;
  return tracked;
}

void PhRttrpmTracking::apply(const PhRttrpmTrackable &said, int64_t nowNs,
                             int64_t timeNs) {
  if (said.name.empty() ||
      (_numbers.size() >= kMostNames && !_numbers.contains(said.name)))
    return;
  // Measured too long ago to be where it is.
  const auto isOld = [](const std::optional<int> &latencyMs) {
    return latencyMs.value_or(0) >= kLostNs / 1'000'000;
  };
  const int id = numberFor(said.name);

  // Points the packet has, and where they are taken together: a trackable whose
  // own place is not sent is in the middle of them.
  PhVector3d middle = PhVector3d::Zero(), speed = PhVector3d::Zero();
  int seen = 0, moving = 0;
  std::optional<int> latency = said.latencyMs;
  for (const PhRttrpmPoint &point : said.points) {
    const std::string name = std::format("{}:{}", said.name, point.index);
    PhRttrpmTracked &tracked = entry(_points, name, id, nowNs);
    tracked.tracked = point.position && !isOld(point.latencyMs);
    if (!tracked.tracked)
      continue;
    tracked.position = _space.place(*point.position);
    tracked.hasVelocity = point.velocity.has_value();
    tracked.velocity =
        _space.place(point.velocity.value_or(PhVector3d::Zero()));
    tracked.timeNs = timeNs - point.latencyMs.value_or(0) * int64_t{1'000'000};
    _updated.push_back(name);
    middle += *point.position;
    ++seen;
    if (point.velocity) {
      speed += *point.velocity;
      ++moving;
    }
    if (!said.position)
      latency = std::max(latency.value_or(0), point.latencyMs.value_or(0));
  }

  PhRttrpmTracked &tracked = entry(_trackables, said.name, id, nowNs);
  tracked.tracked =
      (said.position && !isOld(said.latencyMs)) || (!said.position && seen > 0);
  if (!tracked.tracked)
    return;
  tracked.position = _space.place(
      said.position ? *said.position : PhVector3d(middle / double(seen)));
  tracked.hasVelocity = said.velocity || moving > 0;
  tracked.velocity = said.velocity ? _space.place(*said.velocity)
                     : moving > 0
                         ? _space.place(PhVector3d(speed / double(moving)))
                         : PhVector3f::Zero();
  tracked.rotation =
      said.rotation ? _space.turn(*said.rotation) : PhQuaternionf::Identity();
  tracked.zones = said.zones;
  tracked.timeNs = timeNs - latency.value_or(0) * int64_t{1'000'000};
  _updated.push_back(said.name);
}

bool PhRttrpmTracking::take(std::string_view datagram, const PhEndpoint &from,
                            int64_t nowNs) {
  const auto packet = phRttrpmRead(datagram);
  if (!packet)
    return false;
  _heardNs = nowNs;
  const std::string address = from.address().toString();
  Sender &sender = _senders[address];
  // One system may send both; what is read counts.
  if (packet->kind == PhRttrpmPacket::Kind::Motion || sender.heardNs == 0)
    sender.kind = packet->kind;
  sender.heardNs = nowNs;
  if (packet->kind != PhRttrpmPacket::Kind::Motion)
    return false;
  if (_following.empty() && (_wanted.empty() || _wanted == address))
    _following = address;
  if (address != _following)
    return false;
  // Twice, by two networks, or overtaken by the one after it.
  if (_packet && *_packet - packet->id < kLate && ++_late < kMostLate)
    return false;
  _late = 0;
  _packet = packet->id;
  _updated.clear();
  const int64_t timeNs = _clock.note(nowNs);
  for (const PhRttrpmTrackable &trackable : packet->trackables)
    apply(trackable, nowNs, timeNs);
  return !packet->trackables.empty();
}

bool PhRttrpmTracking::expire(int64_t nowNs) {
  std::erase_if(_senders, [&](const auto &entry) {
    return entry.first != _following && nowNs - entry.second.heardNs > kQuietNs;
  });
  bool changed = false;
  for (auto *each : {&_trackables, &_points}) {
    for (auto &[name, tracked] : *each)
      if (tracked.tracked && nowNs - tracked.heardNs > kLostNs) {
        tracked.tracked = false;
        changed = true;
      }
    changed |= std::erase_if(*each, [&](const auto &entry) {
                 return nowNs - entry.second.heardNs > kForgottenNs;
               }) > 0;
  }
  if (const auto it = _senders.find(_following);
      it != _senders.end() && nowNs - it->second.heardNs > kQuietNs) {
    changed |= !_trackables.empty();
    letGo();
    _senders.erase(it);
  }
  return changed;
}
