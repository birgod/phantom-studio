#pragma once

#include "core/PhRef.hpp"
#include "device/rfid/PhRfid.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <functional>
#include <memory>
#include <string>

class PhSensorSourceResource;
class PhRfidReader;

// Shared base for the nodes that touch a card's memory. Not a node kind of its
// own (no constructor is registered, so it cannot be created from the menu).
//
// All four do the same three things around their own work: keep the reader
// device running while the graph is loaded, resolve the authored key name into
// bytes on the graph thread, and hand a closure to the reader's own thread
// through the device's RFID access service. Written four times, three of them
// would eventually resolve the key on the worker -- which is where the
// settings must not be read from.
class PH_API PhRfidAccessNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRfidAccessNode();
  ~PhRfidAccessNode() override;

  // The reader: any device asset that offers RFID access.
  PhRef<PhSensorSourceResource> device() const;
  void setDevice(PhRef<PhSensorSourceResource> device);
  const std::string &keyName() const;
  void setKeyName(const std::string &name);
  PhRfidKeyKind keyKind() const;
  void setKeyKind(PhRfidKeyKind kind);

protected:
  // ── Graph thread ───────────────────────────────────────────────────────
  // Take the snapshot the worker will run against. False when there is no
  // device or it offers no RFID access, which is the node saying it has
  // nothing to do.
  bool snapshotAccess();
  // The tag in the field at snapshot time. Zeroed layout when there is none.
  const PhRfidTag &snapshotTag() const;
  const PhRfidKeyBytes &snapshotKey() const;

  // ── Worker thread ──────────────────────────────────────────────────────
  // Run `fn` on the reader's own thread and wait for it. False when the reader
  // is not open.
  bool onReader(const std::function<void(PhRfidReader &)> &fn);

  void onLoad() override;
  void onUnload() override;
};
