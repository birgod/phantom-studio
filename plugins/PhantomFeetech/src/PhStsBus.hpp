#pragma once

#include "PhStsProtocol.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

class PhSerialPort;

// Where the bytes go. Abstract so the bus can be tested against servos that
// are not there (a virtual bus answering as they would), and so it does not
// care what adapter is at the other end.
class PhStsTransport {
public:
  virtual ~PhStsTransport() = default;
  virtual bool write(const std::string &bytes) = 0;
  // Append whatever arrives within `timeout`, returning as soon as anything
  // does. The count appended, 0 on timeout, -1 when the line is gone.
  virtual long read(std::string &into, std::chrono::milliseconds timeout) = 0;
  // Drop what has arrived and not been read.
  virtual void discardInput() {}
};

// A serial port: a USB adapter (COM3, /dev/ttyACM0) or a header UART.
class PhStsSerialTransport : public PhStsTransport {
public:
  PhStsSerialTransport();
  ~PhStsSerialTransport() override;

  bool open(const std::string &port, int baud);

  bool write(const std::string &bytes) override;
  long read(std::string &into, std::chrono::milliseconds timeout) override;
  void discardInput() override;

private:
  std::unique_ptr<PhSerialPort> _port;
};

// Request and answer over one bus. Not thread safe: one thread drives a bus.
//
// Some adapters hear their own transmission on the shared wire. The first
// packet back that is exactly what was just sent is passed over, so an echoed
// instruction is never mistaken for a servo's answer. (A broadcast's echo,
// arriving late, is anyone's: its id is 0xFE, which no answer has.)
class PhStsBus {
public:
  enum class Result {
    Ok,
    NoReply, // nothing (or not all) answered in time
    Corrupt, // something answered, but not sense
    Dead,    // the transport failed: unplugged
  };

  explicit PhStsBus(PhStsTransport &transport);

  // How long a servo has to answer.
  void setTimeout(std::chrono::milliseconds timeout) { _timeout = timeout; }

  Result ping(uint8_t id, uint8_t *error = nullptr);
  Result read(uint8_t id, uint8_t address, uint8_t length,
              std::vector<uint8_t> &data, uint8_t *error = nullptr);
  Result write(uint8_t id, uint8_t address, std::span<const uint8_t> data,
               uint8_t *error = nullptr);

  Result read8(uint8_t id, uint8_t address, uint8_t &value);
  Result read16(uint8_t id, uint8_t address, uint16_t &value);
  Result write8(uint8_t id, uint8_t address, uint8_t value);
  Result write16(uint8_t id, uint8_t address, uint16_t value);

  // An EEPROM register: Lock cleared around the write. Answered by the id the
  // servo has after it, which for PhStsRegister::Id is the new one.
  Result writeEeprom8(uint8_t id, uint8_t address, uint8_t value);
  Result writeEeprom16(uint8_t id, uint8_t address, uint16_t value);

  // To every servo in `data` at once; nothing answers, so false only when the
  // transport failed.
  bool
  syncWrite(uint8_t address, uint8_t length,
            const std::vector<std::pair<uint8_t, std::vector<uint8_t>>> &data);

  // `wheels` stopped, then all of `servos` limp. Sent twice: nothing answers a
  // broadcast, so a packet lost on the wire would go unnoticed. False only when
  // the transport failed.
  bool stopAndLimp(const std::vector<uint8_t> &wheels,
                   const std::vector<uint8_t> &servos);

  // `length` bytes at `address` from each of `ids`. What answered is in
  // `data` (and its error byte in `errors`); NoReply when some did not.
  Result syncRead(uint8_t address, uint8_t length, std::span<const uint8_t> ids,
                  std::map<uint8_t, std::vector<uint8_t>> &data,
                  std::map<uint8_t, uint8_t> *errors = nullptr);

  // Status packets thrown away for a bad checksum, since the bus was made.
  int corruptCount() const { return _corrupt; }

private:
  bool send(const std::string &packet);
  // Wait for status packets until `done` says so or the time is up.
  Result receive(const std::function<bool(const PhStsStatus &)> &take,
                 std::chrono::milliseconds timeout);
  // Send and wait for the answer from `id` (or from `alsoFrom`, when >= 0).
  Result exchange(uint8_t id, const std::string &packet, PhStsStatus &status,
                  int alsoFrom = -1);

  PhStsTransport &_transport;
  std::chrono::milliseconds _timeout{20};
  std::string _buffer;
  std::string _echo; // what was sent last, until it comes back
  int _corrupt = 0;
};
