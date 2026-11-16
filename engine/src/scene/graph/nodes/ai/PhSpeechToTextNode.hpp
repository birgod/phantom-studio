#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>

// What was said: each recording that arrives on `audio` -- a Voice Activity
// node's utterance, or an Audio Clip node's file -- is written out by the
// transcriber wired into `transcriber` (a Whisper, OpenAI or Gemini node, each
// with its service's own settings). `text` comes out and `heard` fires per
// recording; wire it to an Agent's prompt, or an Observation, and the robot
// listens. With no transcriber wired, it says so on `error`.
//
// Where speech starts and ends is the Voice Activity node's to say, not this
// one's: a microphone's blocks are a few milliseconds each. Recordings that
// arrive while one is being transcribed wait their turn.
class PH_API PhSpeechToTextNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSpeechToTextNode();
  ~PhSpeechToTextNode() override;

  bool needsGraphTick() const override;

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
