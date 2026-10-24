#pragma once

#include <PhAiTypes.hpp>
#include <optional>
#include <string>
#include <vector>

namespace PhOpenAIProtocol {
nlohmann::json buildRequest(const PhAiRequest &request,
                            const std::string &defaultModel);
PhAiResponse readResponse(const nlohmann::json &response);

// /v1/audio/transcriptions takes a form rather than JSON.
struct Form {
  std::string body;
  std::string contentType;
};
// Nullopt when there is no recording.
std::optional<Form> buildTranscription(const PhAiTranscriptionRequest &request,
                                       const std::string &defaultModel,
                                       const std::string &boundary);
PhAiResponse readTranscription(const nlohmann::json &response);

// Text to speech (/v1/audio/speech), asked for as raw 16-bit PCM: mono at
// 24 kHz, streamed as it is made.
constexpr int kSpeechSampleRate = 24000;
// The models that speak, the default first.
std::vector<std::string> speechModels();
// The voices `model` (empty = the default) has, the default first: the
// tts-1 models have fewer than gpt-4o-mini-tts.
std::vector<PhAiVoice> speechVoices(const std::string &model);
// Instructions only go to a model that takes them; speed only when it is
// not the voice's own.
nlohmann::json buildSpeech(const PhAiSpeechRequest &request);
// What an error's body says: its error.message, or the body itself.
std::string readError(const std::string &body);
} // namespace PhOpenAIProtocol
