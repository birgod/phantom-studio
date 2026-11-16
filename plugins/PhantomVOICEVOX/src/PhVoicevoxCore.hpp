#pragma once

#include <ai/PhSpeech.hpp>

#include <cstdint>
#include <string>
#include <vector>

// What the plugin needs of VOICEVOX CORE's C API besides speaking.

// The voices a .vvm holds, read from its metas without loading it (no
// ONNX Runtime is needed for this). Empty, with `error` said, when the file
// cannot be opened.
std::vector<PhAiVoice> phVoicevoxModelVoices(const std::string &path,
                                             std::string *error = nullptr);

// The core's words for a result code.
std::string phVoicevoxMessage(int32_t resultCode);

// The folder the plugin's module is in, <bundle>/bin/<platform>, found from
// where this code was loaded, so it answers whichever plugin server loaded
// it. Empty when this code is not in a bundle (a test executable).
std::string phVoicevoxModuleDir();

// Keeps the core's library mapped for the rest of the process. It is a Rust
// cdylib: unmapped and mapped again (the plugin unloaded and reloaded), the
// next load crashes. Called once the plugin is loaded; idempotent.
void phVoicevoxPinLibrary();
