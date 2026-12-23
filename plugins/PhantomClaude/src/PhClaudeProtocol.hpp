#pragma once

#include <ai/PhAiTypes.hpp>

#include <string>
#include <vector>

// The Messages API's requests and responses, apart from the wire.
namespace PhClaudeProtocol {
constexpr const char *kApiVersion = "2026-10-21";
constexpr const char *kDefaultModel = "claude-opus-5-6";

// Offered when the Models API cannot be asked (no key, no network).
const std::vector<std::string> &knownModels();

PhArchive buildRequest(const PhAiRequest &request,
                       const std::string &defaultModel);
// The anthropic-beta header a request to `model` goes with.
std::string betaHeader(const std::string &model);

// The output never came to fit the schema. Nothing in it is to be used, but
// the same request can succeed when it is sent again.
bool missedSchema(const PhArchive &response);
PhAiResponse readResponse(const PhArchive &response);
} // namespace PhClaudeProtocol
