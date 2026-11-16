#pragma once

#include <scene/graph/nodes/ai/PhTranscriberNode.hpp>
#include <scene/graph/nodes/ai/PhVoiceNode.hpp>
#include "PhOpenAIProtocol.hpp"

// OpenAI's voices, for a Text to Speech node: a model, one of its voices,
// and how to say it, in words.
class PhOpenAIVoiceNode : public PhVoiceNode {
private:
  PhOpenAIProtocol::Speech _speech;

public:
  PhOpenAIVoiceNode();

  const PhOpenAIProtocol::Speech &speech() const { return _speech; }
  const std::string &model() const { return _speech.model; }
  void setModel(const std::string &model);
  const std::string &voice() const { return _speech.voice; }
  void setVoice(const std::string &voice);
  const std::string &instructions() const { return _speech.instructions; }
  void setInstructions(const std::string &instructions);
  float speed() const { return _speech.speed; }
  void setSpeed(float speed);

  std::string modelChoices() const;
  std::string voiceChoices() const;
  // The tts-1 models take no instructions.
  bool takesInstructions() const;

  std::shared_ptr<PhSpeechSynthesizer> synthesizer() const override;
};

// OpenAI's transcription, for a Speech to Text node.
class PhOpenAITranscriberNode : public PhTranscriberNode {
private:
  PhOpenAIProtocol::Transcription _transcription;

public:
  PhOpenAITranscriberNode();

  const std::string &model() const { return _transcription.model; }
  void setModel(const std::string &model);
  const std::string &language() const { return _transcription.language; }
  void setLanguage(const std::string &language);
  const std::string &hints() const { return _transcription.prompt; }
  void setHints(const std::string &hints);

  std::string modelChoices() const;

  std::shared_ptr<PhTranscriber> transcriber() const override;
};
