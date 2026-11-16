#pragma once

#include "ai/PhSpeech.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// What writes out speech, wired into a Speech to Text node's `transcriber`. A
// plugin derives one per service (Whisper, an API) and says what that service
// can be told as the node's own properties.
class PH_API PhTranscriberNode : public PhGraphNode {
public:
  PhTranscriberNode();

  // The transcriber as the properties are now, for one recording. On the
  // graph thread; what it returns is used off it.
  virtual std::shared_ptr<PhTranscriber> transcriber() const = 0;
};

PH_API PhTranscriberNode *
phWiredTranscriber(const PhGraphNode &node,
                   const std::string &input = "transcriber");
