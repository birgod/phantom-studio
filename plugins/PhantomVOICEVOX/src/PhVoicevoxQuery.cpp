#include "PhVoicevoxQuery.hpp"

#include <cmath>
#include <numbers>

using Json = nlohmann::json;

std::vector<PhAiVoice> phVoicevoxVoices(const Json &speakers) {
  std::vector<PhAiVoice> voices;
  if (!speakers.is_array())
    return voices;
  for (const auto &speaker : speakers) {
    const std::string name = speaker.value("name", std::string());
    const auto styles = speaker.find("styles");
    if (styles == speaker.end() || !styles->is_array())
      continue;
    for (const auto &style : *styles) {
      // Talk and streaming_talk (0.17's models) read text; singing and
      // humming styles do not. Older engines say no type: they all talked.
      const std::string type = style.value("type", std::string("talk"));
      if (type != "talk" && !type.ends_with("_talk"))
        continue;
      const auto id = style.find("id");
      if (id == style.end() || !id->is_number_integer())
        continue;
      const std::string styleName = style.value("name", std::string());
      voices.push_back(
          {std::to_string(id->get<int64_t>()),
           styleName.empty() ? name : name + " (" + styleName + ")", "ja"});
    }
  }
  return voices;
}

namespace {
void shiftPitch(Json &mora, double shift) {
  if (!mora.is_object())
    return;
  auto pitch = mora.find("pitch");
  // 0 is an unvoiced mora: it has no pitch to move.
  if (pitch != mora.end() && pitch->is_number() && pitch->get<double>() > 0)
    *pitch = pitch->get<double>() + shift;
}
} // namespace

void phVoicevoxApply(Json &audioQuery, const PhVoicevoxSpeech &speech) {
  if (!audioQuery.is_object())
    return;
  audioQuery["speedScale"] = speech.speed;
  audioQuery["intonationScale"] = speech.intonation;
  audioQuery["volumeScale"] = speech.volume;
  audioQuery["prePhonemeLength"] = speech.prePhonemeLength;
  audioQuery["postPhonemeLength"] = speech.postPhonemeLength;
  if (speech.pitch == 0.0f)
    return;
  const double shift = speech.pitch * std::numbers::ln2 / 12.0;
  auto phrases = audioQuery.find("accent_phrases");
  if (phrases == audioQuery.end() || !phrases->is_array())
    return;
  for (auto &phrase : *phrases) {
    if (auto moras = phrase.find("moras");
        moras != phrase.end() && moras->is_array())
      for (auto &mora : *moras)
        shiftPitch(mora, shift);
    if (auto pause = phrase.find("pause_mora"); pause != phrase.end())
      shiftPitch(*pause, shift);
  }
}
