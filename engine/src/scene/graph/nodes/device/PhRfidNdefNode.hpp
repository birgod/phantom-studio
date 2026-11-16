#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhRfidAccessNode.hpp"

#include <memory>

// Read the NDEF message off the tag in the field. "text" and "uri" carry the
// first record of each kind, which is what a graph almost always wants;
// "records" says how many there were, so a message that holds something else is
// visible rather than silently empty.
class PH_API PhRfidNdefReadNode : public PhRfidAccessNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRfidNdefReadNode();
  ~PhRfidNdefReadNode() override;

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};

// Write an NDEF message. A non-empty "text" becomes a text record and a
// non-empty "uri" a URI record, in that order; both empty writes an empty
// message, which is how a tag is cleared.
class PH_API PhRfidNdefWriteNode : public PhRfidAccessNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRfidNdefWriteNode();
  ~PhRfidNdefWriteNode() override;

  const std::string &language() const;
  void setLanguage(const std::string &language);

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
