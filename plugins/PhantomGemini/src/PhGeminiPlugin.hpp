#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

// Registers the Gemini API provider with PhAiServer.
class PhGeminiPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGeminiPlugin();
  ~PhGeminiPlugin() override;

  PhGeminiPlugin(const PhGeminiPlugin &) = delete;
  PhGeminiPlugin &operator=(const PhGeminiPlugin &) = delete;
  PhGeminiPlugin(PhGeminiPlugin &&) = delete;
  PhGeminiPlugin &operator=(PhGeminiPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhGeminiPlugin)
