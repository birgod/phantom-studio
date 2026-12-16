#pragma once

#include <ai/PhSpeech.hpp>
#include <network/PhHttpClient.hpp>
#include "PhOpenAIProtocol.hpp"

#include <span>
#include <string>

// The OpenAI API (or a server of the same API) as the settings name it: what
// the provider and the speech nodes share.
namespace PhOpenAIApi {
// The setting first, the environment (OPENAI_API_KEY) second.
std::string key();
// The settings' address; OpenAI's own unless another is named.
std::string base();
// Whether the address is OpenAI's own, which alone has everything (its
// default model, encrypted reasoning).
bool isOpenAI();
// Whether a conversation goes by Chat Completions rather than Responses.
bool chatCompletions();
// OpenAI wants a key; a server of the same API on this machine may not.
bool missingKey(const std::string &key);
inline constexpr const char *kNoKey =
    "No OpenAI API key: set it in settings, or in the OPENAI_API_KEY "
    "environment variable";
// A client for the API, with the key when there is one.
PhHttpClient client(const std::string &key, int connectSeconds,
                    int readSeconds);

// /v1/audio/speech, streamed: the first of a sentence is heard while the rest
// is still being made.
PhAiResponse speak(const PhOpenAIProtocol::Speech &speech,
                   const PhSpeechSynthesizer::AudioCallback &onAudio);
// /v1/audio/transcriptions.
PhAiResponse transcribe(std::span<const float> samples, int sampleRate,
                        const PhOpenAIProtocol::Transcription &transcription);
} // namespace PhOpenAIApi
