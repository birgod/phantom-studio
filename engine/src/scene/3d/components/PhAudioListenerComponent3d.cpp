#include "scene/3d/components/PhAudioListenerComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

PH_REGISTRATION {
  PhType<PhAudioListenerComponent3d>("AudioListenerComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Category, "Audio")
      .typeMeta(PhMeta::Unique);
}
