#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

// PhantomClaude: registers the Anthropic Claude API provider with PhAiServer so
// the editor agent and graph PhLlmNode can use it (provider name "claude").
class PhClaudePlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhClaudePlugin();
  ~PhClaudePlugin() override;

  PhClaudePlugin(const PhClaudePlugin &) = delete;
  PhClaudePlugin &operator=(const PhClaudePlugin &) = delete;
  PhClaudePlugin(PhClaudePlugin &&) = delete;
  PhClaudePlugin &operator=(PhClaudePlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhClaudePlugin)
