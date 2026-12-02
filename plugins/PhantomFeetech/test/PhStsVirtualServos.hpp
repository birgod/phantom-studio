#pragma once

#include "PhStsBus.hpp"

#include <array>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>

// Servos that are not there, answering as STS3215s would: a control table
// each, instructions parsed off the wire, status packets back. A servo
// holding (torque on) is wherever it was last told to be, at once. A fault set
// on one is in its every answer until it is sent a goal, which clears it -- as
// a real one's overload and overcurrent flags are.
//
// Shared between the test and the driver thread (through a transport made on
// it), so everything is behind one lock.
class PhStsVirtualServos {
public:
  static constexpr uint16_t kModel = 777; // an STS3215

  void add(uint8_t id, uint16_t position = 2048) {
    std::lock_guard<std::mutex> lock(_mutex);
    auto &regs = _servos[id];
    regs.fill(0);
    put16(regs, PhStsRegister::ModelNumber, kModel);
    regs[PhStsRegister::Id] = id;
    regs[PhStsRegister::ReturnDelay] = 250;
    regs[PhStsRegister::Lock] = 1;
    put16(regs, PhStsRegister::PresentPosition, position);
    put16(regs, PhStsRegister::TorqueLimit, 1000);
    regs[PhStsRegister::OverloadTorque] = 80;  // from the factory
    regs[PhStsRegister::PresentVoltage] = 120; // 12.0 V
    regs[PhStsRegister::PresentTemperature] = 30;
  }

  // The error byte its answers carry until its next goal.
  void setFault(uint8_t id, uint8_t error) {
    std::lock_guard<std::mutex> lock(_mutex);
    _faults[id] = error;
  }
  uint8_t fault(uint8_t id) const {
    std::lock_guard<std::mutex> lock(_mutex);
    const auto it = _faults.find(id);
    return it == _faults.end() ? 0 : it->second;
  }

  uint8_t reg(uint8_t id, uint8_t address) const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _servos.at(id)[address];
  }
  uint16_t reg16(uint8_t id, uint8_t address) const {
    std::lock_guard<std::mutex> lock(_mutex);
    const auto &regs = _servos.at(id);
    return phStsWord(regs[address], regs[address + 1]);
  }
  void setReg(uint8_t id, uint8_t address, uint8_t value) {
    std::lock_guard<std::mutex> lock(_mutex);
    _servos.at(id)[address] = value;
  }
  void setReg16(uint8_t id, uint8_t address, uint16_t value) {
    std::lock_guard<std::mutex> lock(_mutex);
    put16(_servos.at(id), address, value);
  }
  bool has(uint8_t id) const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _servos.contains(id);
  }

  // How the line behaves.
  void setEcho(bool echo) {
    std::lock_guard<std::mutex> l(_mutex);
    _echo = echo;
  }
  void setSilent(uint8_t id, bool silent) {
    std::lock_guard<std::mutex> lock(_mutex);
    if (silent)
      _silent.insert(id);
    else
      _silent.erase(id);
  }
  // A write to the homing offset is stored but its answer never comes in
  // time, as a real STS3215's does not.
  void setLateOffsetAnswers(bool late) {
    std::lock_guard<std::mutex> lock(_mutex);
    _lateOffsetAnswers = late;
  }
  void setUnplugged(bool unplugged) {
    {
      std::lock_guard<std::mutex> lock(_mutex);
      _unplugged = unplugged;
    }
    _arrived.notify_all();
  }
  bool unplugged() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _unplugged;
  }
  // Packets a sync write carried, by start address: to see what was sent.
  int syncWrites(uint8_t address) const {
    std::lock_guard<std::mutex> lock(_mutex);
    const auto it = _syncWrites.find(address);
    return it == _syncWrites.end() ? 0 : it->second;
  }

  // ── The wire ───────────────────────────────────────────────────────────
  bool write(const std::string &bytes) {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_unplugged)
      return false;
    if (_echo)
      _line += bytes;
    std::string pending = bytes;
    PhStsStatus packet; // an instruction reads as one: instruction for error
    while (phStsTakeStatus(pending, packet))
      handle(packet);
    _arrived.notify_all();
    return true;
  }

  long read(std::string &into, std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(_mutex);
    _arrived.wait_for(lock, timeout,
                      [&] { return !_line.empty() || _unplugged; });
    if (_unplugged)
      return -1;
    const long n = static_cast<long>(_line.size());
    into += _line;
    _line.clear();
    return n;
  }

  void discardInput() {
    std::lock_guard<std::mutex> lock(_mutex);
    _line.clear();
  }

private:
  using Table = std::array<uint8_t, 256>;

  static void put16(Table &regs, uint8_t address, uint16_t value) {
    regs[address] = static_cast<uint8_t>(value & 0xFF);
    regs[address + 1] = static_cast<uint8_t>(value >> 8);
  }

  void answer(uint8_t id, std::vector<uint8_t> parameters = {}) {
    if (_silent.contains(id))
      return;
    // A status packet is an instruction packet with the error byte in the
    // instruction's place.
    const auto fault = _faults.find(id);
    const uint8_t error = fault == _faults.end() ? 0 : fault->second;
    _line += phStsPacket(id, static_cast<PhStsInstruction>(error), parameters);
  }

  // Store, as a servo would: EEPROM only while unlocked; a goal is where a
  // holding servo is at once, when it is told one (or told to hold).
  void store(Table &regs, uint8_t address, std::span<const uint8_t> data) {
    const int offset = homingOffset(regs);
    for (size_t i = 0; i < data.size(); ++i) {
      const size_t at = address + i;
      if (at < PhStsRegister::TorqueEnable && regs[PhStsRegister::Lock] != 0)
        continue;
      regs[at] = data[i];
    }
    // It reads (encoder - offset) mod 4096: a new offset re-labels the pose.
    if (const int now = homingOffset(regs); now != offset) {
      const int at = phStsWord(regs[PhStsRegister::PresentPosition],
                               regs[PhStsRegister::PresentPosition + 1]);
      put16(regs, PhStsRegister::PresentPosition,
            static_cast<uint16_t>((at + offset - now + 2 * 4096) % 4096));
    }
    if (address >= PhStsRegister::TorqueEnable &&
        address <= PhStsRegister::GoalVelocity + 1)
      settle(regs);
    if (address <= PhStsRegister::GoalPosition + 1 &&
        address + data.size() > PhStsRegister::GoalPosition)
      _faults.erase(regs[PhStsRegister::Id]);
  }

  static int homingOffset(const Table &regs) {
    return phStsDecodeSigned(phStsWord(regs[PhStsRegister::HomingOffset],
                                       regs[PhStsRegister::HomingOffset + 1]),
                             11);
  }

  static void settle(Table &regs) {
    if (!regs[PhStsRegister::TorqueEnable])
      return;
    if (regs[PhStsRegister::OperatingMode] ==
        static_cast<uint8_t>(PhStsMode::Velocity)) {
      regs[PhStsRegister::PresentVelocity] = regs[PhStsRegister::GoalVelocity];
      regs[PhStsRegister::PresentVelocity + 1] =
          regs[PhStsRegister::GoalVelocity + 1];
    } else {
      regs[PhStsRegister::PresentPosition] = regs[PhStsRegister::GoalPosition];
      regs[PhStsRegister::PresentPosition + 1] =
          regs[PhStsRegister::GoalPosition + 1];
    }
  }

  void handle(const PhStsStatus &packet) {
    const auto instruction = static_cast<PhStsInstruction>(packet.error);
    const auto &p = packet.parameters;
    if (instruction == PhStsInstruction::SyncWrite && p.size() >= 2) {
      const uint8_t address = p[0], length = p[1];
      ++_syncWrites[address];
      for (size_t i = 2; i + length < p.size(); i += length + 1) {
        const auto it = _servos.find(p[i]);
        if (it != _servos.end())
          store(it->second, address, {p.data() + i + 1, length});
      }
      return;
    }
    if (instruction == PhStsInstruction::SyncRead && p.size() >= 2) {
      for (size_t i = 2; i < p.size(); ++i) {
        const auto it = _servos.find(p[i]);
        if (it != _servos.end())
          answer(p[i],
                 {it->second.begin() + p[0], it->second.begin() + p[0] + p[1]});
      }
      return;
    }
    // Addressed to one: it answers by the id it has after the instruction.
    auto it = _servos.find(packet.id);
    if (it == _servos.end())
      return;
    Table &regs = it->second;
    switch (instruction) {
    case PhStsInstruction::Ping:
      answer(packet.id);
      break;
    case PhStsInstruction::Read:
      if (p.size() == 2)
        answer(packet.id, {regs.begin() + p[0], regs.begin() + p[0] + p[1]});
      break;
    case PhStsInstruction::Write: {
      if (p.empty())
        break;
      store(regs, p[0], {p.data() + 1, p.size() - 1});
      const uint8_t now = regs[PhStsRegister::Id];
      if (now != packet.id) {
        Table moved = regs;
        _servos.erase(it);
        _servos[now] = moved;
      }
      if (!(_lateOffsetAnswers && p[0] == PhStsRegister::HomingOffset))
        answer(now);
      break;
    }
    default:
      break;
    }
  }

  mutable std::mutex _mutex;
  std::condition_variable _arrived;
  bool _lateOffsetAnswers = false;
  std::map<uint8_t, Table> _servos;
  std::string _line; // what the host has to read
  bool _echo = false;
  bool _unplugged = false;
  std::set<uint8_t> _silent;
  std::map<uint8_t, int> _syncWrites;
  std::map<uint8_t, uint8_t> _faults;
};

// A transport onto virtual servos; many can be made on one set, as a port is
// opened again.
class PhStsVirtualTransport : public PhStsTransport {
public:
  explicit PhStsVirtualTransport(std::shared_ptr<PhStsVirtualServos> servos)
      : _servos(std::move(servos)) {}

  bool write(const std::string &bytes) override {
    return _servos->write(bytes);
  }
  long read(std::string &into, std::chrono::milliseconds timeout) override {
    return _servos->read(into, timeout);
  }
  void discardInput() override { _servos->discardInput(); }

private:
  std::shared_ptr<PhStsVirtualServos> _servos;
};
