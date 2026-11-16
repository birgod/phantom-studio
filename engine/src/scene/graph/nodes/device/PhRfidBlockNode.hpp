#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhRfidAccessNode.hpp"

#include <memory>

// Read blocks off the tag in the field. "block" and "count" are in the tag's
// own units (16 bytes on Classic, 4 on Ultralight / NTAG -- PhRfidTag says
// which), and "data" carries the bytes exactly as they sit on the card.
class PH_API PhRfidBlockReadNode : public PhRfidAccessNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRfidBlockReadNode();
  ~PhRfidBlockReadNode() override;

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};

// Write blocks to the tag in the field. "data" must be a whole number of
// blocks; a partial one is refused rather than padded, because what would be
// padded over is whatever the card already holds.
class PH_API PhRfidBlockWriteNode : public PhRfidAccessNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRfidBlockWriteNode();
  ~PhRfidBlockWriteNode() override;

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
