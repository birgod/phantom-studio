#pragma once

#include <PhAiTypes.hpp>
#include <string>
#include <utility>
#include <vector>

namespace PhGeminiProtocol {
nlohmann::json buildRequest(const PhAiRequest &request,
                            const std::string &defaultModel);
PhAiResponse readResponse(const nlohmann::json &response);
std::string modelSlug(const std::string &line);

// Speech to text through generateContent: the recording inline, with the
// instruction to write out what is said. The path (it names the model) and
// the body.
std::pair<std::string, nlohmann::json>
buildTranscription(const PhAiTranscriptionRequest &request,
                   const std::string &defaultModel);
PhAiResponse readTranscription(const nlohmann::json &response);

// Text to speech through the Interactions API: one sentence a request, the
// voice a prebuilt one, how to say it a speech_metadata style. The models
// that speak and the voices, the default first.
std::vector<std::string> speechModels();
std::vector<PhAiVoice> speechVoices();
nlohmann::json buildSpeech(const PhAiSpeechRequest &request);
// The audio a response carries (the last audio of its model output), mono:
// a WAV unless it says it is raw 16-bit PCM. False, saying why, when there is
// none.
bool readSpeech(const nlohmann::json &response, std::vector<float> &samples,
                int &sampleRate, std::string &error);
} // namespace PhGeminiProtocol
