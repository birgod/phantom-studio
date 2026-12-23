#pragma once

#include "PhDmxPackets.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// The ENTTEC DMX USB Pro, and the interfaces that speak as it does: a DMX
// socket on a USB lead, seen as a serial port, with messages between 7E and E7
// (DMX USB Pro Widget API 1.44). It repeats what it was last sent by itself,
// and one universe goes in or out of it, not both at once.
namespace PhDmxUsbPro {

enum Label : uint8_t {
  Parameters = 3, // asked and answered; leaves the output going
  Received = 5,   // from it: DMX that came in
  Send = 6,       // the output is this from now on
  ReceiveMode = 8,
};

struct Message {
  int label = 0;
  std::string data;
};

std::string message(int label, const std::string &data);

std::string askParameters();
// The whole universe, for the output.
std::string send(const PhDmxUniverse &levels);
// Turns it to listening, and has it pass on every frame, also one that says
// what the last one did: that is how silence is told from a still picture.
std::string listen();

// The levels in a Received message. Nothing when it is another, when it was
// damaged on its way, or when it is not levels (another start code: RDM).
std::optional<PhDmxPacket> received(const Message &message);

// Messages out of the bytes as they come, in pieces of any size. What lies
// between them, or is none after all, is passed over.
class Reader {
public:
  std::vector<Message> feed(const std::string &bytes);

private:
  std::string _rest;
};

// The serial port it is on, as far as it is needed: a test has its own.
class Port {
public:
  virtual ~Port() = default;
  virtual bool write(const std::string &bytes) = 0;
  // What came within `most`: maybe nothing. False when the port is gone.
  virtual bool read(std::string &bytes, std::chrono::milliseconds most) = 0;
};
// Null when it cannot be opened.
using Opener = std::function<std::unique_ptr<Port>(const std::string &path)>;
std::unique_ptr<Port> openSerial(const std::string &path);

// An interface that is open: knows whether it is one at all.
class Widget {
public:
  using Clock = std::chrono::steady_clock;

  // Null with `why` when the port cannot be opened.
  static std::unique_ptr<Widget>
  open(const Opener &opener, const std::string &path, std::string &why);

  // "the DMX USB Pro on COM3"
  std::string name() const;
  bool write(const std::string &bytes) { return _port->write(bytes); }
  // What it said within `most`. False when it is gone.
  bool read(std::vector<Message> &messages, std::chrono::milliseconds most);
  // It was asked and did not answer: something else is on that port.
  bool isSilent() const;
  // For a person, when it is.
  std::string whatIsSilent() const;

private:
  Widget(std::unique_ptr<Port> port, std::string path)
      : _port(std::move(port)), _path(std::move(path)) {}

  std::unique_ptr<Port> _port;
  std::string _path;
  Reader _reader;
  Clock::time_point _asked = Clock::now();
  bool _answered = false;
};

} // namespace PhDmxUsbPro
