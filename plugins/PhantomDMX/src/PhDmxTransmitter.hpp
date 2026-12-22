#pragma once

#include "PhDmxPackets.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <string>

// When to send which universe. A universe goes out when its levels change, at
// most `rate` times a second, and twice more after its last change, since UDP
// loses datagrams. While nothing changes it is sent again every 0.8 seconds:
// receivers take a source silent for 2.5 seconds for gone. With sACN by
// multicast the source also lists its universes every ten seconds.
class PhDmxTransmitter {
public:
  using Clock = std::chrono::steady_clock;
  // To the receivers of a universe.
  using Send = std::function<void(int universe, const std::string &packet)>;

  struct Settings {
    PhDmxProtocol protocol = PhDmxProtocol::Sacn;
    PhSacnSource source;
    float rate = 40.0f;
    bool discovery = false;
  };

  explicit PhDmxTransmitter(Settings settings)
      : _settings(std::move(settings)) {}

  // Takes effect with the next step; the protocol stays what it was.
  void setSource(const PhSacnSource &source) { _settings.source = source; }
  void setRate(float rate) { _settings.rate = rate; }

  // The earliest the next frame may go.
  Clock::time_point nextFrame() const { return _nextFrame; }
  // When to step even if nothing changes.
  Clock::time_point nextDue() const;

  // Sends what is due of `levels`. One before nextFrame() sends nothing. A
  // universe no longer in it is ended.
  void step(Clock::time_point now, const PhDmxLevels &levels, const Send &send);
  // Sends `levels` a last time, and ends every universe.
  void finish(const PhDmxLevels &levels, const Send &send);

private:
  struct Stream {
    PhDmxUniverse levels{};
    uint8_t sequence = 0;
    int repeats = 0;
    Clock::time_point sent;
  };

  void transmit(int universe, Stream &stream, const Send &send,
                bool last = false);
  void end(int universe, Stream &stream, const Send &send);

  Settings _settings;
  std::map<int, Stream> _streams;
  Clock::time_point _nextFrame{};
  Clock::time_point _nextDiscovery{};
};
