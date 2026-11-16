#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

// PhantomWhisper: whisper.cpp on this machine, as graph nodes -- the Whisper
// Transcriber (for Speech to Text) and the Silero Detector (for Voice
// Activity). whisper.cpp stays inside this plugin.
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
