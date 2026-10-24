#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>
#include <memory>

// PhantomWhisper: registers the local whisper.cpp provider (name "whisper")
// with PhAiServer, for the Speech to Text node and anything else that
// transcribes. whisper.cpp stays inside this plugin.
class PhWhisperPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWhisperPlugin();
  ~PhWhisperPlugin() override;

  PhWhisperPlugin(const PhWhisperPlugin &) = delete;
  PhWhisperPlugin &operator=(const PhWhisperPlugin &) = delete;
  PhWhisperPlugin(PhWhisperPlugin &&) = delete;
  PhWhisperPlugin &operator=(PhWhisperPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhWhisperPlugin)
