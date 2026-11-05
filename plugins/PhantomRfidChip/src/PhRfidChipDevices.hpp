#pragma once

#include "PhRfidChipProvider.hpp"
#include <PhRef.hpp>
#include <PhResourceClaim.hpp>
#include <PhRfidReaderResource.hpp>
#include <memory>
#include <mutex>
#include <string>

class PhPinAccess;

// The reader chips this plugin drives, as device assets (New Asset > Device).
// Each is the engine's RFID reader device -- a Tag sensor and RFID access --
// with the settings of its own kind: which reader of its kind, from what its
// finder (PhRfidChipProvider.hpp) can see; or, for a chip on a pin header,
// which header and which of its SPI buses.
//
// Everything else -- the polling thread, the tag history, memory access on the
// reader's thread, retrying an unplugged reader -- is PhRfidReaderResource's.

// What every chip device of this plugin is, so finalize() can stop exactly
// these and none of another plugin's.
class PhRfidChipReaderBase : public PhRfidReaderResource {};

template <typename Finder>
class PhRfidChipReaderResource : public PhRfidChipReaderBase {
public:
  ~PhRfidChipReaderResource() override { stopReader(); }

  // The reader, as its finder names it ("054c:06c3/0876716", "/dev/ttyS0").
  // Empty takes the first one found.
  std::string getReader() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _reader;
  }

  void setReader(const std::string &id) {
    {
      std::lock_guard<std::mutex> lock(_mutex);
      if (_reader == id)
        return;
      _reader = id;
    }
    readerChanged();
    notifyPropertyChanged("reader");
  }

  // "id\tname" per line, for the property's dropdown (options_method).
  std::string getReaderListStr() const {
    std::string list;
    for (const PhRfidReaderInfo &info : readers()) {
      if (!list.empty())
        list += '\n';
      list += info.id + "\t" + info.name;
    }
    return list;
  }

protected:
  std::unique_ptr<PhRfidReader> openReader() override {
    std::string id = getReader();
    if (id.empty()) {
      const auto found = readers();
      if (found.empty())
        return nullptr;
      id = found.front().id;
    }
    std::lock_guard<std::mutex> lock(_finderMutex);
    return _finder.openReader(id);
  }

private:
  // The finders keep probe caches, and the dropdown (editor thread) and the
  // reader thread both ask them.
  std::vector<PhRfidReaderInfo> readers() const {
    std::lock_guard<std::mutex> lock(_finderMutex);
    return _finder.listReaders();
  }

  mutable std::mutex _mutex;
  std::string _reader;
  mutable std::mutex _finderMutex;
  mutable Finder _finder;
};

// Sony RC-S380 and other NFC Port-100 readers on USB.
class PhPort100ReaderResource
    : public PhRfidChipReaderResource<PhPort100Provider> {};
// RDM6300 125 kHz modules on a serial port.
class PhRdm6300ReaderResource
    : public PhRfidChipReaderResource<PhRdm6300Provider> {};
// PN532 modules on a serial port.
class PhPn532ReaderResource : public PhRfidChipReaderResource<PhPn532Provider> {
};
// Readers that present as a keyboard.
class PhWedgeReaderResource : public PhRfidChipReaderResource<PhWedgeProvider> {
};

// MFRC522 boards on a pin header's SPI bus.
//
// A chip soldered to SPI cannot introduce itself, so it is not looked for: it
// is named by where it is wired -- the header device and the bus and chip
// select on it -- the way a person wiring it would say. The header is in use
// for as long as this reader is.
class PhMfrc522ReaderResource : public PhRfidChipReaderBase {
public:
  PhMfrc522ReaderResource();
  ~PhMfrc522ReaderResource() override;

  // The pin header: any device that offers pins.
  PhSharedRef<PhDeviceResource> getHeader() const;
  void setHeader(PhSharedRef<PhDeviceResource> header);

  int getBus() const;
  void setBus(int bus);
  int getChipSelect() const;
  void setChipSelect(int chipSelect);

protected:
  std::unique_ptr<PhRfidReader> openReader() override;
  void onEnable() override;
  void onDisable() override;

private:
  // The header and its claim are the editing thread's; the reader thread
  // reads the snapshot below.
  PhResourceClaim<PhDeviceResource> _header;

  mutable std::mutex _mutex;
  std::shared_ptr<PhPinAccess> _pins;
  int _bus = 0;
  int _chipSelect = 0;
};
