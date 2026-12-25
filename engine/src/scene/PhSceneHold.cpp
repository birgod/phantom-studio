#include "scene/PhSceneHold.hpp"

#include "animation/PhTimelinePlayer.hpp"
#include "audio/device/PhAudioStem.hpp"
#include "core/PhTransportProvider.hpp"
#include "scene/PhScene.hpp"

#include <utility>

namespace {
PhTransport *transportOf(PhObject *object) {
  auto *provider = dynamic_cast<PhTransportProvider *>(object);
  return provider ? provider->transport() : nullptr;
}

// Whether something else says where it is.
bool isFollowing(PhScene &scene, const PhTimelinePlayer &timeline) {
  return timeline.chasing() || timeline.isLed() ||
         PhTimelinePlayer::isConducted(&scene, timeline);
}
} // namespace

void PhSceneHold::follow(PhScene &scene, PhAudioStem &sound, double mixTime) {
  const bool isHeld = scene.sceneState() == PhScene::SceneState::Paused;
  if (std::exchange(_isHeld, isHeld) == isHeld)
    return;
  sound.setHeld(isHeld);

  if (!isHeld) {
    for (const std::string &id : std::exchange(_playing, {})) {
      PhTransport *transport = transportOf(scene.findObjectById(id));
      if (!transport)
        continue;
      if (auto *timeline = dynamic_cast<PhTimelinePlayer *>(transport))
        timeline->playAt(mixTime, timeline->time());
      else
        transport->play();
    }
    return;
  }

  // ⚠️ Timelines first: what they play is paused by them, and played on by them
  // too.
  const auto objects = scene.collectObjects();
  for (PhObject *object : objects)
    if (auto *timeline = dynamic_cast<PhTimelinePlayer *>(transportOf(object));
        timeline && timeline->isPlaying() && !isFollowing(scene, *timeline)) {
      timeline->pause();
      _playing.push_back(object->id());
    }
  for (PhObject *object : objects)
    if (PhTransport *transport = transportOf(object);
        transport && transport->isPlaying() &&
        !dynamic_cast<PhTimelinePlayer *>(transport)) {
      transport->pause();
      _playing.push_back(object->id());
    }
}
