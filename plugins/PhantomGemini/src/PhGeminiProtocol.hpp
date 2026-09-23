#pragma once

#include <PhAiTypes.hpp>

namespace PhGeminiProtocol {
nlohmann::json buildRequest(const PhAiRequest &request,
                            const std::string &defaultModel);
PhAiResponse readResponse(const nlohmann::json &response);
std::string modelSlug(const std::string &line);
} // namespace PhGeminiProtocol
