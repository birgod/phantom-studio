#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// When it cuts.
enum class PhVoiceActivityMode {
  Voice, // when someone speaks: the detector wired into `detector` decides
         // (PhSpeechSegmenter), unless `listen` says false (its own voice
         // is playing); while `talk` is true, as Hold does (push to talk
         // beside hands-free: a button held)
  Hold,  // while `listen` is true (push to talk)
};

// Hears where speech starts and ends in the `audio` it is given (a
// Microphone node's) and puts out each utterance whole on `utterance`, the
// moment it ends -- what a Speech to Text node transcribes, one sentence at a
// time. `started` fires as someone begins to speak, `ended` with the
// utterance; `speaking` says which it is now.
//
// What tells speech from the rest is the voice detector node wired into
// `detector` (Energy Detector, Whisper's Silero Detector). With none wired,
// Voice hears nothing and says so on `error`; Hold needs none.
class PH_API PhVoiceActivityNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVoiceActivityNode();
  ~PhVoiceActivityNode() override;

  PhVoiceActivityMode mode() const;
  void setMode(PhVoiceActivityMode mode);
  double minSpeech() const;
  void setMinSpeech(double seconds);
  double silence() const;
  void setSilence(double seconds);
  double preRoll() const;
  void setPreRoll(double seconds);
  double maxSeconds() const;
  void setMaxSeconds(double seconds);

  void process() override;

protected:
  void onStart() override;
};
