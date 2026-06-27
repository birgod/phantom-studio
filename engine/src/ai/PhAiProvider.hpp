#pragma once

#include "PhAiTypes.hpp"
#include "PhApi.hpp"
#include <string>

// Abstract AI backend. Implemented by plugins: API providers (Claude / OpenAI /
// Gemini / llama) and CLI agent providers (Claude Code / Codex / Gemini-cli).
// Registered with PhAiServer. complete() is blocking; graph and editor callers
// run it off-thread (PhAsyncGraphNode / agent sessions).
class PH_API PhAiProvider {
public:
  enum class Kind { Api, CliAgent };

  virtual ~PhAiProvider() = default;

  virtual std::string name() const = 0;
  virtual Kind kind() const = 0;

  // Capability hints for model/feature selection.
  virtual bool supportsTools() const { return false; }
  virtual bool supportsVision() const { return false; }
  virtual bool supportsStreaming() const { return false; }

  // Blocking single-shot completion.
  virtual PhAiResponse complete(const PhAiRequest &request) = 0;
};
