#pragma once

#include <plugin/PhPlugin.hpp>

#include <memory>

// Registers OpenAI API and Codex provider names with PhAiServer.
class PhOpenAIPlugin : public PhPlugin {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOpenAIPlugin();
  ~PhOpenAIPlugin() override;

  PhOpenAIPlugin(const PhOpenAIPlugin &) = delete;
  PhOpenAIPlugin &operator=(const PhOpenAIPlugin &) = delete;
  PhOpenAIPlugin(PhOpenAIPlugin &&) = delete;
  PhOpenAIPlugin &operator=(PhOpenAIPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhOpenAIPlugin)
