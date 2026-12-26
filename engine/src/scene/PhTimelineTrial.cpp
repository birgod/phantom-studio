#include "scene/PhTimelineTrial.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimelinePlayer.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/PhMusicalTransport.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "scene/PhScene.hpp"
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

void PhTimelineTrial::step(PhObject &component, PhScene &scene,
                           PhTimelinePlayer &player) {
  const double moment = scene.contentTime();
  const double passed = moment - std::exchange(_moment, moment);
  if (!_plays) {
    // Standing still it sets nothing, and what it moves is anyone's.
    if (!player.isPlaying())
      return;
    setMusic(player);
  } else {
    player.advance(std::max(passed, 0.0));
  }
  // Once more after it was paused, for its players and what it recorded.
  player.evaluate(&scene);
  // Links are brought together before this, by what was there then.
  scene.settleLinks();
  _plays = player.isPlaying();
  if (!_plays)
    phKeepRecorded(component, &scene, player);
}

void PhTimelineTrial::end(PhTimelinePlayer &player) {
  if (player.isPlaying())
    player.pause();
  _plays = false;
}
