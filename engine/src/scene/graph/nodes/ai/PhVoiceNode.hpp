#pragma once

#include "ai/PhSpeech.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// A voice to speak in, wired into a Text to Speech node's `voice`. A plugin
// derives one per service (VOICEVOX CORE, an API) and says what that service
// can be told as the node's own properties: the Text to Speech node knows
// none of them. One voice can feed several Text to Speech nodes.
class PH_API PhVoiceNode : public PhGraphNode {
public:
  PhVoiceNode();

  // The voice as the properties are now, for one thing to say. On the graph
  // thread; what it returns is used off it.
  virtual std::shared_ptr<PhSpeechSynthesizer> synthesizer() const = 0;
};

// The input a node takes a voice on.
PH_API PhVoiceNode *phWiredVoice(const PhGraphNode &node,
                                 const std::string &input = "voice");
