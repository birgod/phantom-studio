#pragma once

#include "PhApi.hpp"
#include "PhDeviceResource.hpp"
#include <functional>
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
  // The reader thread and its state. Public so the registry stopAll() walks
  // can hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhRfidReaderResource();
  ~PhRfidReaderResource() override;

  // Stop the reader threads of every live resource `which` picks. A plugin
  // calls this from finalize() for its own types: the handles and the code
  // their threads run are the plugin's, and it is unmapped right after.
  static void stopAll(const std::function<bool(PhRfidReaderResource &)> &which);

protected:
  // Open the reader these settings name. Called on the reader thread; null
  // when it cannot be opened now (it is asked again a second later).
  virtual std::unique_ptr<PhRfidReader> openReader() = 0;

  // The settings changed: close the handle and open again with them. Call
  // from a property setter; a no-op while the reader is not in use.
  void readerChanged();

  // Stop the thread now. A derived type's destructor calls this first, since
  // the thread calls openReader() and the handle's methods -- code that is
  // gone once the derived part is destroyed.
  void stopReader();

  void onEnable() override;
  void onDisable() override;
};
