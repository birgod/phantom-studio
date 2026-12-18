#pragma once

#include "ai/PhAiTypes.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <span>
#include <string>
#include <vector>

// Speech, made and heard, as the services that do it are plugged into a
// graph: a voice node (VOICEVOX, an API) wired to a Text to Speech node, a
// transcriber node (Whisper, an API) to a Speech to Text node. What each
// service can be told is that node's own properties; these are what the node
// hands over, with its settings taken as they were (it is used off the graph
// thread, and knows nothing of the graph).

// A voice a service speaks in. `id` is what it is named by (a VOICEVOX
// style's number, an API's voice name), `name` how it reads to a person.
struct PhAiVoice {
  std::string id;
  std::string name;
  std::string language; // ISO-639-1 when the service says; empty = any
};

// A voice, ready to say things.
class PH_API PhSpeechSynthesizer {
public:
  // The sound as it is made -- mono, at its own rate -- so the first of it is
  // heard while the rest is still being made; one that makes it whole hands
  // it over once. Returning false means stop; called with no samples, it only
  // asks that (for a synthesizer holding back what it has made).
  using AudioCallback =
      std::function<bool(std::span<const float> samples, int sampleRate)>;

  virtual ~PhSpeechSynthesizer() = default;

  // Says `text` (a sentence). Blocking; the response says whether it worked.
  virtual PhAiResponse synthesize(const std::string &text,
                                  const AudioCallback &onAudio) = 0;
  // Gets ready (loads the voice's model, wakes the server), so the first
  // thing said does not wait for it. Blocking.
  virtual void prepare() {}
};

// What was said in a recording, written out.
class PH_API PhTranscriber {
public:
  virtual ~PhTranscriber() = default;

  // The words in a mono recording at its own rate, as the response's
  // message. Blocking.
  virtual PhAiResponse transcribe(std::span<const float> samples,
                                  int sampleRate) = 0;
};

// A dropdown of voices (PhMeta::OptionsMethod): "\tDefault (<the first>)" and a
// line per voice, the current one among them even when the service is not there
// to say it has it.
PH_API std::string phAiVoiceOptions(const std::vector<PhAiVoice> &voices,
                                    const std::string &current);
