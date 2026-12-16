#pragma once

#include <ai/PhAiTypes.hpp>
#include <ai/PhSpeech.hpp>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace PhOpenAIProtocol {
PhArchive buildRequest(const PhAiRequest &request,
                       const std::string &defaultModel);
PhAiResponse readResponse(const PhArchive &response);

// Chat Completions (/v1/chat/completions): what a server "compatible with
// OpenAI" speaks -- LM Studio, vLLM, llama.cpp's server -- where many have no
// Responses API.
PhArchive buildChatCompletion(const PhAiRequest &request,
                              const std::string &defaultModel);
PhAiResponse readChatCompletion(const PhArchive &response);

// Speech to text (/v1/audio/transcriptions). `language` (ISO-639-1, empty =
// let the model tell) and `prompt` (words to expect) are hints.
struct Transcription {
  std::string model; // empty = the first of transcriptionModels()
  std::string language;
  std::string prompt;
};
// The models that transcribe, the default first.
std::vector<std::string> transcriptionModels();
// It takes a form rather than JSON.
struct Form {
  std::string body;
  std::string contentType;
};
// Nullopt when there is no recording.
std::optional<Form> buildTranscription(std::span<const float> samples,
                                       int sampleRate,
                                       const Transcription &transcription,
                                       const std::string &boundary);
PhAiResponse readTranscription(const PhArchive &response);

// Text to speech (/v1/audio/speech), asked for as raw 16-bit PCM: mono at
// 24 kHz, streamed as it is made. `instructions` says how in words.
struct Speech {
  std::string model; // empty = the first of speechModels()
  std::string voice; // empty = the model's first
  std::string text;
  std::string instructions;
  float speed = 1.0f;
};
constexpr int kSpeechSampleRate = 24000;
// The models that speak, the default first.
std::vector<std::string> speechModels();
// The voices `model` (empty = the default) has, the default first: the
// tts-1 models have fewer than gpt-4o-mini-tts.
std::vector<PhAiVoice> speechVoices(const std::string &model);
// Instructions only go to a model that takes them; speed only when it is
// not the voice's own.
PhArchive buildSpeech(const Speech &speech);
// What an error's body says: its error.message, or the body itself.
std::string readError(const std::string &body);
} // namespace PhOpenAIProtocol
