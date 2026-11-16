#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

// VOICEVOX's voices for Text to Speech nodes: the VOICEVOX CORE Voice node
// (the core, in this process) and the VOICEVOX API Voice node (a running
// engine's HTTP API).
class PhVoicevoxPlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVoicevoxPlugin();
  ~PhVoicevoxPlugin() override;

  PhVoicevoxPlugin(const PhVoicevoxPlugin &) = delete;
  PhVoicevoxPlugin &operator=(const PhVoicevoxPlugin &) = delete;
  PhVoicevoxPlugin(PhVoicevoxPlugin &&) = delete;
  PhVoicevoxPlugin &operator=(PhVoicevoxPlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhVoicevoxPlugin)
