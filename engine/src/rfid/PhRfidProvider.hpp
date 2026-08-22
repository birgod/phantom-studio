#pragma once

#include "PhApi.hpp"
#include "PhRfid.hpp"
#include <chrono>
#include <memory>
#include <string>
#include <vector>

// Raw reader handles. A handle is exclusively owned by whoever opened it
// (PhRfidServer), blocking/synchronous by design -- the same contract as
// PhSerialPort and PhGpioLine. Concrete handles live in the backend
// (PhantomLogicalAccess for finished readers, PhantomRfidChip for reader ICs
// wired to the pin header, or the built-in mock).
//
// Every method of one handle is called from that reader's own thread inside
// PhRfidServer, so an implementation needs no locking of its own.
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
  // rather than pure so a backend can answer only what it can do -- the same
  // reason PhPeripheralProvider's open* factories return nullptr by default. A
  // reader that only ever yields a UID overrides none of these.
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

// A source of readers. Plugins implement this and register an instance with
// PhRfidServer, mirroring PhPeripheralProvider / PhAiProvider.
//
// Unlike the pin header, RFID providers are not mutually exclusive: a machine
// can have a USB reader and an MFRC522 on SPI at the same time, and both belong
// in the dropdown. So every registered provider stays live and readers are
// addressed by id -- there is no "active provider" here.
class PH_API PhRfidProvider {
public:
  virtual ~PhRfidProvider() = default;

  virtual std::string name() const = 0; // "mock" / "logicalaccess" / "mfrc522"

  // Readers this backend can currently open, with provider-local ids. A
  // finished reader announces itself over USB; a reader IC soldered to SPI does
  // not, so that backend probes and caches instead (see PhantomRfidChip).
  virtual std::vector<PhRfidReaderInfo> listReaders() const = 0;

  // Open one of the ids from listReaders(). Null when it cannot be opened.
  virtual std::unique_ptr<PhRfidReader> openReader(const std::string &id) = 0;
};
