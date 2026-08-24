#pragma once

#include <PhRfidProvider.hpp>
#include <memory>
#include <string>
#include <vector>

// Reader chips this plugin drives itself.
//
// A finished PC/SC reader announces what it is and speaks a standard protocol;
// these do neither, so the provider looks for them. A Port-100 is found by its
// USB id -- the same question an MFRC522 provider will answer by probing its
// SPI bus for a version register.
class PhPort100Provider : public PhRfidProvider {
public:
  static constexpr const char *kName = "port100";

  std::string name() const override;
  std::vector<PhRfidReaderInfo> listReaders() const override;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id) override;
};

// MFRC522 boards wired to the pin header.
//
// ⚠️ A chip soldered to SPI cannot announce itself, so the provider asks: it
// opens each conventional bus and reads the version register. That costs an
// exclusive claim on the bus, so it is done once and remembered -- probing
// every time the dropdown opens would fight whichever reader is already
// running, and lose or win at random.
class PhMfrc522Provider : public PhRfidProvider {
public:
  static constexpr const char *kName = "mfrc522";

  std::string name() const override;
  std::vector<PhRfidReaderInfo> listReaders() const override;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id) override;

  // Re-run the probe. What a "rescan" button would call.
  void rescan();

private:
  void probeOnce() const;

  struct Probe;
  mutable std::shared_ptr<Probe> _probe;
};

// RDM6300 modules on serial ports.
//
// ⚠️ Nothing here is discovered. The ports come from PhRfidChipSettings,
// because a module that only transmits cannot be asked whether it is there.
// openReader() still accepts any device path, so one can be named by hand in
// the reader field without being declared first.
class PhRdm6300Provider : public PhRfidProvider {
public:
  static constexpr const char *kName = "rdm6300";

  std::string name() const override;
  std::vector<PhRfidReaderInfo> listReaders() const override;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id) override;
};

// PN532 modules on serial ports.
//
// Between the other two in how it is found: the port has to be declared, like
// an RDM6300's, but unlike one it can then be *checked* -- the chip answers a
// firmware query. So a declared port that has nothing on it simply does not
// appear, rather than becoming a reader that fails when someone selects it.
class PhPn532Provider : public PhRfidProvider {
public:
  static constexpr const char *kName = "pn532";

  std::string name() const override;
  std::vector<PhRfidReaderInfo> listReaders() const override;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id) override;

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
class PhWedgeProvider : public PhRfidProvider {
public:
  static constexpr const char *kName = "wedge";

  std::string name() const override;
  std::vector<PhRfidReaderInfo> listReaders() const override;
  std::unique_ptr<PhRfidReader> openReader(const std::string &id) override;
};
