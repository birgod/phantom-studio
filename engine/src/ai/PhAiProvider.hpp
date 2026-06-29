#pragma once

#include "PhAiTypes.hpp"
#include "PhApi.hpp"
#include <string>
#include <vector>

struct PhCliAgentConfig {
  enum class Protocol { ClaudeStreamJson, CodexExecJson, AntigravityPrint };
  enum class AuthMode { None, ClaudeCode };

  std::string program;
  Protocol protocol = Protocol::ClaudeStreamJson;
  AuthMode authMode = AuthMode::None;
  bool useApiKey = false;
};

// Abstract AI backend. Implemented by plugins: API providers (Claude / OpenAI /
// Gemini / llama) and CLI agent providers (Claude Code / Codex /
// Antigravity). Registered with PhAiServer. complete() is blocking; graph and
// editor callers run it off-thread (PhAsyncGraphNode / agent sessions).
class PH_API PhAiProvider {
public:
  enum class Kind { Api, CliAgent };

  virtual ~PhAiProvider() = default;

  virtual std::string name() const = 0;
  virtual std::string displayName() const { return name(); }
  virtual Kind kind() const = 0;

  // Capability hints for model/feature selection.
  virtual bool supportsTools() const { return false; }
  virtual bool supportsVision() const { return false; }
  virtual bool supportsStreaming() const { return false; }

  virtual PhCliAgentConfig cliConfig() const { return {}; }
  virtual std::string defaultModel() const { return {}; }
  virtual std::vector<std::string> modelNames() const {
    const std::string model = defaultModel();
    return model.empty() ? std::vector<std::string>{}
                         : std::vector<std::string>{model};
  }

  // Blocking single-shot completion.
  virtual PhAiResponse complete(const PhAiRequest &request) = 0;
};
