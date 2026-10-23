#pragma once

#include "PhRfidChipProvider.hpp"
#include <PhRfidReaderResource.hpp>
#include <memory>
#include <mutex>
#include <string>

// The reader chips this plugin drives, as device assets (New Asset > Device).
// Each is the engine's RFID reader device -- a Tag sensor and RFID access --
// with one setting of its own: which reader of its kind, from what its finder
// (PhRfidChipProvider.hpp) can see. Empty takes the first one found.
//
// Everything else -- the polling thread, the tag history, memory access on the
// reader's thread, retrying an unplugged reader -- is PhRfidReaderResource's.

// What every chip device of this plugin is, so finalize() can stop exactly
// these and none of another plugin's.
class PhRfidChipReaderBase : public PhRfidReaderResource {
public:
  // The reader, as its finder names it ("054c:06c3@1.4", "/dev/ttyS0").
  virtual std::string getReader() const = 0;
  virtual void setReader(const std::string &id) = 0;
  // "id\tname" per line, for the property's dropdown (options_method).
  virtual std::string getReaderListStr() const = 0;
};

template <typename Finder>
class PhRfidChipReaderResource : public PhRfidChipReaderBase {
public:
  ~PhRfidChipReaderResource() override { stopReader(); }

  std::string getReader() const override {
    std::lock_guard<std::mutex> lock(_mutex);
    return _reader;
  }

  void setReader(const std::string &id) override {
    {
      std::lock_guard<std::mutex> lock(_mutex);
      if (_reader == id)
        return;
      _reader = id;
    }
    readerChanged();
    notifyPropertyChanged("reader");
  }

  std::string getReaderListStr() const override {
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
// MFRC522 boards on a pin header's SPI bus.
class PhMfrc522ReaderResource
    : public PhRfidChipReaderResource<PhMfrc522Provider> {};
// RDM6300 125 kHz modules on a serial port.
class PhRdm6300ReaderResource
    : public PhRfidChipReaderResource<PhRdm6300Provider> {};
// PN532 modules on a serial port.
class PhPn532ReaderResource : public PhRfidChipReaderResource<PhPn532Provider> {
};
// Readers that present as a keyboard.
class PhWedgeReaderResource : public PhRfidChipReaderResource<PhWedgeProvider> {
};
