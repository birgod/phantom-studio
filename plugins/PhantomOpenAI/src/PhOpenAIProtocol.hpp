#pragma once

#include <PhAiTypes.hpp>
#include <optional>
#include <string>

namespace PhOpenAIProtocol {
nlohmann::json buildRequest(const PhAiRequest &request,
                            const std::string &defaultModel);
PhAiResponse readResponse(const nlohmann::json &response);

// /v1/audio/transcriptions takes a form rather than JSON.
struct Form {
  std::string body;
  std::string contentType;
};
// Nullopt when the recording is not Base64.
std::optional<Form> buildTranscription(const PhAiTranscriptionRequest &request,
                                       const std::string &defaultModel,
                                       const std::string &boundary);
PhAiResponse readTranscription(const nlohmann::json &response);
} // namespace PhOpenAIProtocol
