#include "PhIdn.hpp"

#include <network/PhUdpSocket.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <thread>
#include <utility>

namespace PhIdn {
namespace {

using Clock = PhLaserLink::Clock;
using namespace std::chrono_literals;

constexpr auto kPiece = 5ms;        // of the way, at a time
constexpr auto kOpensEvery = 200ms; // what was lost is made good by then
constexpr auto kScanEvery = 500ms;
constexpr auto kSilence = 2s;
// Further behind than this it goes on from now, and does not send all that was
// missed at once.
constexpr auto kLate = 100ms;

void put(std::string &out, uint32_t value, size_t size) {
  for (size_t i = size; i-- > 0;)
    out.push_back(static_cast<char>(value >> (8 * i) & 0xFF));
}
uint8_t byteAt(std::string_view bytes, size_t at) {
  return static_cast<uint8_t>(bytes[at]);
}

uint32_t place(float value) {
  return static_cast<uint32_t>(static_cast<uint16_t>(static_cast<int16_t>(
      std::lround(std::clamp(value, -1.0f, 1.0f) * 32767.0f))));
}
uint32_t light(float value) {
  return static_cast<uint32_t>(
      std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

// What each octet of a point is: X and Y of 16 bits, then red, green and blue
// at the wavelengths ILDA takes for them; the last only fills up.
constexpr uint16_t kPoint[] = {0x4200, 0x4010, 0x4210, 0x4010,
                               0x527E, 0x5214, 0x51CC, 0x0000};

class Link final : public PhLaserLink {
public:
  Link(PhUdpSocket socket, PhEndpoint to, uint8_t service)
      : _socket(std::move(socket)), _to(std::move(to)), _service(service),
        _begun(Clock::now()) {}
  ~Link() override { stop(); }

  bool work(Clock::time_point end, const Orders &orders,
            PhLaserStream &stream) override {
    while (true) {
      auto now = Clock::now();
      if (now >= end)
        return true;
      const PhLaserOrder order = orders();
      if (order.stops != _stops) {
        _stops = order.stops;
        stop();
      }
      hear();
      if (now - std::max(_heard, _begun) > kSilence) {
        _trouble = std::format("No IDN projector answers at {}.",
                               _to.address().toString());
        stop();
        return false;
      }
      if (now - _scanned > kScanEvery) {
        _scanned = now;
        say(packet(Command::ScanRequest, ++_scans));
      }
      // One that something else uses is asked again now and then.
      if (order.armed && isAble() && (_refusal.empty() || now > _notBefore))
        send(now, order, stream);
      else
        stop();

      auto next = std::min(end, now + 5ms);
      if (_open)
        next = std::min(next, _next);
      std::this_thread::sleep_until(next);
    }
  }

  bool isConnected() const override { return _unit.has_value(); }
  bool isPlaying() const override { return _open; }
  std::string describe() const override {
    const std::string at = _to.address().toString();
    return _unit && !_unit->name.empty()
               ? std::format("{} at {}", _unit->name, at)
               : std::format("IDN projector at {}", at);
  }

private:
  void send(Clock::time_point now, const PhLaserOrder &order,
            PhLaserStream &stream) {
    if (!_open) {
      _open = true;
      stream.restart();
      _next = now;
      _opened = {};
    }
    if (now - _next > kLate)
      _next = now;
    while (_next <= now) {
      const auto count = std::clamp(
          static_cast<size_t>(order.rate *
                              std::chrono::duration<double>(kPiece).count()),
          LeastPoints, MostPoints);
      _points.clear();
      stream.take(count, _points);
      // A piece ends where the next begins, to the microsecond.
      const auto after =
          _next + std::chrono::duration_cast<Clock::duration>(
                      std::chrono::duration<double>(static_cast<double>(count) /
                                                    order.rate));
      const auto micros = [](Clock::time_point time) {
        return std::chrono::duration_cast<std::chrono::microseconds>(
                   time.time_since_epoch())
            .count();
      };
      const bool opens = now - _opened >= kOpensEvery;
      if (opens)
        _opened = now;
      const auto from = micros(_next);
      say(packet(opens ? Command::MessageAcknowledged : Command::Message,
                 ++_sequence,
                 wave(static_cast<uint32_t>(from),
                      static_cast<uint32_t>(micros(after) - from), _points,
                      opens, _service)));
      _next = after;
    }
  }

  // Dark at once, and not when what was sent has been drawn. More than once:
  // one may be lost, and then it takes the projector a second.
  void stop() {
    if (!std::exchange(_open, false))
      return;
    for (int i = 0; i < 3; ++i)
      say(packet(Command::Abort, ++_sequence));
  }

  void hear() {
    char bytes[1024];
    while (true) {
      PhEndpoint from;
      const long size = _socket.receiveFrom(bytes, sizeof(bytes), from);
      if (size <= 0)
        return;
      if (from.address() != _to.address())
        continue;
      const std::string_view said(bytes, static_cast<size_t>(size));
      if (auto unit = readUnit(said)) {
        _heard = Clock::now();
        _unit = std::move(unit);
        judge();
      } else if (const auto result = readResult(said)) {
        _heard = Clock::now();
        _refusal = *result == 0      ? ""
                   : *result == 0xEC ? "Something else uses the projector."
                   : *result == 0xED
                       ? "The projector is set to take nothing from here."
                       : std::format("The projector does not take what it is "
                                     "sent ({:#04x}).",
                                     *result);
        if (!_refusal.empty())
          _notBefore = _heard + 1s;
        judge();
      }
    }
  }
  bool isAble() const {
    return _unit && !_unit->malfunction && !_unit->offline && !_unit->excluded;
  }
  void judge() {
    _trouble = _unit && _unit->malfunction ? "The projector says it is broken."
               : _unit && _unit->offline
                   ? "The projector is off, or in emergency stop."
               : _unit && _unit->excluded
                   ? "The projector is set to take nothing from here."
                   : _refusal;
  }

  void say(const std::string &bytes) {
    _socket.sendTo(bytes.data(), bytes.size(), _to);
  }

  PhUdpSocket _socket;
  const PhEndpoint _to;
  const uint8_t _service;
  const Clock::time_point _begun;
  std::optional<Unit> _unit;
  Clock::time_point _heard{}, _scanned{}, _opened{}, _next{}, _notBefore{};
  std::string _refusal; // of the last message it was asked about
  uint64_t _stops = 0;
  uint16_t _sequence = 0, _scans = 0;
  bool _open = false;
  std::vector<PhLaserPoint> _points;
};

class Search final : public PhLaserSearch {
public:
  Search(std::vector<PhUdpSocket> sockets, uint16_t port)
      : _sockets(std::move(sockets)), _port(port) {}

  void work(Clock::time_point end) override {
    while (true) {
      const auto now = Clock::now();
      if (now - _asked > 1s) {
        _asked = now;
        const std::string scan = packet(Command::ScanRequest, ++_scans);
        for (PhUdpSocket &socket : _sockets)
          socket.sendTo(
              scan.data(), scan.size(),
              PhEndpoint(*PhIpAddress::fromString("255.255.255.255"), _port));
      }
      for (PhUdpSocket &socket : _sockets) {
        char bytes[1024];
        PhEndpoint from;
        for (long size = 0;
             (size = socket.receiveFrom(bytes, sizeof(bytes), from)) > 0;)
          if (const auto unit = readUnit({bytes, static_cast<size_t>(size)}))
            _found[from.address().toString()] =
                unit->name.empty() ? "IDN projector" : unit->name;
      }
      if (now >= end)
        return;
      std::this_thread::sleep_until(std::min(end, now + 10ms));
    }
  }

private:
  std::vector<PhUdpSocket> _sockets; // one for each network
  const uint16_t _port;
  uint16_t _scans = 0;
  Clock::time_point _asked{};
};

} // namespace

std::string packet(Command command, uint16_t sequence,
                   std::string_view content) {
  std::string out;
  out.reserve(4 + content.size());
  put(out, static_cast<uint8_t>(command), 1);
  put(out, 0, 1); // client group 0
  put(out, sequence, 2);
  out += content;
  return out;
}

std::optional<Unit> readUnit(std::string_view bytes) {
  // The header, four numbers, the unit's id of 16 octets and its name of 20.
  if (bytes.size() < 44 ||
      byteAt(bytes, 0) != static_cast<uint8_t>(Command::ScanResponse) ||
      byteAt(bytes, 4) < 40)
    return std::nullopt;
  const uint8_t status = byteAt(bytes, 6);
  Unit unit;
  unit.malfunction = (status & 0x80) != 0;
  unit.offline = (status & 0x40) != 0;
  unit.excluded = (status & 0x20) != 0;
  unit.occupied = (status & 0x10) != 0;
  unit.realtime = (status & 0x01) != 0;
  const std::string_view name = bytes.substr(24, 20);
  unit.name = name.substr(0, name.find('\0'));
  return unit;
}

std::optional<uint8_t> readResult(std::string_view bytes) {
  if (bytes.size() < 6 ||
      byteAt(bytes, 0) != static_cast<uint8_t>(Command::Acknowledge))
    return std::nullopt;
  return byteAt(bytes, 5);
}

std::string wave(uint32_t timestamp, uint32_t duration,
                 const std::vector<PhLaserPoint> &points, bool opens,
                 uint8_t service) {
  std::string out;
  const size_t size =
      8 + (opens ? 4 + sizeof(kPoint) : 0) + 4 + points.size() * 7;
  out.reserve(size);
  put(out, static_cast<uint32_t>(size), 2);
  put(out, opens ? 0xC0 : 0x80, 1); // channel 0, and whether it is set up here
  put(out, 0x01, 1);                // samples of a wave
  put(out, timestamp, 4);
  if (opens) {
    put(out, sizeof(kPoint) / 4, 1);
    put(out, 0x01, 1); // to this service
    put(out, service, 1);
    put(out, 0x01, 1); // graphics without a break
    for (const uint16_t part : kPoint)
      put(out, part, 2);
  }
  put(out, 0, 1);
  put(out, duration, 3);
  for (const PhLaserPoint &point : points) {
    put(out, place(point.x), 2);
    put(out, place(point.y), 2);
    put(out, light(point.r), 1);
    put(out, light(point.g), 1);
    put(out, light(point.b), 1);
  }
  return out;
}

std::unique_ptr<PhLaserLink> open(const PhEndpoint &to, uint8_t service,
                                  std::string &why) {
  PhUdpSocket socket;
  if (!socket.open(to.address().family())) {
    why = "No network socket could be opened.";
    return nullptr;
  }
  socket.setBlocking(false);
  return std::make_unique<Link>(std::move(socket), to, service);
}

std::unique_ptr<PhLaserSearch> search(uint16_t port, std::string &why) {
  std::vector<PhUdpSocket> sockets;
  for (const PhIpAddress &local : PhUdpSocket::multicastInterfaces()) {
    PhUdpSocket socket;
    if (!socket.bind(PhEndpoint(local, 0)) || !socket.setBroadcast(true))
      continue;
    socket.setBlocking(false);
    sockets.push_back(std::move(socket));
  }
  if (sockets.empty()) {
    why = "This computer is on no network.";
    return nullptr;
  }
  return std::make_unique<Search>(std::move(sockets), port);
}

} // namespace PhIdn
