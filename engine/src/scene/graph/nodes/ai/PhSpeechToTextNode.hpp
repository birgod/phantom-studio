#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include <memory>
#include <string>

// When it records.
enum class PhSpeechToTextMode {
  Hold,  // while `listen` is true (push to talk)
  Voice, // when the level rises above `threshold`, until `silence` of quiet
  Clip,  // each recording that arrives whole (an Audio Clip node's file)
};

// What was said: records the `audio` it is given -- a Microphone node's a
// phrase at a time, or an Audio Clip node's file whole -- and has a provider
// that transcribes speech write it out (a local Whisper, an API).
// `text` comes out and `heard` fires per phrase -- wire it to an Agent's
// prompt, or an Observation, and the robot listens.
//
// Recording runs every step; a phrase is transcribed on a worker while the
// next is being recorded.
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
  PhSpeechToTextMode mode() const;
  void setMode(PhSpeechToTextMode mode);
  float threshold() const; // RMS level that starts a phrase (Voice)
  void setThreshold(float threshold);
  double silence() const; // seconds of quiet that end one (Voice)
  void setSilence(double seconds);
  double maxSeconds() const; // a phrase is cut at this length
  void setMaxSeconds(double seconds);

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
