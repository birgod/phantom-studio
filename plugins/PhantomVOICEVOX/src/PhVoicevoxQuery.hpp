#pragma once

#include <ai/PhSpeech.hpp>

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// What VOICEVOX says in JSON, the same from the engine's HTTP API and from the
// core library: so both voices read and write it here.

// One thing to say, and how: VOICEVOX's own controls, the same for the core
// and the engine (the AudioQuery's). `model` is the core's (a .vvm asset's
// id or a path; empty = the project's first); the engine has its voices.
struct PhVoicevoxSpeech {
  std::string model;
  std::string voice; // a style's number; empty = the first
  std::string text;
  float speed = 1.0f;
  float pitch = 0.0f; // semitones
  float intonation = 1.0f;
  float volume = 1.0f;
  float prePhonemeLength = 0.1f;  // seconds of silence before
  float postPhonemeLength = 0.1f; // and after
};

// The voices in a speaker list (GET /speakers, or the core's metas): one per
// style that talks (talk, streaming_talk), "<speaker> (<style>)", its id the
// style's number. Singing and humming styles are left out: they do not read
// text.
std::vector<PhAiVoice> phVoicevoxVoices(const nlohmann::json &speakers);

// Puts the controls on an AudioQuery. Speed, intonation, volume and the
// silences are the query's own; pitch is in semitones, so it moves each voiced
// mora's pitch (a natural log of F0) by that much -- the query's pitchScale
// multiplies the log, which is no fixed interval.
void phVoicevoxApply(nlohmann::json &audioQuery,
                     const PhVoicevoxSpeech &speech);
