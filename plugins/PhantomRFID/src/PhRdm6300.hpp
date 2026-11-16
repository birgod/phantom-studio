#pragma once

#include <device/rfid/PhRfidReader.hpp>

#include <chrono>
#include <memory>
#include <string>

class PhSerialServer;

// RDM6300 -- a 125 kHz EM4100 reader on a UART.
//
// The odd one out among the chips here. It is not asked anything: it holds its
// tongue until a tag comes near and then repeats the tag's identity over the
// serial line, a few times a second, for as long as the tag is there. So there
// is no probe, no activation, no memory and no write -- and a departure is not
// a poll that failed but a silence that lasted.
//
//   0x02  '1' 'A' ... (10 hex digits)  'C' '7' (checksum)  0x03
//         \__ five bytes: version + four of identity __/
//
// The identity is those five bytes: it is what the tag transmits, and what the
// number printed on a fob refers to.

// One decoded frame. `uid` is the five bytes as uppercase hex.
struct PhRdm6300Frame {
  std::string uid;
};

// Pull whole frames out of a stream, tolerating partial reads and noise.
//
// `buffer` is carried between calls and the consumed bytes are removed from
// it, so a caller feeds whatever arrived and asks again. False when nothing
// complete is in there yet.
//
// ⚠️ The checksum is not decoration: a 125 kHz read at the edge of range
// produces plausible-looking frames with a byte wrong, and an installation
// that keys on the identity would act on a tag that was never presented.
bool phRdm6300TakeFrame(std::string &buffer, PhRdm6300Frame &frame);

// Where the bytes come from. Abstract so the framing above can be tested
// without a serial port, and so the reader does not care whether a real
// module or a recording is at the other end.
class PhRdm6300Source {
public:
  virtual ~PhRdm6300Source() = default;
  // Append whatever has arrived since the last call. False on a dead port.
  virtual bool drain(std::string &into) = 0;
};

// The real thing: a serial device subscribed through the engine.
class PhSerialRdm6300Source : public PhRdm6300Source {
public:
  PhSerialRdm6300Source(PhSerialServer &server, std::string path);
  ~PhSerialRdm6300Source() override;

  bool open();
  bool drain(std::string &into) override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

class PhRdm6300Reader : public PhRfidReader {
public:
  explicit PhRdm6300Reader(std::unique_ptr<PhRdm6300Source> source);
  ~PhRdm6300Reader() override;

  bool waitInsertion(std::chrono::milliseconds timeout,
                     PhRfidTag &tag) override;
  bool waitRemoval(std::chrono::milliseconds timeout) override;
  // No memory to read: readBlocks and writeBlocks keep their refusing defaults.

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
