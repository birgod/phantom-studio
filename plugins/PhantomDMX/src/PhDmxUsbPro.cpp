#include "PhDmxUsbPro.hpp"

#include <serial/PhSerialPort.hpp>

#include <algorithm>
#include <format>

namespace PhDmxUsbPro {

namespace {

constexpr char kStart = '\x7E';
constexpr char kEnd = '\xE7';
constexpr size_t kMostData = 600;
constexpr size_t kHeader = 4;
// An interface answers in milliseconds; one just plugged in is still starting.
constexpr auto kAnswers = std::chrono::seconds(2);

size_t byteOf(const std::string &bytes, size_t at) {
  return static_cast<uint8_t>(bytes[at]);
}

class SerialPort final : public Port {
public:
  bool open(const std::string &path) {
    // Its driver is a serial port in name only: the speed means nothing.
    return _port.open(path, PhSerialConfig{});
  }
  bool write(const std::string &bytes) override {
    return _port.write(bytes) == static_cast<long>(bytes.size());
  }
  bool read(std::string &bytes, std::chrono::milliseconds most) override {
    bytes.clear();
    const long size = _port.readFor(bytes, most);
    if (size <= 0)
      bytes.clear();
    return size >= 0;
  }

private:
  PhSerialPort _port;
};

} // namespace

std::string message(int label, const std::string &data) {
  std::string out;
  out.reserve(data.size() + kHeader + 1);
  out += kStart;
  out += static_cast<char>(label);
  out += static_cast<char>(data.size() & 0xFF);
  out += static_cast<char>(data.size() >> 8);
  out += data;
  out += kEnd;
  return out;
}

std::string askParameters() {
  return message(Parameters, std::string(2, '\0')); // none of the user's own
}

std::string send(const PhDmxUniverse &levels) {
  std::string data(1, '\0'); // the start code of levels
  data.append(reinterpret_cast<const char *>(levels.data()), levels.size());
  return message(Send, data);
}

std::string listen() { return message(ReceiveMode, std::string(1, '\0')); }

std::optional<PhDmxPacket> received(const Message &message) {
  // How it was received, the start code, the levels.
  if (message.label != Received || message.data.size() < 2 ||
      message.data[0] != 0 || message.data[1] != 0)
    return std::nullopt;
  PhDmxPacket packet;
  packet.count = static_cast<int>(
      std::min<size_t>(message.data.size() - 2, kPhDmxChannels));
  std::transform(message.data.begin() + 2,
                 message.data.begin() + 2 + packet.count, packet.levels.begin(),
                 [](char level) { return static_cast<uint8_t>(level); });
  return packet;
}

std::vector<Message> Reader::feed(const std::string &bytes) {
  _rest += bytes;
  std::vector<Message> messages;
  size_t at = 0;
  for (;;) {
    at = _rest.find(kStart, at);
    if (at == std::string::npos) {
      _rest.clear();
      return messages;
    }
    if (_rest.size() - at < kHeader)
      break;
    const size_t size = byteOf(_rest, at + 2) | byteOf(_rest, at + 3) << 8;
    if (size > kMostData) {
      ++at; // a level that looked like a start
      continue;
    }
    if (_rest.size() - at < kHeader + size + 1)
      break;
    if (_rest[at + kHeader + size] != kEnd) {
      ++at;
      continue;
    }
    messages.push_back({static_cast<int>(byteOf(_rest, at + 1)),
                        _rest.substr(at + kHeader, size)});
    at += kHeader + size + 1;
  }
  _rest.erase(0, at);
  return messages;
}

std::unique_ptr<Port> openSerial(const std::string &path) {
  auto port = std::make_unique<SerialPort>();
  if (!port->open(path))
    return nullptr;
  return port;
}

std::unique_ptr<Widget>
Widget::open(const Opener &opener, const std::string &path, std::string &why) {
  auto port = opener ? opener(path) : openSerial(path);
  if (!port) {
    why = std::format("Cannot open serial port {}: it may not be there, or "
                      "another program or asset has it.",
                      path);
    return nullptr;
  }
  if (!port->write(askParameters())) {
    why = std::format("Cannot write to serial port {}.", path);
    return nullptr;
  }
  return std::unique_ptr<Widget>(new Widget(std::move(port), path));
}

std::string Widget::name() const { return "the DMX USB Pro on " + _path; }

bool Widget::read(std::vector<Message> &messages,
                  std::chrono::milliseconds most) {
  std::string bytes;
  if (!_port->read(bytes, most))
    return false;
  messages = _reader.feed(bytes);
  _answered = _answered || !messages.empty();
  return true;
}

bool Widget::isSilent() const {
  return !_answered && Clock::now() - _asked > kAnswers;
}

std::string Widget::whatIsSilent() const {
  return std::format("Nothing on {} answers as a DMX USB Pro does. A plain "
                     "adapter, such as an Open DMX USB, is not supported.",
                     _path);
}

} // namespace PhDmxUsbPro
