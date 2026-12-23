#include "PhClaudeProvider.hpp"

#include <ai/PhAgentAttachment.hpp>
#include <network/PhHttpClient.hpp>
#include <os/PhEnvironment.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhClaudeCodeAgent.hpp"
#include "PhClaudeCodeSignIn.hpp"
#include "PhClaudeProtocol.hpp"
#include "PhClaudeSettings.hpp"

#include <string>
#include <vector>

namespace {
// The setting first, the environment second. A key in the environment is how
// CI and headless runs supply one without a settings file to write to.
std::string resolveApiKey() {
  if (const auto *settings = PhSettingsServer::section<PhClaudeSettings>();
      settings && !settings->apiKey.empty())
    return settings->apiKey;
  return PhEnvironment::get("ANTHROPIC_API_KEY").value_or("");
}

std::string configuredModel() {
  if (const auto *settings = PhSettingsServer::section<PhClaudeSettings>();
      settings && !settings->model.empty())
    return settings->model;
  return PhClaudeProtocol::kDefaultModel;
}

using Json = PhArchive;

// The last thing the person said, as one Claude Code turn: its text, and its
// pictures as pictures (what a Vision node asks about).
PhAgentTurn lastUserTurn(const PhAiRequest &request) {
  PhAgentTurn turn;
  for (auto it = request.messages.rbegin(); it != request.messages.rend();
       ++it) {
    if (it->role != PhAiRole::User)
      continue;
    turn.message = it->content;
    for (size_t i = 0; i < it->images.size(); ++i) {
      PhAgentAttachment picture;
      picture.kind = PhAgentAttachment::Kind::Image;
      picture.name = "image" + std::to_string(i + 1);
      picture.mimeType = it->images[i].mimeType;
      picture.base64 = it->images[i].base64;
      turn.attachments.push_back(std::move(picture));
    }
    break;
  }
  return turn;
}

} // namespace

std::string PhClaudeProvider::defaultModel() const { return configuredModel(); }

std::vector<std::string> PhClaudeProvider::modelNames() const {
  // What this key can use, as the API says; the known list when it cannot say.
  const std::string key = resolveApiKey();
  if (key.empty())
    return PhClaudeProtocol::knownModels();

  PhHttpClient client("https://api.anthropic.com");
  client.setConnectionTimeout(5);
  client.setReadTimeout(10);
  std::vector<std::string> models;
  std::string after;
  do {
    const PhHttpClient::Response resp = client.get(
        "/v1/models?limit=1000" + (after.empty() ? "" : "&after_id=" + after),
        {{"x-api-key", key},
         {"anthropic-version", PhClaudeProtocol::kApiVersion}});
    const Json page = resp.status == 200 ? Json::fromJson(resp.body) : Json();
    if (!page.isObject())
      return PhClaudeProtocol::knownModels();
    for (const auto &model : page["data"].elements())
      models.push_back(model.value("id", std::string()));
    after = page.value("has_more", false) ? page.value("last_id", std::string())
                                          : std::string();
  } while (!after.empty());
  return models.empty() ? PhClaudeProtocol::knownModels() : models;
}

PhAiResponse PhClaudeProvider::complete(const PhAiRequest &request) {
  PhAiResponse out;

  const std::string key = resolveApiKey();
  if (key.empty()) {
    out.errorMessage = "No Claude API key: set it in settings, or in the "
                       "ANTHROPIC_API_KEY environment variable";
    return out;
  }

  const Json body = PhClaudeProtocol::buildRequest(request, configuredModel());
  PhHttpClient client("https://api.anthropic.com");
  client.setConnectionTimeout(10);
  client.setReadTimeout(600);
  phAiHttpDefaults(client, request.stop);
  for (bool again = false;; again = true) {
    const PhHttpClient::Response resp = client.post(
        "/v1/messages", body.toJson(), "application/json",
        {{"x-api-key", key},
         {"anthropic-version", PhClaudeProtocol::kApiVersion},
         {"anthropic-beta", PhClaudeProtocol::betaHeader(
                                body.value("model", std::string()))}});

    if (resp.status != 200) {
      out.errorMessage = "HTTP " + std::to_string(resp.status) +
                         (resp.body.empty() ? "" : ": " + resp.body);
      return out;
    }
    const Json reply = Json::fromJson(resp.body);
    if (!again && PhClaudeProtocol::missedSchema(reply) &&
        !request.stop.stop_requested())
      continue;
    return PhClaudeProtocol::readResponse(reply);
  }
}

// Empty passes no --model, so Claude Code uses the model its user chose.
std::string PhClaudeCodeProvider::defaultModel() const { return {}; }

// Claude Code's aliases, each resolving to the latest model of its family.
std::vector<std::string> PhClaudeCodeProvider::modelNames() const {
  return {"fable", "opus", "sonnet", "haiku"};
}

PhClaudeCodeProvider::PhClaudeCodeProvider()
    : _signIn(
          std::make_shared<PhClaudeCodeSignIn>(PhClaudeCodeAgent::kProgram)) {}

PhClaudeCodeProvider::~PhClaudeCodeProvider() { _signIn->cancel(); }

std::unique_ptr<PhAgentBackend>
PhClaudeCodeProvider::createAgent(const PhAgentEnvironment &environment) {
  auto agent = std::make_unique<PhClaudeCodeAgent>();
  agent->setMcpServer(environment.mcp);
  agent->setWorkingDirectory(environment.workingDirectory);
  return agent;
}

std::shared_ptr<PhAiSignIn> PhClaudeCodeProvider::signIn() const {
  return _signIn;
}

PhAiResponse PhClaudeCodeProvider::complete(const PhAiRequest &request) {
  return complete(request, {});
}

PhAiResponse PhClaudeCodeProvider::complete(const PhAiRequest &request,
                                            const TokenCallback &onToken) {
  PhClaudeCodeAgent agent;
  agent.setModel(request.model);
  return agent.completeTurn(lastUserTurn(request), onToken);
}
