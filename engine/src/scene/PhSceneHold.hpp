#pragma once

#include <string>
#include <vector>

class PhAudioStem;
class PhScene;

/**
 * @brief A scene that is paused, as far as it plays by a clock of its own
 *
 * Timelines, sounds and movies go by the mix clock, which does not stop for a
 * scene: they are paused with it, and go on with it from where they were. What
 * else sounds -- the patch of a graph, a voice let go -- is held in the mix.
 */
class PhSceneHold {
public:
  // Once a step.
  void follow(PhScene &scene, PhAudioStem &sound, double mixTime);
  // The scene stopped: nothing is to go on.
  void forget() { _playing.clear(); }

private:
  bool _isHeld = false;
  // Those to go on, by the id of what plays them; timelines first.
  std::vector<std::string> _playing;
};
