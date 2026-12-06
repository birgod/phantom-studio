#include "PhVoicevoxQuery.hpp"

#include <cmath>
#include <numbers>

using Json = PhArchive;

std::vector<PhAiVoice> phVoicevoxVoices(const Json &speakers) {
  std::vector<PhAiVoice> voices;
  if (!speakers.isArray())
    return voices;
  for (const auto &speaker : speakers.elements()) {
    const std::string name = speaker.value("name", std::string());
    const Json &styles = speaker["styles"];
    if (!styles.isArray())
      continue;
    for (const auto &style : styles.elements()) {
      // Talk and streaming_talk (0.17's models) read text; singing and
      // humming styles do not. Older engines say no type: they all talked.
      const std::string type = style.value("type", std::string("talk"));
      if (type != "talk" && !type.ends_with("_talk"))
        continue;
      const Json &id = style["id"];
      if (!id.isInt())
        continue;
      const std::string styleName = style.value("name", std::string());
      voices.push_back(
          {std::to_string(id.asInt()),
           styleName.empty() ? name : name + " (" + styleName + ")", "ja"});
    }
  }
  return voices;
}

namespace {
void shiftPitch(Json &mora, double shift) {
  if (!mora.isObject())
    return;
  // 0 is an unvoiced mora: it has no pitch to move.
  if (const Json *pitch = mora.find("pitch");
      pitch && pitch->isNumber() && pitch->asDouble() > 0)
    mora["pitch"] = pitch->asDouble() + shift;
}
} // namespace

void phVoicevoxApply(Json &audioQuery, const PhVoicevoxSpeech &speech) {
  if (!audioQuery.isObject())
    return;
  audioQuery["speedScale"] = speech.speed;
  audioQuery["intonationScale"] = speech.intonation;
  audioQuery["volumeScale"] = speech.volume;
  audioQuery["prePhonemeLength"] = speech.prePhonemeLength;
  audioQuery["postPhonemeLength"] = speech.postPhonemeLength;
  if (speech.pitch == 0.0f)
    return;
  const double shift = speech.pitch * std::numbers::ln2 / 12.0;
  // Only what is there: writing through [] would add the members it names.
  const auto isArray = [](const Json &object, const char *key) {
    const Json *member = object.find(key);
    return member && member->isArray();
  };
  if (!isArray(audioQuery, "accent_phrases"))
    return;
  for (auto &phrase : audioQuery["accent_phrases"].elements()) {
    if (isArray(phrase, "moras"))
      for (auto &mora : phrase["moras"].elements())
        shiftPitch(mora, shift);
    if (phrase.has("pause_mora"))
      shiftPitch(phrase["pause_mora"], shift);
  }
}
