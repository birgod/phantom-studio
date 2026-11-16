#pragma once

#include <scene/graph/nodes/ai/PhTranscriberNode.hpp>
#include <scene/graph/nodes/ai/PhVoiceNode.hpp>
#include "PhGeminiProtocol.hpp"

// Gemini's voices, for a Text to Speech node: a model, one of its prebuilt
// voices, and how to say it as a style (never mixed into the words, which are
// read as they are).
class PhGeminiVoiceNode : public PhVoiceNode {
private:
  PhGeminiProtocol::Speech _speech;

public:
  PhGeminiVoiceNode();

  const PhGeminiProtocol::Speech &speech() const { return _speech; }
  const std::string &model() const { return _speech.model; }
  void setModel(const std::string &model);
  const std::string &voice() const { return _speech.voice; }
  void setVoice(const std::string &voice);
  const std::string &instructions() const { return _speech.instructions; }
  void setInstructions(const std::string &instructions);

  std::string modelChoices() const;
  std::string voiceChoices() const;

  std::shared_ptr<PhSpeechSynthesizer> synthesizer() const override;
};

// Gemini's multimodal models listening, for a Speech to Text node.
class PhGeminiTranscriberNode : public PhTranscriberNode {
private:
  PhGeminiProtocol::Transcription _transcription;

public:
  PhGeminiTranscriberNode();

  const std::string &model() const { return _transcription.model; }
  void setModel(const std::string &model);
  const std::string &language() const { return _transcription.language; }
  void setLanguage(const std::string &language);
  const std::string &hints() const { return _transcription.prompt; }
  void setHints(const std::string &hints);

  std::string modelChoices() const;

  std::shared_ptr<PhTranscriber> transcriber() const override;
};
