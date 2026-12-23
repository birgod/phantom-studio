#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Other names for the channels: each word of `from` (PhChannelPattern) becomes
// the word of `to` in the same place, or its last, where every * is what the
// next *, ? or [ ] of `from` stood for. "ch[1-8]" to "fader*" makes ch3 fader3.
// What no word is for keeps its name, and one that is taken gets a number.
class PH_API PhRenameChannelsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRenameChannelsNode();
  ~PhRenameChannelsNode() override;

  const std::string &from() const;
  void setFrom(const std::string &from);
  const std::string &to() const;
  void setTo(const std::string &to);

  PhDiagnostic status() const;

  void process() override;
};
