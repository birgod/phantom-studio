#pragma once

#include "ai/PhAiProvider.hpp"
#include "ai/PhAiTypes.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// How a provider's model is asked, beyond what is said to it.
struct PhChatSettings {
  std::string model; // empty = the provider's default
  float temperature = 1.0f;
  int maxTokens = 0; // 0 = the provider's default
};

// A conversation model as it is set up: the service, which of its models, and
// how it is asked. What an LLM, Vision or Agent node runs -- wired in from a
// plugin's model node -- and what the agent panel talks to. Blocking; callers
// run it off their thread. One may be used from several threads at once.
class PH_API PhChatModel {
public:
  virtual ~PhChatModel() = default;

  // What an agent's saved conversation belongs to: it is only ever picked up
  // again by a model of the same name (a provider's name).
  virtual std::string name() const = 0;
  virtual std::string displayName() const = 0;
  // The model as the service names it, for an agent of its own (a CLI).
  virtual std::string model() const = 0;

  virtual bool supportsTools() const { return false; }
  virtual bool supportsVision() const { return false; }
  // Reads attached files (a PDF) as documents, not as pictures of pages.
  virtual bool supportsDocuments() const { return false; }
  virtual bool supportsStreaming() const { return false; }
  // Holds its reply to PhAiRequest::schema itself (structured output).
  virtual bool supportsSchema() const { return false; }

  // `onToken`, when given, hears the reply as it is written; the response
  // still holds all of it.
  virtual PhAiResponse
  complete(const PhAiRequest &request,
           const PhAiProvider::TokenCallback &onToken = {}) = 0;

  // The agent a session runs on this model: one of its own (a CLI's), or by
  // default the engine's tool loop (PhApiAgent), which needs the environment's
  // MCP server. Null when it cannot run as an agent here. The session hands it
  // this model (setChatModel) before every turn.
  virtual std::unique_ptr<PhAgentBackend>
  createAgent(const PhAgentEnvironment &environment);
};

// A provider's model as `settings` say: what the agent panel talks to, and
// what a plugin's model node gives when the provider needs nothing more.
// Null without a provider.
PH_API std::shared_ptr<PhChatModel>
phChatModel(std::shared_ptr<PhAiProvider> provider, PhChatSettings settings);
