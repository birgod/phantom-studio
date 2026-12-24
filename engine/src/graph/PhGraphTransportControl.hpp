#pragma once

#include "audio/PhBeatWait.hpp"
#include "core/PhTransport.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>
#include <string>

class PhGraphNode;

// What a node's transport pins asked for since it last looked. A value, so a
// node that drives a player in another scene can carry it to that scene's
// thread and apply it there.
struct PH_API PhTransportCommands {
  bool stop = false;
  bool pause = false;
  bool cue = false;
  bool restart = false;
  bool play = false;
  double from = 0.0; // where cue and restart go
  // When play and restart start, on the mix clock: the step's start moment, so
  // everything one pulse starts starts on one sample. Negative starts at once.
  double at = -1.0;
  bool onLine = false;   // of the music: what plays goes on until then
  double pauseAt = -1.0; // the moment what plays gives way; negative for none
  std::optional<bool> mute;

  bool any() const {
    return stop || pause || cue || restart || play || mute || pauseAt >= 0.0;
  }
  // In that order, so a stop and a play pulsed together end up playing.
  void applyTo(PhTransport &transport) const;
};

/**
 * @brief Standard transport control ports for a player-driving graph node
 *
 * Adds exec pulses (play / pause / stop / restart / cue), the `from` they
 * restart and cue at, and a mute input, and reads them as PhTransportCommands.
 * Lets any node that owns or reaches a player be driven from the graph with the
 * same exec convention as PhAnimationNode. The status half reports the player
 * back: whether it plays, where it is, and an `ended` pulse when it runs out.
 *
 * With a `quantize`, a play, a restart, a stop and a pause wait for the next
 * line of the music's grid and happen on its sample; the last one asked for is
 * the one that does. What a player cannot do to the sample happens on the first
 * step there.
 */
class PH_API PhGraphTransportControl {
public:
  // Add the control ports to a node (call in its constructor).
  static void addPorts(PhGraphNode &node);
  // The pulses that arrived since the last call.
  PhTransportCommands take(PhGraphNode &node);
  // take() and apply, for a node whose player is its own (call in process()).
  void apply(PhGraphNode &node, PhTransport &transport) {
    take(node).applyTo(transport);
  }

  // Outputs: playing, position, waiting, and `ended` (exec).
  static void addStatusPorts(PhGraphNode &node);
  // Write them; `ended` pulses when the state turns to Ended.
  void report(PhGraphNode &node, PhPlaybackState state, double position);

  // A length of the music ("1 bar"), or nothing: at once.
  const std::string &quantize() const { return _quantize; }
  // False when it is that already.
  bool setQuantize(const std::string &quantize);
  // The usual ones, with the empty one first (PhMeta::OptionsMethod).
  static std::string quantizeOptions();
  // Whether something waits for its line. False from the start on.
  bool isWaiting() const { return _wait.isWaiting(); }
  void reset();

private:
  void hold(PhGraphNode &node, PhTransportCommands &commands);

  std::string _quantize;
  std::optional<PhMusicalLength> _every;
  PhBeatWait _wait;
  PhTransportCommands _held;   // for that line
  PhTransportCommands _ending; // a stop or a pause whose line is near
  uint64_t _lastPlay = 0;
  uint64_t _lastPause = 0;
  uint64_t _lastStop = 0;
  uint64_t _lastRestart = 0;
  uint64_t _lastCue = 0;
  uint64_t _lastMute = 0;
  PhPlaybackState _reported = PhPlaybackState::Stopped;
  uint64_t _endedPulse = 0;
};
