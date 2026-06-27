#include "PhClaudeProvider.hpp"
#include <PhHttpClient.hpp>
#include <cstdlib>
#include <nlohmann/json.hpp>

namespace {
constexpr const char *kDefaultModel = "claude-sonnet-4-6";
constexpr const char *kAnthropicVersion = "2023-06-01";
} // namespace

PhAiResponse PhClaudeProvider::complete(const PhAiRequest &request) {
  using Json = nlohmann::json;
  PhAiResponse out;

  const char *key = std::getenv("ANTHROPIC_API_KEY");
  if (!key || !*key) {
    out.errorMessage = "ANTHROPIC_API_KEY not set";
    return out;
  }

  Json body;
  body["model"] = request.model.empty() ? kDefaultModel : request.model;
  body["max_tokens"] = request.maxTokens > 0 ? request.maxTokens : 1024;
  body["temperature"] = request.temperature;

  Json messages = Json::array();
  std::string system;
  for (const auto &m : request.messages) {
    if (m.role == PhAiRole::System) {
      if (!system.empty())
        system += "\n";
      system += m.content;
      continue;
    }
    const char *role = m.role == PhAiRole::Assistant ? "assistant" : "user";
    messages.push_back({{"role", role}, {"content", m.content}});
  }
  if (!system.empty())
    body["system"] = system;
  body["messages"] = messages;

  PhHttpClient client("https://api.anthropic.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(120);
  const PhHttpClient::Response resp = client.post(
      "/v1/messages", body.dump(), "application/json",
      {{"x-api-key", key}, {"anthropic-version", kAnthropicVersion}});

  if (resp.status != 200) {
    out.errorMessage = "HTTP " + std::to_string(resp.status) +
                       (resp.body.empty() ? "" : ": " + resp.body);
    return out;
  }

  const Json j = Json::parse(resp.body, nullptr, false);
  if (j.is_discarded()) {
    out.errorMessage = "invalid response body";
    return out;
  }

  std::string text;
  if (j.contains("content") && j["content"].is_array())
    for (const auto &block : j["content"])
      if (block.value("type", std::string()) == "text")
        text += block.value("text", std::string());

  out.ok = true;
  out.message.role = PhAiRole::Assistant;
  out.message.content = text;
  if (j.contains("usage")) {
    out.promptTokens = j["usage"].value("input_tokens", 0);
    out.completionTokens = j["usage"].value("output_tokens", 0);
  }
  return out;
}
