#pragma once

#include <core/PhRef.hpp>
#include <scene/graph/nodes/ai/PhVoiceNode.hpp>
#include "PhVoicevoxModelResource.hpp"
#include "PhVoicevoxQuery.hpp"

// VOICEVOX's voices for a Text to Speech node. Both say the same things --
// a style, and the AudioQuery's controls -- and differ in where the speech is
// made: in this process (VOICEVOX CORE, from a .vvm asset) or by a running
// engine (VOICEVOX API).
class PhVoicevoxVoiceNode : public PhVoiceNode {
protected:
  PhVoicevoxSpeech _speech;

public:
  const PhVoicevoxSpeech &speech() const { return _speech; }

  const std::string &voice() const { return _speech.voice; }
  void setVoice(const std::string &voice);
  float speed() const { return _speech.speed; }
  void setSpeed(float speed);
  float pitch() const { return _speech.pitch; }
  void setPitch(float pitch);
  float intonation() const { return _speech.intonation; }
  void setIntonation(float intonation);
  float volume() const { return _speech.volume; }
  void setVolume(float volume);
  float prePhonemeLength() const { return _speech.prePhonemeLength; }
  void setPrePhonemeLength(float seconds);
  float postPhonemeLength() const { return _speech.postPhonemeLength; }
  void setPostPhonemeLength(float seconds);

  // The voices there are to choose from.
  virtual std::string voiceChoices() const = 0;
};

// VOICEVOX CORE in this process, speaking a .vvm asset's styles.
class PhVoicevoxCoreVoiceNode : public PhVoicevoxVoiceNode {
private:
  PhRef<PhVoicevoxModelResource> _model;

public:
  PhVoicevoxCoreVoiceNode();

  // Empty is the project's first .vvm.
  PhRef<PhVoicevoxModelResource> model() const { return _model; }
  void setModel(PhRef<PhVoicevoxModelResource> model);

  std::string modelChoices() const;
  std::string voiceChoices() const override;

  std::shared_ptr<PhSpeechSynthesizer> synthesizer() const override;
};

// A running VOICEVOX engine (the app's, or AivisSpeech's), over its HTTP API:
// the engine at the VOICEVOX settings' address.
class PhVoicevoxApiVoiceNode : public PhVoicevoxVoiceNode {
public:
  PhVoicevoxApiVoiceNode();

  std::string voiceChoices() const override;

  std::shared_ptr<PhSpeechSynthesizer> synthesizer() const override;
};
