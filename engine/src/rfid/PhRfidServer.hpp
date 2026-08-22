#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhRfid.hpp"
#include "PhSubsystem.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhRfidProvider;
class PhRfidReader;

// Engine subsystem for RFID / NFC readers. Three roles:
//
//   * Provider registry (like PhPeripheralServer): backends are supplied by
//     plugins via registerProvider(). A built-in mock provider is registered at
//     initialize() so graphs run on a desktop with no hardware. Unlike the pin
//     header, every provider stays live at once -- see PhRfidProvider.
//   * Exclusive reader ownership with subscriber fan-out (like PhSerialServer):
//     one handle per reader, opened on the first claim and closed with the
//     last, so several nodes and scenes share one physical reader.
//   * A mailbox on each reader's thread. The handle is blocking and single
//     threaded; runOnReader() is how memory access reaches it without racing
//     the insertion poll.
class PH_API PhRfidServer : public PhSubsystem, public PhObject {
public:
  using Subscription = uint64_t;
  // `present` false is a removal; `tag` is then the tag that left. Runs on the
  // reader's thread and must be short.
  using TagCallback = std::function<void(const PhRfidTag &tag, bool present)>;

  PhRfidServer();
  ~PhRfidServer() override;

  PhRfidServer(const PhRfidServer &) = delete;
  PhRfidServer &operator=(const PhRfidServer &) = delete;
  PhRfidServer(PhRfidServer &&) = delete;
  PhRfidServer &operator=(PhRfidServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  // ── Providers ──────────────────────────────────────────────────────────
  void registerProvider(const std::shared_ptr<PhRfidProvider> &provider);
  // Closes every reader this provider opened before dropping it: the handles
  // and their threads are that module's code, and a plugin is unmapped right
  // after it calls this.
  void unregisterProvider(const std::string &name);
  bool hasProvider(const std::string &name) const;
  std::vector<std::string> getProviderNames() const;

  // ── Readers ────────────────────────────────────────────────────────────
  // Every provider's readers, ids qualified with the provider name. Drives the
  // editor dropdown; a best-effort snapshot (a reader can be unplugged before
  // the id is used).
  std::vector<PhRfidReaderInfo> listReaders() const;

  // Claim a reader, keeping it open until the last claim is released. With a
  // callback, tag arrivals and departures are delivered as well. A null
  // callback is a plain hold -- what a node that only does memory access needs,
  // so the reader stays open without it also watching tags.
  //
  // Returns 0 when the id resolves to no provider or the reader cannot open.
  Subscription subscribe(const std::string &readerId,
                         TagCallback callback = {});
  void unsubscribe(Subscription subscription);

  // The tag currently in the field, if any.
  bool currentTag(const std::string &readerId, PhRfidTag &tag) const;

  // ── Keys ───────────────────────────────────────────────────────────────
  // Turn an authored key (a name) into the bytes a provider is given. The one
  // place the secret is read, so it is also the one place that has to be
  // trusted: everything upstream of here carries a name.
  //
  // An empty name resolves to empty bytes -- the factory default, which is not
  // a secret and is not stored. An unknown name resolves the same way and logs,
  // because "the key you named is not on this machine" is a setup mistake the
  // failed authentication would otherwise report as a bad card.
  PhRfidKeyBytes resolveKey(const PhRfidKey &key) const;

  // Run `request` on the reader's own thread, between insertion polls.
  //
  // Blocks the calling thread until it has run, which is the point: an async
  // node's worker waits here while the graph thread and the reader thread both
  // keep going. False when the reader is not open, or the request could not be
  // delivered before the reader closed.
  bool runOnReader(const std::string &readerId,
                   const std::function<void(PhRfidReader &)> &request);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
