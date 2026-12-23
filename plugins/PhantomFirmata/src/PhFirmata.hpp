#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

// Firmata 2.x (github.com/firmata/protocol): what a microcontroller that runs
// StandardFirmata is told and says, on the pattern of MIDI messages. Every byte
// inside a message is 7 bits; larger numbers go as several, the low bits
// first.
namespace PhFirmata {

enum Mode : int {
  Input = 0,
  Output = 1,
  Analog = 2,
  Pwm = 3,
  Servo = 4,
  I2c = 6,
  Pullup = 11,
};

enum Kind : uint8_t {
  DigitalPort = 0x90, // + the port, 8 pins each
  ReportAnalog = 0xC0,
  ReportPort = 0xD0,
  AnalogValue = 0xE0, // + the channel in, the pin out
  Sysex = 0xF0,       // its first byte says which
  SetMode = 0xF4,
  Version = 0xF9,
};

enum Feature : uint8_t {
  MappingQuery = 0x69,
  MappingResponse = 0x6A,
  CapabilityQuery = 0x6B,
  CapabilityResponse = 0x6C,
  ExtendedAnalog = 0x6F,
  ServoConfig = 0x70,
  Text = 0x71,
  I2cRequest = 0x76,
  I2cReply = 0x77,
  I2cConfig = 0x78,
  Firmware = 0x79,
  SamplingInterval = 0x7A,
};

struct Pin {
  std::map<int, int> modes; // what it can do, and to how many bits
  int channel = -1;         // of an analog input

  bool can(int mode) const { return modes.contains(mode); }
};

struct Message {
  uint8_t kind = 0;
  int channel = 0; // the port, or the analog input
  // As it was sent, for Sysex without its first byte, which is `feature`.
  std::string data;
  uint8_t feature = 0;
};

// Messages out of a line's bytes, in any pieces. What is not one, such as what
// a boot loader prints, is skipped.
class Reader {
public:
  std::vector<Message> feed(const std::string &bytes);

private:
  uint8_t _kind = 0; // 0: between messages
  int _channel = 0;
  std::string _data;
};

// ── What it is told ───────────────────────────────────────────────────────
std::string setMode(int pin, int mode);
std::string digitalPort(int port, uint8_t levels);
std::string analogValue(int pin, uint32_t value);
std::string reportPort(int port);
std::string reportAnalog(int channel, bool on);
std::string askVersion();
std::string askFirmware();
std::string askPins();
std::string samplingInterval(int milliseconds);
std::string servoConfig(int pin, int minPulse, int maxPulse);
std::string i2cConfig();
std::string i2cWrite(int address, const std::string &bytes);
// With a register, that is written first, and the read follows without letting
// go of the bus.
std::string i2cRead(int address, std::optional<uint8_t> from, size_t count);

// ── What it says ──────────────────────────────────────────────────────────
int numberIn(const std::string &data, size_t at = 0); // 14 bits
std::string bytesIn(const std::string &data, size_t from = 0);
// "StandardFirmata 2.5", from a Firmware message.
std::string firmwareIn(const std::string &data);
std::vector<Pin> pinsIn(const std::string &capabilities);
void readMapping(const std::string &mapping, std::vector<Pin> &pins);

} // namespace PhFirmata
