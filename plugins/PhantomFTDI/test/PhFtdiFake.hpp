#pragma once

#include "PhFtdiIo.hpp"

#include <string>
#include <vector>

// A chip that does nothing but remember what it was told.
//
// What actually goes wrong when driving an FTDI part is the command sequence:
// which opcode, in which order, with the direction register in which state.
// None of that needs silicon to check, and all of it is invisible in a build
// that has none -- so the fake answers the sync probe, records every byte
// written, and hands back whatever the test said the chip would say.
class PhFtdiFakeIo : public PhFtdiIo {
public:
  struct BitModeCall {
    unsigned char directions;
    PhFtdiBitMode mode;
  };

  std::string written; // every byte the driver sent, in order
  std::string pending; // what the chip will answer next
  std::vector<BitModeCall> bitModes;
  unsigned char pins = 0; // what readPins() reports
  bool answerSyncProbe = true;

  bool setBitMode(unsigned char directions, PhFtdiBitMode mode) override {
    bitModes.push_back({directions, mode});
    return true;
  }

  bool write(const std::string &bytes) override {
    written += bytes;
    // The MPSSE answers a bad opcode with 0xFA and the byte it could not run.
    if (answerSyncProbe && bytes.size() == 1 &&
        static_cast<unsigned char>(bytes[0]) == 0xAB)
      pending += "\xFA\xAB";
    return true;
  }

  bool read(std::string &into, size_t length) override {
    if (pending.size() < length)
      return false;
    into.append(pending, 0, length);
    pending.erase(0, length);
    return true;
  }

  bool readPins(unsigned char &value) override {
    value = pins;
    return true;
  }

  bool flush() override {
    pending.clear();
    return true;
  }

  std::string lastError() const override { return "fake"; }
};

// Byte-string literals without the char-signedness noise.
inline std::string phFtdiBytes(std::initializer_list<int> values) {
  std::string bytes;
  for (int value : values)
    bytes.push_back(static_cast<char>(value & 0xFF));
  return bytes;
}
