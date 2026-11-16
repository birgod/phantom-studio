#pragma once

#include <device/rfid/PhRfidReader.hpp>

#include <memory>
#include <string>
#include <vector>

// Reader chips this plugin drives itself: how each kind is found and opened.
// Each is wrapped in a device asset type (PhRfidChipDevices.hpp), which is what
// a project uses; these only answer "which are there" and "open this one".
//
// A finished PC/SC reader announces what it is and speaks a standard protocol;
// these do neither, so the provider looks for them. A Port-100 is found by its
// USB id.
//
// (An MFRC522 has no finder: a chip on a pin header's SPI bus is named by the
// header device and the bus it is wired to -- PhMfrc522ReaderResource.)
class PhPort100Provider {
public:
  static constexpr const char *kName = "port100";

  std::string name() const;
  std::vector<PhRfidReaderInfo> listReaders() const;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id);
};

// RDM6300 modules on serial ports.
//
// ⚠️ Nothing here is discovered. The ports come from PhRfidChipSettings,
// because a module that only transmits cannot be asked whether it is there.
// openReader() still accepts any device path, so one can be named by hand in
// the reader field without being declared first.
class PhRdm6300Provider {
public:
  static constexpr const char *kName = "rdm6300";

  std::string name() const;
  std::vector<PhRfidReaderInfo> listReaders() const;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id);
};

// PN532 modules on serial ports.
//
// Between the other two in how it is found: the port has to be declared, like
// an RDM6300's, but unlike one it can then be *checked* -- the chip answers a
// firmware query. So a declared port that has nothing on it simply does not
// appear, rather than becoming a reader that fails when someone selects it.
class PhPn532Provider {
public:
  static constexpr const char *kName = "pn532";

  std::string name() const;
  std::vector<PhRfidReaderInfo> listReaders() const;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id);

  void rescan();

private:
  void probeOnce() const;

  struct Probe;
  mutable std::shared_ptr<Probe> _probe;
};

// Keyboard-wedge readers.
//
// The fifth way of being found, and the only one where finding is dangerous:
// these present as keyboards, so a wrong match means grabbing the user's
// actual keyboard. Candidates therefore come from a narrow name match, plus
// whatever the settings name explicitly.
class PhWedgeProvider {
public:
  static constexpr const char *kName = "wedge";

  std::string name() const;
  std::vector<PhRfidReaderInfo> listReaders() const;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id);
};
