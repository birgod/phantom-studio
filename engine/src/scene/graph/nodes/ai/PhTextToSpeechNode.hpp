#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <string>

// What to do with something to say that arrives while speaking.
enum class PhSpeechWhenBusy {
  Queue,     // say it after what is being said
  Interrupt, // stop what is being said, and say this instead
};

// Says what arrives on `text` in the voice wired into `voice` (a voice node:
// VOICEVOX CORE, VOICEVOX API, OpenAI, Gemini -- each says what its service
// can be told; this node knows none of it). The sound comes out on `audio` as
// it is made, a sentence at a time, so an Audio Out node wired to it starts
// speaking before the rest is made. With no voice wired, it says so on
// `error` and fires `failed`.
//
// A new `text` is said by itself; once `speak` has been pulsed, only a pulse
// says `text` (so the same reply twice is said twice, and a reply wired to
// both is said once). `stop` cuts what is being made and what waits, and
// fires `stopped` -- wire that to the Audio Out's `stop` to silence what was
// already made.
class PH_API PhTextToSpeechNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTextToSpeechNode();
  ~PhTextToSpeechNode() override;

  PhSpeechWhenBusy whenBusy() const;
  void setWhenBusy(PhSpeechWhenBusy whenBusy);

  bool needsGraphTick() const override;

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
  void onStart() override;
  void onStop() override;
};
