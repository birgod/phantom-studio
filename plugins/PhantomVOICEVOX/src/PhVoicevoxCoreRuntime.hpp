#pragma once

#include <ai/PhSpeech.hpp>
#include "PhVoicevoxQuery.hpp"

#include <memory>
#include <string>
#include <vector>

// VOICEVOX CORE in this process: no app to start, and the sound streams --
// each sentence is rendered a fraction of a second at a time, so the first of
// it is heard before the rest is made. One for the process (the voice nodes
// share its synthesizer and the models it has loaded); the plugin lets it go
// before it is unloaded.
//
// The dictionary and the CPU build of the VOICEVOX ONNX Runtime ship in the
// bundle (the settings can name another runtime: a GPU one). What it needs
// besides is the voice models (.vvm), which carry their characters' terms:
// the project's .vvm assets. A model is loaded the first time one of its
// voices speaks (or is got ready).
class PhVoicevoxCoreRuntime {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVoicevoxCoreRuntime();
  ~PhVoicevoxCoreRuntime();

  // The process's, made when first asked for; released() lets it go.
  static std::shared_ptr<PhVoicevoxCoreRuntime> shared();
  static void release();

  // The voices `model` (a .vvm asset's id or a path; empty = the project's
  // first) speaks in, from its metas.
  std::vector<PhAiVoice> voices(const std::string &model) const;
  // Loads the model, so the first thing said does not wait. Blocking.
  void prepare(const std::string &model, const std::string &voice);
  PhAiResponse synthesize(const PhVoicevoxSpeech &speech,
                          const PhSpeechSynthesizer::AudioCallback &onAudio);

  // The dictionary: the bundle's, unless one is given here.
  void setDictionaryDirectory(const std::string &directory);
};
