#pragma once

#include <PhAiTypes.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// What VOICEVOX says in JSON, the same from the engine's HTTP API and from the
// core library: so both providers read and write it here.

// The voices in a speaker list (GET /speakers, or the core's metas): one per
// style that talks (talk, streaming_talk), "<speaker> (<style>)", its id the
// style's number. Singing and humming styles are left out: they do not read
// text.
std::vector<PhAiVoice> phVoicevoxVoices(const nlohmann::json &speakers);

// Puts a request's controls on an AudioQuery. Speed and intonation are the
// query's own scales; pitch is in semitones, so it moves each voiced mora's
// pitch (a natural log of F0) by that much -- the query's pitchScale
// multiplies the log, which is no fixed interval.
void phVoicevoxApply(nlohmann::json &audioQuery,
                     const PhAiSpeechRequest &request);
