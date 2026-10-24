#pragma once

#include <PhObject.hpp>
#include <PhPlugin.hpp>
#include <memory>

// Registers the VOICEVOX speech providers with PhAiServer: `voicevox` (the
// core, in this process) and `voicevox-engine` (a running engine, over HTTP).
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
