#include "PhEtherDream.hpp"

#include <network/PhUdpSocket.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <thread>
#include <utility>

namespace PhEtherDream {
namespace {

using Clock = PhLaserLink::Clock;
using namespace std::chrono_literals;

// So much is sent ahead: longer than a computer is away on other business, and
// the picture is not much older for it.
constexpr double kAhead = 0.06;
// The smallest one there is holds 1800.
constexpr int kMostAhead = 1700;
constexpr size_t kMostAtOnce = 500;
constexpr auto kAnswerWithin = 1s;
constexpr auto kPing = 250ms;

uint32_t number(std::string_view bytes, size_t at, size_t size) {
  uint32_t value = 0;
  for (size_t i = 0; i < size; ++i)
    value |= static_cast<uint32_t>(static_cast<uint8_t>(bytes[at + i]))
             << (8 * i);
  return value;
}
void put(std::string &out, uint32_t value, size_t size) {
  for (size_t i = 0; i < size; ++i)
    out.push_back(static_cast<char>(value >> (8 * i) & 0xFF));
}
Status readStatus(std::string_view bytes) {
  Status status;
  status.engine = static_cast<Engine>(bytes[1]);
  status.playback = static_cast<Playback>(bytes[2]);
  status.source = static_cast<uint8_t>(bytes[3]);
  status.engineFlags = static_cast<uint16_t>(number(bytes, 4, 2));
  status.playbackFlags = static_cast<uint16_t>(number(bytes, 6, 2));
  status.fullness = static_cast<uint16_t>(number(bytes, 10, 2));
  status.rate = number(bytes, 12, 4);
  status.played = number(bytes, 16, 4);
  return status;
}

uint32_t place(float value) {
  return static_cast<uint32_t>(static_cast<uint16_t>(static_cast<int16_t>(
      std::lround(std::clamp(value, -1.0f, 1.0f) * 32767.0f))));
}
uint32_t light(float value) {
  return static_cast<uint32_t>(
      std::lround(std::clamp(value, 0.0f, 1.0f) * 65535.0f));
}

class Link final : public PhLaserLink {
public:
  Link(PhTcpSocket socket, std::string name)
      : _socket(std::move(socket)), _name(std::move(name)) {
    // It says how it is as soon as one connects.
    _awaited = '?';
    _asked = Clock::now();
  }

  ~Link() override {
    if (!_isThere)
      return;
    // Whatever it still has ahead is not played. Its answer is waited for: a
    // connection closed with one unread may take the command back.
    if (_status.playback != Playback::Idle || !_unsent.empty()) {
      if (_awaited)
        hear(100ms);
      if (_isThere && send("s"))
        hear(100ms);
    }
  }

  bool work(Clock::time_point end, const Orders &orders,
            PhLaserStream &stream) override {
    while (_isThere && Clock::now() < end) {
      const PhLaserOrder order = orders();
      if (!_ordered) {
        _ordered = true;
        _armings = order.armings;
        _stops = order.stops;
      }
      if (_awaited) {
        // Short, so that an order to stop is not kept waiting behind it.
        if (!hear(2ms) && _isThere && Clock::now() - _asked > kAnswerWithin)
          return lost("does not answer");
        continue;
      }
      if (order.stops != _stops) {
        _stops = order.stops;
        _unsent.clear();
        send(std::string(1, '\0'));
        continue;
      }
      if (!command(order, stream))
        std::this_thread::sleep_for(1ms);
    }
    return _isThere;
  }

  bool isConnected() const override { return _isThere && _heard; }
  bool isPlaying() const override {
    return _isThere && _status.playback == Playback::Playing;
  }
  std::string describe() const override { return "Ether Dream at " + _name; }

private:
  // The next thing to say. False when there is nothing to say now.
  bool command(const PhLaserOrder &order, PhLaserStream &stream) {
    const bool rearmed = order.armed && order.armings != _armings;
    if (_status.engine != Engine::Ready) {
      _unsent.clear();
      if (_status.engine != Engine::Stopped) {
        _trouble = "The projector is not ready: it is warming up or cooling "
                   "down.";
        return ping();
      }
      // Only a person lets it out of this: by arming it again.
      if (rearmed) {
        _armings = order.armings;
        return send("c");
      }
      _trouble = (_status.engineFlags & 0x0C) != 0
                     ? "The projector's emergency stop, or its heat, holds it."
                     : "The projector is in emergency stop. Turn Armed off and "
                       "on to let it go on.";
      return ping();
    }
    _trouble.clear();
    if (_refused && order.armed)
      _trouble = std::format("The projector does not begin at {} points a "
                             "second: a lower rate may do.",
                             order.rate);
    if (_status.source != 0) {
      _trouble = "The projector plays something of its own: set it to take "
                 "what the network sends.";
      return ping();
    }
    if (order.armed)
      _armings = order.armings;
    const bool otherRate = _begun != 0 && _begun != order.rate;
    if (_status.playback != Playback::Idle && (!order.armed || otherRate)) {
      _unsent.clear();
      _begun = 0;
      return send("s");
    }
    if (!order.armed)
      return ping();
    if (_status.playback == Playback::Idle) {
      if (Clock::now() < _notBefore)
        return ping();
      _unsent.clear();
      _begun = 0;
      stream.restart();
      return send("p");
    }
    const int ahead =
        std::min(static_cast<int>(order.rate * kAhead), kMostAhead);
    if (_status.playback == Playback::Prepared &&
        _status.fullness >= std::min(ahead, static_cast<int>(kMostAtOnce))) {
      if (Clock::now() < _notBefore)
        return ping();
      _begun = order.rate;
      return send(beginCommand(static_cast<uint32_t>(order.rate)));
    }
    if (_unsent.empty()) {
      const int room = ahead - fullness();
      // Few at a time would be all wrapping.
      if (room < std::min(ahead / 4, 100))
        return ping();
      stream.take(std::min(static_cast<size_t>(room), kMostAtOnce), _unsent);
    } else if (Clock::now() < _notBefore) {
      return false;
    }
    return send(dataCommand(_unsent));
  }

  // By now, of what it last said it had ahead.
  int fullness() const {
    if (_status.playback != Playback::Playing)
      return _status.fullness;
    const double since =
        std::chrono::duration<double>(Clock::now() - _told).count();
    return std::max(0, static_cast<int>(_status.fullness - since * _begun));
  }

  bool ping() {
    if (Clock::now() - _asked < kPing)
      return false;
    return send("?");
  }

  bool send(const std::string &bytes) {
    size_t sent = 0;
    const auto until = Clock::now() + kAnswerWithin;
    while (sent < bytes.size()) {
      const long some = _socket.send(bytes.data() + sent, bytes.size() - sent);
      if (some > 0) {
        sent += static_cast<size_t>(some);
        continue;
      }
      if (_socket.lastError() != PhSocket::Error::WouldBlock ||
          Clock::now() > until) {
        lost("cannot be reached any more");
        return true;
      }
      _socket.waitWritable(5ms);
    }
    _awaited = bytes.front() == '\0' ? '0' : bytes.front();
    _asked = Clock::now();
    return true;
  }

  // Its answer to the last command, if it is here within `wait`.
  bool hear(std::chrono::milliseconds wait) {
    const auto until = Clock::now() + wait;
    while (_heardBytes.size() < Answer::Size) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
          until - Clock::now());
      if (!_socket.waitReadable(std::max(left, 0ms)))
        return false;
      char bytes[256];
      const long some = _socket.receive(bytes, sizeof(bytes));
      if (some > 0) {
        _heardBytes.append(bytes, static_cast<size_t>(some));
      } else if (some == 0 ||
                 _socket.lastError() != PhSocket::Error::WouldBlock) {
        lost(_heard ? "closed the connection"
                    : "closed the connection: something else may be using it");
        return false;
      }
    }
    const auto answer = readAnswer(_heardBytes);
    _heardBytes.erase(0, Answer::Size);
    _heard = true;
    _status = answer->status;
    _told = Clock::now();
    const char asked = std::exchange(_awaited, '\0');
    if (asked == 'b')
      _refused = answer->answer != 'a';
    if (asked == 'd') {
      if (answer->answer == 'F') {
        // The same again, once there is room.
        _notBefore = _told + 5ms;
      } else {
        // What it does not take now belongs to a stream that is over.
        _unsent.clear();
      }
    } else if (answer->answer != 'a' && (asked == 'b' || asked == 'p')) {
      // Not at once: it would be asked a thousand times a second.
      _notBefore = _told + 500ms;
    }
    return true;
  }

  bool lost(const char *how) {
    _isThere = false;
    _trouble = std::format("The Ether Dream at {} {}.", _name, how);
    return false;
  }

  PhTcpSocket _socket;
  const std::string _name;
  bool _isThere = true;
  bool _heard = false;
  bool _refused = false;
  bool _ordered = false;
  uint64_t _armings = 0, _stops = 0;

  char _awaited = 0; // the command it has not answered yet
  Clock::time_point _asked;
  Clock::time_point _notBefore{};
  std::string _heardBytes;
  Status _status;
  Clock::time_point _told{};
  int _begun = 0; // at so many points a second
  std::vector<PhLaserPoint> _unsent;
};

class Search final : public PhLaserSearch {
public:
  explicit Search(PhUdpSocket socket) : _socket(std::move(socket)) {}

  void work(Clock::time_point end) override {
    for (auto now = Clock::now(); now < end; now = Clock::now()) {
      if (!_socket.waitReadable(
              std::chrono::duration_cast<std::chrono::milliseconds>(end - now)))
        continue;
      char bytes[512];
      PhEndpoint from;
      const long size = _socket.receiveFrom(bytes, sizeof(bytes), from);
      if (size <= 0)
        continue;
      if (const auto hello = readHello({bytes, static_cast<size_t>(size)}))
        _found[from.address().toString()] = hello->name;
    }
  }

private:
  PhUdpSocket _socket;
};

} // namespace

std::optional<Answer> readAnswer(std::string_view bytes) {
  if (bytes.size() < Answer::Size)
    return std::nullopt;
  return Answer{bytes[0], bytes[1], readStatus(bytes.substr(2))};
}

std::optional<Hello> readHello(std::string_view bytes) {
  if (bytes.size() < Hello::Size)
    return std::nullopt;
  Hello hello;
  hello.name =
      std::format("Ether Dream {:02x}{:02x}{:02x}", number(bytes, 3, 1),
                  number(bytes, 4, 1), number(bytes, 5, 1));
  hello.capacity = static_cast<uint16_t>(number(bytes, 10, 2));
  hello.mostRate = number(bytes, 12, 4);
  hello.status = readStatus(bytes.substr(16));
  return hello;
}

std::string beginCommand(uint32_t rate) {
  std::string out = "b";
  put(out, 0, 2); // the low water mark, which nothing uses
  put(out, rate, 4);
  return out;
}

std::string dataCommand(const std::vector<PhLaserPoint> &points) {
  std::string out = "d";
  out.reserve(3 + points.size() * 18);
  put(out, static_cast<uint32_t>(points.size()), 2);
  for (const PhLaserPoint &point : points) {
    put(out, 0, 2);
    put(out, place(point.x), 2);
    put(out, place(point.y), 2);
    put(out, light(point.r), 2);
    put(out, light(point.g), 2);
    put(out, light(point.b), 2);
    // For a projector that dims by it: as bright as the brightest.
    put(out, light(std::max({point.r, point.g, point.b})), 2);
    put(out, 0, 4);
  }
  return out;
}

std::unique_ptr<PhLaserLink> open(const PhEndpoint &to, std::string &why) {
  const std::string name = to.address().toString();
  PhTcpSocket socket;
  if (!socket.startConnect(to) || !socket.waitWritable(1s) ||
      !socket.finishConnect()) {
    why = std::format("No Ether Dream answers at {}: is it on, and does "
                      "nothing else use it?",
                      name);
    return nullptr;
  }
  socket.setBlocking(false);
  socket.setNoDelay(true);
  return std::make_unique<Link>(std::move(socket), name);
}

std::unique_ptr<PhLaserSearch> search(uint16_t port, std::string &why) {
  PhUdpSocket socket;
  if (!socket.open() || !socket.setReuseAddress(true) ||
      !socket.bind(PhEndpoint(PhIpAddress::any(), port))) {
    why = std::format("Cannot listen for Ether Dreams on port {}.", port);
    return nullptr;
  }
  socket.setBlocking(false);
  return std::make_unique<Search>(std::move(socket));
}

} // namespace PhEtherDream
