#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include "PhRfid.hpp"
#include <functional>
#include <memory>
#include <string>

class PhRfidReader;
class PhRfidServer;

// Shared base for the nodes that touch a card's memory. Not a node kind of its
// own (no constructor is registered, so it cannot be created from the menu).
//
// All four do the same three things around their own work: hold a reader open
// while the graph runs, resolve the authored key name into bytes on the graph
// thread, and hand a closure to the reader's own thread. Written four times,
// three of them would eventually resolve the key on the worker -- which is
// where the settings must not be read from.
class PH_API PhRfidAccessNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRfidAccessNode();
  ~PhRfidAccessNode() override;

  const std::string &reader() const;
  void setReader(const std::string &readerId);
  const std::string &keyName() const;
  void setKeyName(const std::string &name);
  PhRfidKeyKind keyKind() const;
  void setKeyKind(PhRfidKeyKind kind);

  // Dependency injection for testing; defaults to the engine's PhRfidServer.
  void setRfidServer(PhRfidServer *server);

protected:
  // ── Graph thread ───────────────────────────────────────────────────────
  // Take the snapshot the worker will run against. False when there is no
  // server or no reader chosen, which is the node saying it has nothing to do.
  bool snapshotAccess();
  // The tag in the field at snapshot time. Zeroed layout when there is none.
  const PhRfidTag &snapshotTag() const;
  const PhRfidKeyBytes &snapshotKey() const;

  // ── Worker thread ──────────────────────────────────────────────────────
  // Run `fn` on the reader's own thread and wait for it. False when the reader
  // is gone.
  bool onReader(const std::function<void(PhRfidReader &)> &fn);

  void onStart() override;
  void onStop() override;
};
