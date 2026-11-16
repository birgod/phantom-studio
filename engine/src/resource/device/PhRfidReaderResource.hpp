#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>

class PhRfidReader;

// An RFID / NFC reader as a device asset. Everything every reader needs is
// here, written once; a plugin derives a type per kind of reader with that
// reader's settings as properties and implements only openReader().
//
// What it offers:
//   "Tag"     sensor (PhTagSensor): every arrival and departure, kept in a
//             history so a slow consumer misses none
//   "Access"  service (PhRfidAccess): the tag in the field, and memory access
//             run on the reader's thread
//
// While in use it owns one handle and one thread: the thread runs the mailbox
// first (memory requests), then one poll of the field, so a request never
// waits behind more than one poll. A reader that will not open (unplugged, the
// port taken) is tried again every second, logged once.
class PH_API PhRfidReaderResource : public PhDeviceResource {
public:
  // Opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhRfidReaderResource();
  ~PhRfidReaderResource() override;

protected:
  // Open the reader these settings name. Called on the reader thread; null
  // when it cannot be opened now (it is asked again a second later).
  virtual std::unique_ptr<PhRfidReader> openReader() = 0;

  // The thread and the retries are the source's (PhSensorSourceResource): a
  // setting that names another reader calls restartDriver(), a derived type's
  // destructor stopDriver().
  std::unique_ptr<Driver> openDriver(std::string &why) override;
};
