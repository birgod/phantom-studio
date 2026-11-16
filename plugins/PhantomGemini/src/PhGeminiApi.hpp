#pragma once

#include <ai/PhSpeech.hpp>
#include "PhGeminiProtocol.hpp"

#include <span>
#include <string>
#include <vector>

// The Gemini API as the settings name it: what the provider and the speech
// nodes share.
namespace PhGeminiApi {
// The setting first, then GEMINI_API_KEY, then GOOGLE_API_KEY.
std::string key();
inline constexpr const char *kNoKey =
    "No Google AI API key: set it in settings, or in the GEMINI_API_KEY / "
    "GOOGLE_API_KEY environment variables";
// The settings' model, or Gemini's current default; and the ones offered.
std::string defaultModel();
std::vector<std::string> models();

// A sentence a request, whole (through the Interactions API).
PhAiResponse speak(const PhGeminiProtocol::Speech &speech,
                   const PhSpeechSynthesizer::AudioCallback &onAudio);
// Through generateContent: its multimodal models listen as well as they read.
PhAiResponse transcribe(std::span<const float> samples, int sampleRate,
                        const PhGeminiProtocol::Transcription &transcription);
} // namespace PhGeminiApi
