#pragma once

#include <PhAiTypes.hpp>

namespace PhOpenAIProtocol {
nlohmann::json buildRequest(const PhAiRequest &request,
                            const std::string &defaultModel);
PhAiResponse readResponse(const nlohmann::json &response);
} // namespace PhOpenAIProtocol
