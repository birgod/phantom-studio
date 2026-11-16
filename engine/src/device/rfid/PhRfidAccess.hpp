#pragma once

#include "device/PhDeviceService.hpp"
#include "device/rfid/PhRfid.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <string>

class PhRfidReader;

// The service an RFID reader device offers next to its Tag sensor: what is in
// the field now, and memory access to it. Found on a device with
// findService<PhRfidAccess>(), whatever plugin drives the reader.
//
// Memory access runs on the reader's own thread, between polls of the field,
// so it never races the poll; the caller waits for it. That makes these calls
// for a worker thread (an async graph node's job), never the graph thread.
class PH_API PhRfidAccess : public PhDeviceService {
public:
  static constexpr const char *kKind = "rfidAccess";

  explicit PhRfidAccess(std::string name)
      : PhDeviceService(kKind, std::move(name)) {}

  // The tag in the field, when there is one. Safe from any thread.
  virtual bool currentTag(PhRfidTag &tag) const = 0;

  // Run `request` against the reader on its own thread and wait for it. False
  // when the reader is not open, or closed before the request could run.
  virtual bool run(const std::function<void(PhRfidReader &)> &request) = 0;
};

// Turn an authored key (a name) into the bytes a reader is given. The one
// place the secret is read, so it is also the one place that has to be
// trusted: everything upstream of here carries a name.
//
// An empty name resolves to empty bytes -- the factory default, which is not a
// secret and is not stored. An unknown name resolves the same way and logs,
// because "the key you named is not on this machine" is a setup mistake the
// failed authentication would otherwise report as a bad card.
//
// Reads the settings, so call it where they may be read: the graph thread.
PH_API PhRfidKeyBytes phRfidResolveKey(const PhRfidKey &key);
