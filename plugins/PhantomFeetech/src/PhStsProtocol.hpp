#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

// Feetech's serial bus servo protocol, as the STS / SMS series speak it (the
// STS3215 of the SO-100 arm and LeKiwi). Half duplex, one wire, 1 Mbps by
// default: the host sends an instruction to one servo (or to all, as 0xFE)
// and the servo it named answers with a status packet.
//
//   FF FF  id  length  instruction  parameters...  checksum   (host)
//   FF FF  id  length  error        parameters...  checksum   (servo)
//
// `length` counts what follows it; the checksum is the inverted low byte of
// the sum of everything after the FF FF. Values wider than a byte are little
// endian. Everything a servo is -- its id, mode, goal, where it is -- is a
// register in its control table, read and written by address.
//
// Only what these servos need is here; SCS (big endian) is not.

inline constexpr uint8_t kPhStsBroadcast = 0xFE;

enum class PhStsInstruction : uint8_t {
  Ping = 0x01,
  Read = 0x02,
  Write = 0x03,
  SyncRead = 0x82,  // one register span from several servos, each answering
  SyncWrite = 0x83, // one register span to several servos, none answering
};

// The STS3215 control table. Up to 39 it is EEPROM -- kept through power
// off, written only with Lock cleared, and worn by writing -- after that RAM.
namespace PhStsRegister {
inline constexpr uint8_t ModelNumber = 3; // 2 bytes
inline constexpr uint8_t Id = 5;
inline constexpr uint8_t BaudRate = 6;
inline constexpr uint8_t ReturnDelay = 7;   // 2 us units before answering
inline constexpr uint8_t MinPosition = 9;   // 2 bytes
inline constexpr uint8_t MaxPosition = 11;  // 2 bytes
inline constexpr uint8_t HomingOffset = 31; // 2 bytes, sign bit 11
inline constexpr uint8_t PGain = 21;        // the position loop's gains
inline constexpr uint8_t DGain = 22;
inline constexpr uint8_t IGain = 23;
inline constexpr uint8_t OperatingMode = 33;
// Overload protection: above OverloadTorque % for ProtectionTime (10 ms
// units), the servo gives way to ProtectiveTorque % and reports overload.
inline constexpr uint8_t ProtectiveTorque = 34;
inline constexpr uint8_t ProtectionTime = 35;
inline constexpr uint8_t OverloadTorque = 36;
inline constexpr uint8_t TorqueEnable = 40;
inline constexpr uint8_t Acceleration = 41;
inline constexpr uint8_t GoalPosition = 42; // 2 bytes, sign bit 15
inline constexpr uint8_t GoalVelocity = 46; // 2 bytes, sign bit 15
inline constexpr uint8_t TorqueLimit = 48;  // 2 bytes, 0..1000 of the most
inline constexpr uint8_t Lock = 55;
inline constexpr uint8_t PresentPosition = 56;    // 2 bytes, sign bit 15
inline constexpr uint8_t PresentVelocity = 58;    // 2 bytes, sign bit 15
inline constexpr uint8_t PresentLoad = 60;        // 2 bytes, sign bit 10
inline constexpr uint8_t PresentVoltage = 62;     // 0.1 V
inline constexpr uint8_t PresentTemperature = 63; // degrees C
inline constexpr uint8_t PresentCurrent = 69;     // 2 bytes, sign bit 15
} // namespace PhStsRegister

// Where a servo is and how it is doing, read in one span each cycle: position
// through current.
inline constexpr uint8_t kPhStsStateLength =
    PhStsRegister::PresentCurrent + 2 - PhStsRegister::PresentPosition;

// What the state registers count in. Load is thousandths of the most the servo
// pushes (sign bit 10); current is the memory table's 6.5 mA a unit, which a
// test rig checks against a meter.
inline constexpr float kPhStsVoltsPerUnit = 0.1f;
inline constexpr float kPhStsAmpsPerUnit = 0.0065f;

// Operating modes (PhStsRegister::OperatingMode).
enum class PhStsMode : uint8_t {
  Position = 0, // goes to Goal Position and holds it
  Velocity = 1, // turns at Goal Velocity, endlessly -- a wheel
};

// Bits of a status packet's error byte.
namespace PhStsError {
inline constexpr uint8_t Voltage = 0x01;
inline constexpr uint8_t Sensor = 0x02;
inline constexpr uint8_t Temperature = 0x04;
inline constexpr uint8_t Current = 0x08;
inline constexpr uint8_t Load = 0x20;
// Every bit a servo reports: each means it has stopped doing as told.
inline constexpr uint8_t Any = Voltage | Sensor | Temperature | Current | Load;
} // namespace PhStsError

// What an error byte says, in words ("overload, overheated"); empty for 0.
std::string phStsErrorText(uint8_t error);

// A position is 4096 steps a turn; a velocity is in steps per second.
inline constexpr int kPhStsStepsPerTurn = 4096;

// An instruction packet.
std::string phStsPacket(uint8_t id, PhStsInstruction instruction,
                        std::span<const uint8_t> parameters = {});

// SYNC WRITE: `length` bytes at `address` to each servo, its own bytes each.
std::string phStsSyncWrite(
    uint8_t address, uint8_t length,
    const std::vector<std::pair<uint8_t, std::vector<uint8_t>>> &data);

// SYNC READ: `length` bytes at `address` from each of `ids`, answering in
// that order.
std::string phStsSyncRead(uint8_t address, uint8_t length,
                          std::span<const uint8_t> ids);

// A servo's answer.
struct PhStsStatus {
  uint8_t id = 0;
  uint8_t error = 0;
  std::vector<uint8_t> parameters;
};

// Pull the next whole status packet out of a stream, tolerating partial reads
// and noise: `buffer` is carried between calls and what is consumed is
// removed from it. False when nothing complete is in there yet. A packet
// whose checksum is wrong is skipped, and counted in `corrupt` when given.
bool phStsTakeStatus(std::string &buffer, PhStsStatus &status,
                     int *corrupt = nullptr);

// Two bytes, little endian.
inline uint16_t phStsWord(uint8_t low, uint8_t high) {
  return static_cast<uint16_t>(low | (high << 8));
}
inline std::vector<uint8_t> phStsBytes(uint16_t value) {
  return {static_cast<uint8_t>(value & 0xFF), static_cast<uint8_t>(value >> 8)};
}

// Feetech's signed values are a magnitude with a sign bit, not two's
// complement; which bit depends on the register.
int phStsDecodeSigned(uint16_t raw, int signBit);
uint16_t phStsEncodeSigned(int value, int signBit);
