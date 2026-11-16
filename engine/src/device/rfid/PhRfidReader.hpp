#pragma once

#include "device/rfid/PhRfid.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <string>

// A raw reader handle: what a plugin writes for each kind of reader it drives
// (a Port-100 over USB, an MFRC522 on SPI, a PC/SC reader through
// liblogicalaccess), and nothing more. Everything around it -- the thread that
// polls the field, the tag sensor, the queue memory access waits in -- is
// PhRfidReaderResource's, written once.
//
// A handle is exclusively owned by the resource that opened it and is
// blocking/synchronous by design, the same contract as PhSerialPort and
// PhGpioLine: every method is called from that reader's own thread, so an
// implementation needs no locking of its own.
class PH_API PhRfidReader {
public:
  virtual ~PhRfidReader() = default;

  // Block until a tag is presented or `timeout` elapses. False on timeout or
  // error; `tag` is only written on true.
  virtual bool waitInsertion(std::chrono::milliseconds timeout,
                             PhRfidTag &tag) = 0;
  // Block until the present tag leaves or `timeout` elapses.
  virtual bool waitRemoval(std::chrono::milliseconds timeout) = 0;

  // Memory access against the tag currently in the field. Unimplemented here
  // rather than pure so a backend can answer only what it can do. A reader
  // that only ever yields a UID overrides none of these.
  virtual bool readBlocks(int block, int count, const PhRfidKeyBytes &key,
                          std::string &out) {
    (void)block;
    (void)count;
    (void)key;
    (void)out;
    return false;
  }
  virtual bool writeBlocks(int block, const std::string &data,
                           const PhRfidKeyBytes &key) {
    (void)block;
    (void)data;
    (void)key;
    return false;
  }

  // The escape hatch for cards that cannot be addressed as blocks at all
  // (DESFire applications and files, ISO7816). Raw bytes in, raw bytes back.
  virtual bool transmitApdu(const std::string &tx, std::string &rx) {
    (void)tx;
    (void)rx;
    return false;
  }
};
