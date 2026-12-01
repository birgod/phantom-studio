#include "PhStsBus.hpp"

#include <serial/PhSerialPort.hpp>

#include <algorithm>

using Clock = std::chrono::steady_clock;

PhStsSerialTransport::PhStsSerialTransport()
    : _port(std::make_unique<PhSerialPort>()) {}

PhStsSerialTransport::~PhStsSerialTransport() = default;

bool PhStsSerialTransport::open(const std::string &port, int baud) {
  PhSerialConfig config;
  config.baud = baud;
  return _port->open(port, config);
}

bool PhStsSerialTransport::write(const std::string &bytes) {
  return _port->write(bytes) == static_cast<long>(bytes.size());
}

long PhStsSerialTransport::read(std::string &into,
                                std::chrono::milliseconds timeout) {
  std::string chunk;
  const long n = _port->readFor(chunk, timeout);
  if (n > 0)
    into += chunk;
  return n;
}

void PhStsSerialTransport::discardInput() { _port->discardInput(); }

PhStsBus::PhStsBus(PhStsTransport &transport) : _transport(transport) {}

bool PhStsBus::send(const std::string &packet) {
  // A late answer to an earlier request that timed out is not this one's.
  _buffer.clear();
  _transport.discardInput();
  _echo = packet;
  return _transport.write(packet);
}

PhStsBus::Result
PhStsBus::receive(const std::function<bool(const PhStsStatus &)> &take,
                  std::chrono::milliseconds timeout) {
  const int corruptBefore = _corrupt;
  const auto deadline = Clock::now() + timeout;
  for (;;) {
    PhStsStatus status;
    while (phStsTakeStatus(_buffer, status, &_corrupt)) {
      // An instruction reads as a status packet (its instruction byte where
      // the error is); the first one that is exactly what was sent is ours.
      if (!_echo.empty() &&
          phStsPacket(status.id, static_cast<PhStsInstruction>(status.error),
                      status.parameters) == _echo) {
        _echo.clear();
        continue;
      }
      if (take(status))
        return Result::Ok;
    }
    const auto left =
        std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
    if (left.count() <= 0)
      return _corrupt != corruptBefore ? Result::Corrupt : Result::NoReply;
    if (_transport.read(_buffer, left) < 0)
      return Result::Dead;
  }
}

PhStsBus::Result PhStsBus::exchange(uint8_t id, const std::string &packet,
                                    PhStsStatus &status, int alsoFrom) {
  if (!send(packet))
    return Result::Dead;
  return receive(
      [&](const PhStsStatus &answer) {
        if (answer.id != id && answer.id != alsoFrom)
          return false; // someone else's, late
        status = answer;
        return true;
      },
      _timeout);
}

PhStsBus::Result PhStsBus::ping(uint8_t id, uint8_t *error) {
  PhStsStatus status;
  const Result result =
      exchange(id, phStsPacket(id, PhStsInstruction::Ping), status);
  if (result == Result::Ok && error)
    *error = status.error;
  return result;
}

PhStsBus::Result PhStsBus::read(uint8_t id, uint8_t address, uint8_t length,
                                std::vector<uint8_t> &data, uint8_t *error) {
  const uint8_t parameters[] = {address, length};
  PhStsStatus status;
  const Result result =
      exchange(id, phStsPacket(id, PhStsInstruction::Read, parameters), status);
  if (result != Result::Ok)
    return result;
  if (status.parameters.size() != length)
    return Result::Corrupt;
  data = std::move(status.parameters);
  if (error)
    *error = status.error;
  return Result::Ok;
}

PhStsBus::Result PhStsBus::write(uint8_t id, uint8_t address,
                                 std::span<const uint8_t> data,
                                 uint8_t *error) {
  std::vector<uint8_t> parameters = {address};
  parameters.insert(parameters.end(), data.begin(), data.end());
  // A new id may be answered by already.
  const int newId =
      address == PhStsRegister::Id && data.size() == 1 ? data[0] : -1;
  PhStsStatus status;
  const Result result = exchange(
      id, phStsPacket(id, PhStsInstruction::Write, parameters), status, newId);
  if (result == Result::Ok && error)
    *error = status.error;
  return result;
}

PhStsBus::Result PhStsBus::read8(uint8_t id, uint8_t address, uint8_t &value) {
  std::vector<uint8_t> data;
  const Result result = read(id, address, 1, data);
  if (result == Result::Ok)
    value = data[0];
  return result;
}

PhStsBus::Result PhStsBus::read16(uint8_t id, uint8_t address,
                                  uint16_t &value) {
  std::vector<uint8_t> data;
  const Result result = read(id, address, 2, data);
  if (result == Result::Ok)
    value = phStsWord(data[0], data[1]);
  return result;
}

PhStsBus::Result PhStsBus::write8(uint8_t id, uint8_t address, uint8_t value) {
  const uint8_t data[] = {value};
  return write(id, address, data);
}

PhStsBus::Result PhStsBus::write16(uint8_t id, uint8_t address,
                                   uint16_t value) {
  const auto data = phStsBytes(value);
  return write(id, address, data);
}

PhStsBus::Result PhStsBus::writeEeprom8(uint8_t id, uint8_t address,
                                        uint8_t value) {
  Result result = write8(id, PhStsRegister::Lock, 0);
  if (result != Result::Ok)
    return result;
  result = write8(id, address, value);
  if (result != Result::Ok)
    return result;
  const uint8_t now = address == PhStsRegister::Id ? value : id;
  return write8(now, PhStsRegister::Lock, 1);
}

PhStsBus::Result PhStsBus::writeEeprom16(uint8_t id, uint8_t address,
                                         uint16_t value) {
  Result result = write8(id, PhStsRegister::Lock, 0);
  if (result != Result::Ok)
    return result;
  result = write16(id, address, value);
  if (result != Result::Ok)
    return result;
  return write8(id, PhStsRegister::Lock, 1);
}

bool PhStsBus::syncWrite(
    uint8_t address, uint8_t length,
    const std::vector<std::pair<uint8_t, std::vector<uint8_t>>> &data) {
  if (data.empty())
    return true;
  return send(phStsSyncWrite(address, length, data));
}

bool PhStsBus::stopAndLimp(const std::vector<uint8_t> &wheels,
                           const std::vector<uint8_t> &servos) {
  std::vector<std::pair<uint8_t, std::vector<uint8_t>>> stopped, limp;
  for (const uint8_t id : wheels)
    stopped.push_back({id, phStsBytes(phStsEncodeSigned(0, 15))});
  for (const uint8_t id : servos)
    limp.push_back({id, {0}});
  bool sent = true;
  for (int i = 0; i < 2; ++i) {
    sent = syncWrite(PhStsRegister::GoalVelocity, 2, stopped) && sent;
    sent = syncWrite(PhStsRegister::TorqueEnable, 1, limp) && sent;
  }
  return sent;
}

PhStsBus::Result
PhStsBus::syncRead(uint8_t address, uint8_t length,
                   std::span<const uint8_t> ids,
                   std::map<uint8_t, std::vector<uint8_t>> &data,
                   std::map<uint8_t, uint8_t> *errors) {
  data.clear();
  if (errors)
    errors->clear();
  if (ids.empty())
    return Result::Ok;
  if (!send(phStsSyncRead(address, length, ids)))
    return Result::Dead;
  // Each answers in turn after the one before it: a millisecond apiece is
  // generous at 1 Mbps, and the timeout covers the wait for the first.
  const auto timeout = _timeout + std::chrono::milliseconds(ids.size());
  const Result result = receive(
      [&](const PhStsStatus &answer) {
        if (std::find(ids.begin(), ids.end(), answer.id) != ids.end() &&
            answer.parameters.size() == length) {
          data[answer.id] = answer.parameters;
          if (errors)
            (*errors)[answer.id] = answer.error;
        }
        return data.size() == ids.size();
      },
      timeout);
  return result;
}
