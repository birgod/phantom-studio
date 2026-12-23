#include "PhDmxTransmitter.hpp"

#include "PhDmxUsbPro.hpp"

#include <algorithm>

namespace {
constexpr auto kKeepAlive = std::chrono::milliseconds(800);
constexpr auto kDiscovery = std::chrono::seconds(10);
constexpr int kRepeats = 2;
// How often the end of a universe is said (E1.31, 6.2.6).
constexpr int kEndings = 3;
} // namespace

void PhDmxTransmitter::transmit(int universe, Stream &stream, const Send &send,
                                bool last) {
  // Art-Net's 0 means "not counted".
  if (++stream.sequence == 0 && _settings.protocol == PhDmxProtocol::ArtNet)
    stream.sequence = 1;
  switch (_settings.protocol) {
  case PhDmxProtocol::ArtNet:
    send(universe, phArtDmxPacket(universe, stream.sequence, stream.levels));
    break;
  case PhDmxProtocol::Sacn:
    send(universe, phSacnDataPacket(_settings.source, universe, stream.sequence,
                                    stream.levels, last));
    break;
  case PhDmxProtocol::UsbPro:
    send(universe, PhDmxUsbPro::send(stream.levels));
    break;
  }
}

void PhDmxTransmitter::end(int universe, Stream &stream, const Send &send) {
  if (_settings.protocol != PhDmxProtocol::Sacn)
    return; // the others have no word for it
  for (int i = 0; i < kEndings; ++i)
    transmit(universe, stream, send, true);
}

PhDmxTransmitter::Clock::time_point PhDmxTransmitter::nextDue() const {
  auto due = Clock::time_point::max();
  for (const auto &[universe, stream] : _streams)
    due = std::min(due,
                   stream.repeats > 0 ? _nextFrame : stream.sent + kKeepAlive);
  if (_settings.discovery && !_streams.empty())
    due = std::min(due, _nextDiscovery);
  return std::max(due, _nextFrame);
}

void PhDmxTransmitter::step(Clock::time_point now, const PhDmxLevels &levels,
                            const Send &send) {
  if (now < _nextFrame)
    return;
  bool sent = false;
  for (auto it = _streams.begin(); it != _streams.end();) {
    if (levels.contains(it->first)) {
      ++it;
      continue;
    }
    end(it->first, it->second, send);
    sent = true;
    it = _streams.erase(it);
  }
  for (const auto &[universe, wanted] : levels) {
    const auto [it, fresh] = _streams.try_emplace(universe);
    Stream &stream = it->second;
    if (fresh || stream.levels != wanted) {
      stream.levels = wanted;
      stream.repeats = kRepeats;
    } else if (stream.repeats > 0) {
      --stream.repeats;
    } else if (now - stream.sent < kKeepAlive) {
      continue;
    }
    transmit(universe, stream, send);
    stream.sent = now;
    sent = true;
  }
  if (_settings.discovery && !_streams.empty() && now >= _nextDiscovery) {
    std::vector<int> universes;
    for (const auto &[universe, stream] : _streams)
      universes.push_back(universe);
    for (const auto &packet :
         phSacnDiscoveryPackets(_settings.source, universes))
      send(kPhSacnDiscoveryUniverse, packet);
    _nextDiscovery = now + kDiscovery;
  }
  if (sent)
    _nextFrame = now + std::chrono::duration_cast<Clock::duration>(
                           std::chrono::duration<double>(
                               1.0 / std::clamp(_settings.rate, 1.0f, 44.0f)));
}

void PhDmxTransmitter::finish(const PhDmxLevels &levels, const Send &send) {
  for (auto &[universe, stream] : _streams) {
    if (const auto it = levels.find(universe); it != levels.end())
      stream.levels = it->second;
    for (int i = 0; i <= kRepeats; ++i)
      transmit(universe, stream, send);
    end(universe, stream, send);
  }
  _streams.clear();
}
