#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include <memory>
#include <string>

// What was said: each recording that arrives on `audio` -- a Voice Activity
// node's utterance, or an Audio Clip node's file -- is written out by a
// provider that transcribes speech (a local Whisper, an API). `text` comes out
// and `heard` fires per recording; wire it to an Agent's prompt, or an
// Observation, and the robot listens.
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

  const std::string &provider() const; // empty = default provider
  void setProvider(const std::string &provider);
  const std::string &model() const;
  void setModel(const std::string &model);
  const std::string &language() const; // ISO-639-1; empty = let it tell
  void setLanguage(const std::string &language);
  const std::string &hints() const; // words to expect: names, jargon
  void setHints(const std::string &hints);

  std::string providerChoices() const;
  std::string modelChoices() const;

  bool needsGraphTick() const override;

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
