#pragma once

#include "PhApi.hpp"
#include <functional>
#include <string>

// What a node or panel needs from a provider, to offer only those that can.
enum class PhAiNeed { Chat, Tools, Vision, Embedding, Transcription };

// The choices an AI property offers its dropdown (options_method):
// "value\tlabel" per line, the empty value first for "the default".
//
// The providers that can do what is needed, from PhAiServer -- so one a plugin
// brings appears, and one that is gone disappears.
PH_API std::string phAiProviderChoices(PhAiNeed need);
// A provider's models (empty = the default provider's), as far as they are
// known: asking can take a CLI seconds, so it happens off the calling thread
// and `whenKnown` is called once it has (PhAiServer::knownModelNames). The
// current value is always among them, so a model typed in by hand -- or one a
// provider does not list -- stays what it is.
PH_API std::string phAiModelChoices(const std::string &provider,
                                    const std::string &current,
                                    std::function<void()> whenKnown = {});
// The same for the models that transcribe speech, which a provider lists at
// once (PhAiProvider::transcriptionModelNames).
PH_API std::string phAiTranscriptionModelChoices(const std::string &provider,
                                                 const std::string &current);
