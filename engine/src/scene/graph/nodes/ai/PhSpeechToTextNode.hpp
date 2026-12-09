#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <string>
#include <string_view>

// What was said: each recording that arrives on `audio` -- a Voice Activity
// node's utterance, or an Audio Clip node's file -- is written out by the
// transcriber wired into `transcriber` (a Whisper, OpenAI or Gemini node, each
// with its service's own settings). `text` comes out and `heard` fires per
// recording; wire it to an Agent's prompt, or an Observation, and the robot
// listens. With no transcriber wired, it says so on `error`.
//
// Where speech starts and ends is the Voice Activity node's to say, not this
// one's: a microphone's blocks are a few milliseconds each. Recordings that
// arrive while one is being transcribed wait their turn.
//
// With `wakeWords`, a line is for it only when it holds one of them ("Robo,
// sit"), or comes within `awakeFor` seconds of the last line that was for it
// -- a conversation goes on without the name -- or while `awake` is true (a
// push-to-talk button held: what is said then is for it anyway). A wake word
// that begins the line is taken off `text`; one said alone fires `woke` and
// nothing is heard. A line for someone else fires `ignored`, on `overheard`.
class PH_API PhSpeechToTextNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSpeechToTextNode();
  ~PhSpeechToTextNode() override;

  bool needsGraphTick() const override;

  const std::string &wakeWords() const;
  void setWakeWords(const std::string &words);
  double awakeFor() const;
  void setAwakeFor(double seconds);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};

// A wake word in a line heard. `words`: one or more, separated by commas;
// letters match in either case. `rest` is the line without the wake word when
// it begins the line (with the pause after it), else the line as it was.
struct PhWakeWordMatch {
  bool found = false;
  std::string rest;
};
PH_API PhWakeWordMatch phFindWakeWord(std::string_view line,
                                      std::string_view words);
