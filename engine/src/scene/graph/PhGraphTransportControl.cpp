#include "scene/graph/PhGraphTransportControl.hpp"

#include "core/PhTransport.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"

namespace {
// Whether the pin has pulsed since `last`.
bool pulsed(PhGraphNode &node, const char *name, uint64_t &last) {
  auto *port = node.findInput(name);
  if (!port)
    return false;
  const uint64_t revision = port->revision();
  if (revision == 0 || revision == last)
    return false;
  last = revision;
  return true;
}
} // namespace

void PhTransportCommands::applyTo(PhTransport &transport) const {
  if (stop)
    transport.stop();
  if (pause)
    transport.pause();
  if (cue)
    transport.cue(from);
  if (restart) {
    // Stopped first, so a player that ran to its end does not go back to 0.
    transport.stop();
    if (at >= 0.0) {
      transport.playAt(at, from);
    } else {
      transport.seek(from);
      transport.play();
    }
  }
  if (play && !transport.isPlaying()) {
    if (at >= 0.0)
      transport.playAt(at, transport.playbackState() == PhPlaybackState::Ended
                               ? 0.0
                               : transport.position());
    else
      transport.play();
  }
  if (mute)
    transport.setMute(*mute);
}

void PhGraphTransportControl::addPorts(PhGraphNode &node) {
  node.addExecInput("play");
  node.addExecInput("pause");
  node.addExecInput("stop");
  node.addExecInput("restart");
  node.addExecInput("cue");
  node.addInput("from", "number");
  node.addInput("mute", "bool");
}

PhTransportCommands PhGraphTransportControl::take(PhGraphNode &node) {
  PhTransportCommands commands;
  commands.stop = pulsed(node, "stop", _lastStop);
  commands.pause = pulsed(node, "pause", _lastPause);
  commands.cue = pulsed(node, "cue", _lastCue);
  commands.restart = pulsed(node, "restart", _lastRestart);
  commands.play = pulsed(node, "play", _lastPlay);
  if (commands.play || commands.restart)
    if (auto *graph = node.getGraph())
      commands.at = graph->startMoment();
  if (auto *from = node.findInput("from"); from && from->value().isValid())
    commands.from = from->value().toReal();
  if (auto *mute = node.findInput("mute");
      mute && pulsed(node, "mute", _lastMute))
    commands.mute = mute->value().toBool();
  return commands;
}

void PhGraphTransportControl::addStatusPorts(PhGraphNode &node) {
  node.addOutput("playing", "bool");
  node.addOutput("position", "number");
  node.addExecOutput("ended");
}

void PhGraphTransportControl::report(PhGraphNode &node, PhPlaybackState state,
                                     double position) {
  if (auto *port = node.findOutput("playing"))
    port->setValue(PhVariant(state == PhPlaybackState::Playing));
  if (auto *port = node.findOutput("position"))
    port->setValue(PhVariant(position));
  if (state == PhPlaybackState::Ended && _reported != PhPlaybackState::Ended)
    if (auto *port = node.findOutput("ended"))
      port->setValue(++_endedPulse);
  _reported = state;
}
