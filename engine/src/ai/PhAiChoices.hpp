#pragma once

#include "PhAiProvider.hpp"
#include "PhApi.hpp"
#include <functional>
#include <string>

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
// The same for the models of a provider's voice detector.
PH_API std::string phAiVoiceModelChoices(const std::string &provider,
                                         const std::string &current);
// The same for the models that speak (PhAiProvider::speechModelNames).
PH_API std::string phAiSpeechModelChoices(const std::string &provider,
                                          const std::string &current);
// The voices a provider's model speaks in, by name, as far as they are known
// (PhAiServer::knownVoices: a server is asked off the calling thread, and
// `whenKnown` called once it has answered). The current voice is among them
// even when the server is not running.
PH_API std::string phAiSpeechVoiceChoices(const std::string &provider,
                                          const std::string &model,
                                          const std::string &current,
                                          std::function<void()> whenKnown = {});

// How a model reads to a person: a model asset by its name, a file by its
// file name, an API's model as it is named.
PH_API std::string phAiModelLabel(const std::string &model);
