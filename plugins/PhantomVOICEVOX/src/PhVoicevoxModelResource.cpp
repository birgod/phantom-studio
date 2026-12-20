#include "PhVoicevoxModelResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhVoicevoxCore.hpp"

void PhVoicevoxModelResource::sourceChanged() {
  _error.clear();
  _voices = filePath().empty() ? std::vector<PhAiVoice>{}
                               : phVoicevoxModelVoices(filePath(), &_error);
}

std::string PhVoicevoxModelResource::voiceNames() const {
  if (_voices.empty())
    return _error.empty() ? "no voices" : "cannot be read: " + _error;
  std::string names;
  for (const auto &voice : _voices)
    names += (names.empty() ? "" : ", ") + voice.name;
  return names;
}

PH_REGISTRATION {
  PhType<PhVoicevoxModelResource>("VoicevoxModelResource")
      .module("VOICEVOX")
      .type_meta(PhMeta::Category, "AI")
      .constructor<>()
      .base_class<PhAiModelResource>()
      .type_meta(PhMeta::Extensions, "vvm")
      .readonly_property("voices", &PhVoicevoxModelResource::voiceNames)
      .meta(PhMeta::Description,
            "The characters and styles this model speaks in. Each has its "
            "own terms of use; credit it as \"VOICEVOX: <character>\".");
}
