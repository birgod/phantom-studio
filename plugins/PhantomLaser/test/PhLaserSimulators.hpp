#pragma once

#include <network/PhTcpListener.hpp>
#include <network/PhTcpSocket.hpp>
#include <network/PhUdpSocket.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Projectors that are none: they answer on the loopback as the descriptions of
// the protocols say, know nothing of the code that is tested, and remember what
// light would have left them.

struct Lit {
  double at = 0.0; // seconds since it was made
  float x = 0.0f, y = 0.0f, r = 0.0f, g = 0.0f, b = 0.0f;
  bool isLit() const { return r > 0.0f || g > 0.0f || b > 0.0f; }
};

class SimulatedProjector {
public:
  using Clock = std::chrono::steady_clock;

  std::vector<Lit> played() const {
    std::lock_guard lock(_mutex);
    return _played;
  }
  size_t count() const {
    std::lock_guard lock(_mutex);
    return _played.size();
  }
  // Points with light since `at`.
  size_t litSince(double at) const {
    std::lock_guard lock(_mutex);
    return static_cast<size_t>(
        std::ranges::count_if(_played, [&](const Lit &point) {
          return point.at >= at && point.isLit();
        }));
  }
  double now() const {
    return std::chrono::duration<double>(Clock::now() - _made).count();
  }
  // What was said that the protocol does not have, or not then.
  std::vector<std::string> faults() const {
    std::lock_guard lock(_mutex);
    return _faults;
  }

protected:
  void fault(std::string what) {
    std::lock_guard lock(_mutex);
    _faults.push_back(std::move(what));
  }
  void play(Lit point) {
    std::lock_guard lock(_mutex);
    point.at = now();
    _played.push_back(point);
  }

private:
  const Clock::time_point _made = Clock::now();
  mutable std::mutex _mutex;
  std::vector<Lit> _played;
  std::vector<std::string> _faults;
};

class SimulatedEtherDream : public SimulatedProjector {
public:
  enum Engine : uint8_t { Ready = 0, Stopped = 3 };
  enum Playback : uint8_t { Idle = 0, Prepared = 1, Playing = 2 };

  std::atomic<uint8_t> engine{Ready};
  std::atomic<uint8_t> playback{Idle};
  std::atomic<uint32_t> rate{0};
  std::atomic<int> underflows{0};
  std::atomic<int> connections{0};
  std::atomic<bool> stopInput{false}; // its red button is held down

  explicit SimulatedEtherDream(size_t capacity = 1800) : _capacity(capacity) {
    _listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    _port = _listener.localEndpoint().port();
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  ~SimulatedEtherDream() {
    _thread.request_stop();
    _listener.wake();
    _thread.join();
  }
  uint16_t port() const { return _port; }

  // As if its cable were pulled.
  void hangUp() { _hangUp = true; }

  std::string status() const {
    std::string out;
    out += '\2'; // protocol
    out += static_cast<char>(engine.load());
    out += static_cast<char>(playback.load());
    out += '\0'; // what the network sends
    put(out, engine == Stopped ? (stopInput ? 6u : 1u) : 0u, 2);
    put(out, playback == Playing ? 1u : 0u, 2);
    put(out, 0, 2);
    put(out, static_cast<uint32_t>(_ahead.size()), 2);
    put(out, rate, 4);
    put(out, playback == Playing ? _playedNow : 0u, 4);
    return out;
  }

  static void put(std::string &out, uint32_t value, int size) {
    for (int i = 0; i < size; ++i)
      out += static_cast<char>(value >> (8 * i) & 0xFF);
  }

private:
  static uint32_t get(const std::string &in, size_t at, int size) {
    uint32_t value = 0;
    for (int i = 0; i < size; ++i)
      value |= static_cast<uint32_t>(
                   static_cast<uint8_t>(in[at + static_cast<size_t>(i)]))
               << (8 * i);
    return value;
  }

  void run(std::stop_token stop) {
    while (!stop.stop_requested()) {
      auto socket = _listener.accept();
      if (stop.stop_requested() || !socket)
        return;
      ++connections;
      socket->setBlocking(false);
      socket->setNoDelay(true);
      _hangUp = false;
      std::string in;
      answer(*socket, 'a', '?');
      while (!stop.stop_requested() && !_hangUp) {
        playOn();
        char bytes[4096];
        const bool isReadable =
            socket->waitReadable(std::chrono::milliseconds(1));
        const long size =
            isReadable ? socket->receive(bytes, sizeof(bytes)) : -1;
        if (isReadable && size == 0)
          break;
        if (size > 0)
          in.append(bytes, static_cast<size_t>(size));
        while (command(*socket, in)) {
        }
      }
      // Without a host it plays out what it has.
      while (playback == Playing && !stop.stop_requested()) {
        playOn();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      playback = Idle;
      _ahead.clear();
    }
  }

  void playOn() {
    if (playback != Playing)
      return;
    const double passed =
        std::chrono::duration<double>(Clock::now() - _since).count();
    const auto due = static_cast<uint32_t>(passed * rate);
    while (_playedNow < due) {
      if (_ahead.empty()) {
        playback = Idle;
        ++underflows;
        return;
      }
      play(_ahead.front());
      _ahead.pop_front();
      ++_playedNow;
    }
  }

  void answer(PhTcpSocket &socket, char how, char command) {
    std::string out;
    out += how;
    out += command;
    out += status();
    socket.sendAll(out.data(), out.size());
  }

  bool command(PhTcpSocket &socket, std::string &in) {
    if (in.empty())
      return false;
    const char what = in[0];
    size_t size = 1;
    if (what == 'b')
      size = 7;
    else if (what == 'd')
      size = in.size() < 3 ? 3 : 3 + get(in, 1, 2) * 18;
    if (in.size() < size)
      return false;
    char how = 'I';
    switch (what) {
    case '?':
      how = 'a';
      break;
    case 'p':
      if (engine == Ready && playback == Idle) {
        _ahead.clear();
        playback = Prepared;
        how = 'a';
      }
      break;
    case 'b':
      if (playback == Prepared && !_ahead.empty()) {
        rate = get(in, 3, 4);
        _playedNow = 0;
        _since = Clock::now();
        playback = Playing;
        how = 'a';
      }
      break;
    case 'd': {
      const uint32_t count = get(in, 1, 2);
      if (playback == Idle)
        break;
      if (_ahead.size() + count > _capacity) {
        how = 'F';
        break;
      }
      how = 'a';
      for (uint32_t i = 0; i < count; ++i) {
        const size_t at = 3 + i * 18;
        const auto place = [&](size_t offset) {
          return static_cast<float>(
                     static_cast<int16_t>(get(in, at + offset, 2))) /
                 32767.0f;
        };
        const auto light = [&](size_t offset) {
          return static_cast<float>(get(in, at + offset, 2)) / 65535.0f;
        };
        if (get(in, at, 2) != 0)
          fault("a change of rate nobody asked for");
        _ahead.push_back(
            {0.0, place(2), place(4), light(6), light(8), light(10)});
      }
      break;
    }
    case 's':
      if (playback != Idle) {
        playback = Idle;
        _ahead.clear();
        how = 'a';
      }
      break;
    case 'c':
      if (engine == Stopped) {
        how = stopInput ? '!' : 'a';
        if (!stopInput)
          engine = Ready;
      }
      break;
    default:
      if (what != '\0' && what != '\xFF')
        fault(std::string("the command ") + what);
      stopNow();
      how = 'a';
    }
    in.erase(0, size);
    answer(socket, how, what);
    return true;
  }

  void stopNow() {
    engine = Stopped;
    playback = Idle;
    _ahead.clear();
  }

  const size_t _capacity;
  PhTcpListener _listener;
  uint16_t _port = 0;
  std::deque<Lit> _ahead;
  uint32_t _playedNow = 0;
  Clock::time_point _since;
  std::atomic<bool> _hangUp{false};
  std::jthread _thread;
};

class SimulatedIdn : public SimulatedProjector {
public:
  std::atomic<bool> isDeaf{false}; // it answers nothing
  std::atomic<uint8_t> status{0x01};
  std::atomic<uint8_t> result{0x00}; // of what it is asked about
  std::atomic<bool> isOpen{false};
  std::atomic<int> service{-1};
  std::atomic<int> aborts{0};
  std::atomic<int> messages{0};
  std::atomic<double> frequency{0.0};

  SimulatedIdn() {
    _socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    _port = _socket.localEndpoint().port();
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  uint16_t port() const { return _port; }

private:
  static uint32_t get(const std::string &in, size_t at, int size) {
    uint32_t value = 0;
    for (int i = 0; i < size; ++i)
      value =
          value << 8 | static_cast<uint8_t>(in[at + static_cast<size_t>(i)]);
    return value;
  }

  void run(std::stop_token stop) {
    while (!stop.stop_requested()) {
      // For safety, a link that says nothing for a second is closed.
      if (isOpen && Clock::now() - _heard > std::chrono::seconds(1))
        close();
      if (!_socket.waitReadable(std::chrono::milliseconds(5)))
        continue;
      char bytes[2048];
      PhEndpoint from;
      const long size = _socket.receiveFrom(bytes, sizeof(bytes), from);
      if (size < 4 || isDeaf)
        continue;
      if (size > 1472)
        fault("a datagram an Ethernet takes apart");
      hear({bytes, static_cast<size_t>(size)}, from);
    }
  }
  void close() {
    isOpen = false;
    _isKnown = false;
    _next.reset();
  }

  void hear(const std::string &in, const PhEndpoint &from) {
    const uint32_t command = get(in, 0, 1);
    std::string out;
    if (command == 0x10) {
      out += '\x11';
      out += in.substr(1, 3); // group and number as they came
      out += '\x28';          // 40 octets
      out += '\x10';
      out += static_cast<char>(status.load());
      out += '\0';
      out += std::string("\x07\x01\x12\x34\x56\x78\x9A\xBC", 8);
      out.append(8, '\0');
      std::string name = "Simulated";
      name.resize(20, '\0');
      out += name;
      _socket.sendTo(out.data(), out.size(), from);
      return;
    }
    if (command == 0x46) {
      ++aborts;
      close();
      return;
    }
    if (command != 0x40 && command != 0x41) {
      fault("the command " + std::to_string(command));
      return;
    }
    const uint32_t number = get(in, 2, 2);
    if (isOpen && number != ((_number + 1) & 0xFFFF))
      fault("a packet out of its order");
    _number = number;
    _heard = Clock::now();
    const uint8_t how = result;
    if (how == 0) {
      isOpen = true;
      message(in.substr(4));
    }
    if (command == 0x41) {
      out += '\x47';
      out += in.substr(1, 3);
      out += '\x0C';
      out += static_cast<char>(how);
      out.append(10, '\0');
      _socket.sendTo(out.data(), out.size(), from);
    }
  }

  void message(const std::string &in) {
    ++messages;
    if (in.size() < 8 || get(in, 0, 2) != in.size()) {
      fault("a message that is not as long as it says");
      return;
    }
    if ((get(in, 2, 1) & 0x80) == 0 || get(in, 3, 1) != 0x01) {
      fault("a message that is no piece of a wave");
      return;
    }
    const uint32_t timestamp = get(in, 4, 4);
    size_t at = 8;
    if ((get(in, 2, 1) & 0x40) != 0) {
      const size_t words = get(in, at, 1);
      if (get(in, at + 1, 1) != 0x01 || get(in, at + 3, 1) != 0x01)
        fault("a channel that is not opened for graphics");
      service = static_cast<int>(get(in, at + 2, 1));
      at += 4;
      _parts.clear();
      for (size_t i = 0; i < words * 2; ++i)
        _parts.push_back(static_cast<uint16_t>(get(in, at + i * 2, 2)));
      at += words * 4;
      _isKnown = true;
    }
    if (!_isKnown) {
      fault("points before it is said what they are");
      return;
    }
    const uint32_t duration = get(in, at, 4) & 0xFFFFFF;
    at += 4;
    size_t octets = 0;
    for (const uint16_t part : _parts)
      octets += part >> 12 >= 4 ? 1 : 0;
    if (octets == 0 || (in.size() - at) % octets != 0) {
      fault("points that are cut off");
      return;
    }
    const size_t count = (in.size() - at) / octets;
    if (count < 20)
      fault("fewer than 20 points");
    if (_next && *_next != timestamp)
      ++_gaps;
    _next = timestamp + duration;
    frequency = static_cast<double>(count) * 1e6 / duration;
    for (size_t i = 0; i < count; ++i)
      play(decode(in, at + i * octets));
  }

  // By the dictionary: each part but the first kind has an octet, and one of
  // precision goes on with the one before.
  Lit decode(const std::string &in, size_t at) const {
    Lit out;
    uint32_t value = 0;
    int bits = 0;
    uint16_t what = 0;
    const auto done = [&] {
      if (bits == 0)
        return;
      if (what == 0x4200 || what == 0x4210) {
        const auto place =
            static_cast<float>(static_cast<int16_t>(value << (16 - bits))) /
            32767.0f;
        (what == 0x4200 ? out.x : out.y) = place;
      } else if (what >> 12 == 5) {
        const float light =
            static_cast<float>(value) / static_cast<float>((1u << bits) - 1);
        const int nanometres = what & 0x3FF;
        (nanometres > 600 ? out.r : nanometres > 500 ? out.g : out.b) = light;
      }
      bits = 0;
      value = 0;
    };
    for (const uint16_t part : _parts) {
      if (part >> 12 < 4)
        continue;
      if (part != 0x4010) {
        done();
        what = part;
      }
      value = value << 8 | static_cast<uint8_t>(in[at++]);
      bits += 8;
    }
    done();
    return out;
  }

public:
  int gaps() const { return _gaps; }

private:
  PhUdpSocket _socket;
  uint16_t _port = 0;
  uint32_t _number = 0;
  bool _isKnown = false;
  std::vector<uint16_t> _parts;
  std::optional<uint32_t> _next;
  std::atomic<int> _gaps{0};
  Clock::time_point _heard;
  std::jthread _thread;
};
