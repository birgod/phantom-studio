#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

class PhRfidServer;

// Source node: claims a reader through PhRfidServer (shared across scenes) and
// reports what is in the field. "uid" and "cardType" describe the tag,
// "present" says whether one is there, and the exec pins fire on the edges.
//
// The pins outlive the tag: after a card leaves, "uid" still carries the one
// that was last read, so a graph can act on the departure with the identity in
// hand.
class PH_API PhRfidReadNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRfidReadNode();
  ~PhRfidReadNode() override;

  const std::string &reader() const;
  void setReader(const std::string &readerId);

  // Dependency injection for testing; defaults to the engine's PhRfidServer.
  void setRfidServer(PhRfidServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
