#pragma once

#include <ai/PhAiTypes.hpp>
#include <ai/PhSpeech.hpp>

#include <span>
#include <string>
#include <utility>
#include <vector>

namespace PhGeminiProtocol {
nlohmann::json buildRequest(const PhAiRequest &request,
                            const std::string &defaultModel);
PhAiResponse readResponse(const nlohmann::json &response);
std::string modelSlug(const std::string &line);

// Speech to text through generateContent: the recording inline, with the
// instruction to write out what is said. `language` (ISO-639-1) and `prompt`
// (words to expect) are hints.
struct Transcription {
  std::string model; // empty = the default
  std::string language;
  std::string prompt;
};
// The path (it names the model) and the body.
std::pair<std::string, nlohmann::json>
buildTranscription(std::span<const float> samples, int sampleRate,
                   const Transcription &transcription,
                   const std::string &defaultModel);
PhAiResponse readTranscription(const nlohmann::json &response);

// Text to speech through the Interactions API: one sentence a request, the
// voice a prebuilt one, how to say it a speech_metadata style. The models
// that speak and the voices, the default first.
struct Speech {
  std::string model; // empty = the first of speechModels()
  std::string voice; // empty = the first of speechVoices()
  std::string text;
  std::string instructions; // a style: "cheerfully", "whispering"
};
std::vector<std::string> speechModels();
std::vector<PhAiVoice> speechVoices();
nlohmann::json buildSpeech(const Speech &speech);
// The audio a response carries (the last audio of its model output), mono:
// a WAV unless it says it is raw 16-bit PCM. False, saying why, when there is
// none.
bool readSpeech(const nlohmann::json &response, std::vector<float> &samples,
                int &sampleRate, std::string &error);
} // namespace PhGeminiProtocol
