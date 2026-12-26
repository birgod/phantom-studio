#pragma once

#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"

class PhComponent;
class PhObject;
class PhScene;
class PhTimelinePlayer;

/**
 * @brief A Timeline component's timeline, played while its scene is stopped
 *
 * To try it, as a movie and particles are. All of it plays: what it animates,
 * and the players its clips name. When the scene does start it is not playing.
 *
 * What it animates is only shown (PhAnimationPreview), until it is stopped.
 */
class PH_API PhTimelineTrial {
public:
  // `player` counts on the mix clock, so the players it starts are started on
  // their own clock. Before it is told to play: it notes when that was.
  static void setClock(PhTimelinePlayer &player);
  // What its Music tracks conduct. Not before it plays: one that is only edited
  // keeps its hands off the tempo of everything else.
  static void setMusic(PhTimelinePlayer &player);
  // Where the timeline of `component` puts what it animates: into the scene
  // that runs, and only in sight in one that does not.
  static void setWrite(PhTimelinePlayer &player, PhComponent &component);
  // Where it is put, playing or not.
  static void show(PhObject &component, PhScene &scene,
                   PhTimelinePlayer &player);

  // With each update of the content of a component that is not started.
  void step(PhObject &component, PhScene &scene, PhTimelinePlayer &player);
  // The scene starts, or the component is switched off.
  void end(PhObject &component, PhScene *scene, PhTimelinePlayer &player);

private:
  PhPlaybackState _state = PhPlaybackState::Stopped; // as of the last step
  double _moment = 0.0;
};
