#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhSignalGraphNode.hpp"

#include <memory>
#include <string>

// A signal node whose work is written in a script language.
//
// Only languages that declare `realtimeSafe` are offered here, and that is not
// a matter of how carefully the code is written: a garbage collector or an
// interpreter lock decides on its own when to stop the world, and a stop lands
// as a hole in the sound. What such a language can still do is everything at
// control rate, which is where most of what people write belongs.
//
// The class is named rather than referenced so the node survives a rebuild
// that has not happened yet -- a patch saved before its script compiles opens
// again as itself, and simply passes audio through until the class exists.
class PH_API PhSignalScriptNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalScriptNode();
  ~PhSignalScriptNode() override;

  const std::string &language() const;
  void setLanguage(const std::string &language);
  const std::string &className() const;
  void setClassName(const std::string &className);

  // False when nothing answers to that class right now. The node still runs --
  // as a pass-through -- so a patch is never taken apart by a failed build.
  bool isBound() const;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;
};
