#include "PhDmxMerger.hpp"

#include <algorithm>

namespace {
// More than a network of consoles has; whoever invents sources by the thousand
// is not listened to.
constexpr size_t kMostSources = 32;
} // namespace

bool PhDmxMerger::take(const PhDmxPacket &packet, Clock::time_point now) {
  const auto known = _sources.find(packet.source);
  if (known != _sources.end() && packet.sequence >= 0 &&
      known->second.sequence >= 0) {
    // One of the last twenty again, or late; further back, the source has
    // started over (E1.31, 6.7.2).
    const auto ahead =
        static_cast<int8_t>(packet.sequence - known->second.sequence);
    if (ahead <= 0 && ahead > -20)
      return false;
  }
  if (packet.last) {
    if (known == _sources.end())
      return false;
    _sources.erase(known);
    merge();
    return true;
  }
  if (known == _sources.end() && _sources.size() >= kMostSources)
    return false;
  Source &source = _sources[packet.source];
  source.name = packet.name;
  source.priority = packet.priority;
  source.sequence = packet.sequence;
  source.heard = now;
  source.levels = packet.levels;
  merge();
  return true;
}

bool PhDmxMerger::expire(Clock::time_point now, Clock::duration timeout) {
  if (std::erase_if(_sources, [&](const auto &entry) {
        return now - entry.second.heard > timeout;
      }) == 0)
    return false;
  merge();
  return true;
}

int PhDmxMerger::priority() const {
  int highest = 0;
  for (const auto &[id, source] : _sources)
    highest = std::max(highest, source.priority);
  return highest;
}

void PhDmxMerger::merge() {
  if (_sources.empty())
    return;
  const int counts = priority();
  _levels = {};
  for (const auto &[id, source] : _sources)
    if (source.priority == counts)
      std::transform(_levels.begin(), _levels.end(), source.levels.begin(),
                     _levels.begin(),
                     [](uint8_t a, uint8_t b) { return std::max(a, b); });
}

std::vector<std::string> PhDmxMerger::names() const {
  const int counts = priority();
  std::vector<std::string> names;
  for (const auto &[id, source] : _sources)
    if (source.priority == counts)
      names.push_back(source.name.empty() ? "?" : source.name);
  return names;
}
