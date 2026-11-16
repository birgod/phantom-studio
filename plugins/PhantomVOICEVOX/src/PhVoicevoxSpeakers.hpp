#pragma once

#include <ai/PhSpeech.hpp>

#include <functional>
#include <string>
#include <vector>

// The voices of the VOICEVOX engines asked about, for a dropdown that must not
// wait: an engine is asked on a thread of its own, and `whenKnown` is called
// (on it) once it has answered. An answer is kept only a while -- an engine
// can be started after the editor, or given models.
class PhVoicevoxSpeakers {
public:
  static std::vector<PhAiVoice> known(const std::string &engineUrl,
                                      std::function<void()> whenKnown = {});
  // Waits for the questions out and forgets the answers: the plugin's code
  // they run goes with it.
  static void release();
};
