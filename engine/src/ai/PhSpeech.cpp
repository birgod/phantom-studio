#include "ai/PhSpeech.hpp"

std::string phAiVoiceChoices(const std::vector<PhAiVoice> &voices,
                             const std::string &current) {
  std::string choices = "\tDefault";
  if (!voices.empty())
    choices += " (" + voices.front().name + ")";
  bool listed = current.empty();
  for (const auto &voice : voices) {
    if (voice.id.empty())
      continue;
    listed = listed || voice.id == current;
    choices +=
        "\n" + voice.id +
        (voice.name.empty() || voice.name == voice.id ? std::string()
                                                      : "\t" + voice.name);
  }
  if (!listed)
    choices += "\n" + current;
  return choices;
}
