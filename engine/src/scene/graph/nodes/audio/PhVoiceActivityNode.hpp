#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

// When it cuts.
enum class PhVoiceActivityMode {
  Voice, // when someone speaks: a detector decides (PhSpeechSegmenter)
  Hold,  // while `listen` is true (push to talk)
};

// Hears where speech starts and ends in the `audio` it is given (a
// Microphone node's) and puts out each utterance whole on `utterance`, the
// moment it ends -- what a Speech to Text node transcribes, one sentence at a
// time. `started` fires as someone begins to speak, `ended` with the
// utterance; `speaking` says which it is now.
//
// The detector is the engine's (loudness above the room) unless `detector`
// names a provider that has one (Whisper's Silero, given its model).
class PH_API PhVoiceActivityNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVoiceActivityNode();
  ~PhVoiceActivityNode() override;

  const std::string &detector() const; // empty = the built-in one
  void setDetector(const std::string &provider);
  const std::string &model() const; // the detector's; empty = its default
  void setModel(const std::string &model);
  PhVoiceActivityMode mode() const;
  void setMode(PhVoiceActivityMode mode);
  float threshold() const;
  void setThreshold(float threshold);
  double minSpeech() const;
  void setMinSpeech(double seconds);
  double silence() const;
  void setSilence(double seconds);
  double preRoll() const;
  void setPreRoll(double seconds);
  double maxSeconds() const;
  void setMaxSeconds(double seconds);

  std::string detectorChoices() const;
  std::string modelChoices() const;

  void process() override;

protected:
  void onStart() override;
};
