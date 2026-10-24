#pragma once

#include <PhAiTypes.hpp>
#include <string>
#include <utility>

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
} // namespace PhGeminiProtocol
