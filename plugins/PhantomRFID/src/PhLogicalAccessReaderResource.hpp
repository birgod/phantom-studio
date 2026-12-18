#pragma once

#include <resource/device/PhRfidReaderResource.hpp>
#include "PhLogicalAccessProvider.hpp"

#include <memory>
#include <mutex>
#include <string>

// A reader reached through liblogicalaccess, as a device asset (New Asset >
// Device > Logical Access Reader): the engine's RFID reader device -- a Tag
// sensor and RFID access -- with one setting of its own, which reader, as
// "<backend>/<reader name>" ("PCSC/ACS ACR122U 00 00"). Empty takes the first
// one found.
class PhLogicalAccessReaderResource : public PhRfidReaderResource {
public:
  ~PhLogicalAccessReaderResource() override;

  std::string reader() const;
  void setReader(const std::string &id);
  // "id\tname" per line, for the property's dropdown (PhMeta::OptionsMethod).
  std::string readerOptions() const;

protected:
  std::unique_ptr<PhRfidReader> openReader() override;

private:
  mutable std::mutex _mutex;
  std::string _reader;
  // LLA's library manager is a process-wide singleton; the dropdown (editor
  // thread) and the reader thread both reach it through this.
  mutable std::mutex _finderMutex;
  mutable PhLogicalAccessProvider _finder;
};
