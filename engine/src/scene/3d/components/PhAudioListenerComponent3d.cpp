#include "scene/3d/components/PhAudioListenerComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

void PhAudioListenerComponent3d::setHeadphones(bool headphones) {
  if (_headphones == headphones)
    return;
  _headphones = headphones;
  notifyPropertyChanged("headphones");
}

PH_REGISTRATION {
  PhType<PhAudioListenerComponent3d>("AudioListenerComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Category, "Audio")
      .typeMeta(PhMeta::Unique)
      .property("headphones", &PhAudioListenerComponent3d::headphones,
                &PhAudioListenerComponent3d::setHeadphones)
      .meta(PhMeta::Description,
            "Makes what is heard for headphones, with sounds above and behind, "
            "instead of for the speakers of a room.");
}
