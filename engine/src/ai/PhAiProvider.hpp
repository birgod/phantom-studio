#pragma once

#include "PhAiTypes.hpp"
#include "PhApi.hpp"
#include <functional>
#include <string>
#include <vector>

struct PhCliAgentConfig {
  enum class Protocol {
    ClaudeStreamJson,
    CodexExecJson,
    AntigravityStreamJson
  };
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
  // Reads attached files (a PDF) as documents, not as pictures of pages.
  virtual bool supportsDocuments() const { return false; }
  virtual bool supportsStreaming() const { return false; }
  virtual bool supportsEmbedding() const { return false; }

  virtual PhCliAgentConfig cliConfig() const { return {}; }
  virtual std::string defaultModel() const { return {}; }
  virtual std::vector<std::string> modelNames() const {
    const std::string model = defaultModel();
    return model.empty() ? std::vector<std::string>{}
                         : std::vector<std::string>{model};
  }

  // Blocking single-shot completion.
  virtual PhAiResponse complete(const PhAiRequest &request) = 0;

  // Called with each text delta as it is generated (streaming providers).
  using TokenCallback = std::function<void(const std::string &delta)>;

  // Streaming completion. The default runs complete() and emits the whole reply
  // once; providers that report supportsStreaming() override this to emit
  // tokens incrementally. The returned response still holds the full assembled
  // message.
  virtual PhAiResponse complete(const PhAiRequest &request,
                                const TokenCallback &onToken) {
    PhAiResponse r = complete(request);
    if (onToken && r.ok && !r.message.content.empty())
      onToken(r.message.content);
    return r;
  }

  // Embed text into a vector (for retrieval / RAG). Empty when unsupported.
  // Providers that report supportsEmbedding() override this.
  virtual std::vector<float> embed(const std::string &text) {
    (void)text;
    return {};
  }
};
