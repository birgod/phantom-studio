#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include "PhGraphAiModel.hpp"
#include <memory>
#include <string>

// What to do with something to say that arrives while speaking.
enum class PhSpeechWhenBusy {
  Queue,     // say it after what is being said
  Interrupt, // stop what is being said, and say this instead
};

// Says what arrives on `text`, in a voice a provider has (VOICEVOX, an API):
// the sound comes out on `audio` as it is made, a sentence at a time, so an
// Audio Out node wired to it starts speaking before the rest is made.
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

  const std::string &provider() const; // empty = default provider
  void setProvider(const std::string &provider);
  PH_GRAPH_AI_MODEL_MEMBERS
  const std::string &voice() const; // empty = the provider's first
  void setVoice(const std::string &voice);
  const std::string &language() const; // ISO-639-1; empty = the voice's
  void setLanguage(const std::string &language);
  const std::string &instructions() const;
  void setInstructions(const std::string &instructions);
  float speed() const;
  void setSpeed(float speed);
  float pitch() const; // semitones
  void setPitch(float pitch);
  float intonation() const;
  void setIntonation(float intonation);
  PhSpeechWhenBusy whenBusy() const;
  void setWhenBusy(PhSpeechWhenBusy whenBusy);

  std::string providerChoices() const;
  std::string voiceChoices() const;
  // Which of the controls the provider hears, for showing only those.
  bool hasSpeed() const;
  bool hasPitch() const;
  bool hasIntonation() const;
  bool hasInstructions() const;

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
