#include "scene/PhTimelineTrial.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimelinePlayer.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/PhMusicalTransport.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "scene/PhAnimationPreview.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhTimelineRecording.hpp"

#include <algorithm>
#include <memory>
#include <utility>

void PhTimelineTrial::setClock(PhTimelinePlayer &player) {
  auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!audio)
    return;
  player.setClock([&player, audio] {
    // It runs once somebody asks for the output, which nobody has where
    // nothing is heard: a timeline of lamps and moves goes on all the same.
    if (const double time = audio->mixTime();
        time > 0.0 || !(player.isPlaying() || player.chasing()))
      return time;
    audio->outputDevice();
    return audio->mixTime();
  });
}

void PhTimelineTrial::setMusic(PhTimelinePlayer &player) {
  if (auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>())
    player.setMusic(std::make_shared<PhMusicalTransport>(audio->music()));
}

void PhTimelineTrial::setWrite(PhTimelinePlayer &player,
                               PhComponent &component) {
  // The component owns the player, so it outlives the call.
  player.setWrite(
      [&component](const PhAnimationBinding &binding, const PhVariant &value) {
        const PhSceneNode *node = component.ownerNode();
        const PhScene *scene = node ? node->scene() : nullptr;
        if (scene && scene->sceneState() == PhScene::SceneState::Stopped)
          scene->animationPreview().put(binding, value);
        else
          binding.apply(value);
      });
}

void PhTimelineTrial::show(PhObject &component, PhScene &scene,
                           PhTimelinePlayer &player) {
  if (scene.sceneState() != PhScene::SceneState::Stopped) {
    player.evaluate(&scene);
    return;
  }
  scene.animationPreview().show(component, [&] {
    // The timelines it plays set nothing again unless they are cued again.
    if (!player.isPlaying())
      player.cue(player.time());
    player.passAnew();
    player.evaluate(&scene);
  });
}

void PhTimelineTrial::step(PhObject &component, PhScene &scene,
                           PhTimelinePlayer &player) {
  const double moment = scene.contentTime();
  const double passed = moment - std::exchange(_moment, moment);
  const PhPlaybackState before = std::exchange(_state, player.playbackState());
  if (before != PhPlaybackState::Playing) {
    // Standing still it sets nothing, and what it moves is anyone's.
    if (!player.isPlaying()) {
      if (before != _state && _state == PhPlaybackState::Stopped)
        end(component, &scene, player);
      return;
    }
    setMusic(player);
    player.passAnew();
  } else {
    player.advance(std::max(passed, 0.0));
  }
  if (player.isPlaying())
    scene.animationPreview().begin(component);
  // Once more after it was paused, for its players and what it recorded.
  player.evaluate(&scene);
  // Links are brought together before this, by what was there then.
  scene.settleLinks();
  _state = player.playbackState();
  if (_state != PhPlaybackState::Playing)
    phKeepRecorded(component, &scene, player);
  if (_state == PhPlaybackState::Stopped)
    end(component, &scene, player);
}

void PhTimelineTrial::end(PhObject &component, PhScene *scene,
                          PhTimelinePlayer &player) {
  if (player.isPlaying())
    player.pause();
  _state = player.playbackState();
  if (scene && scene->animationPreview().shown() == &component)
    scene->animationPreview().end();
}
