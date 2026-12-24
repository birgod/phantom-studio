#include "graph/PhGraphTransportControl.hpp"

#include "PhEngine.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhShowClock.hpp"
#include "core/PhTransport.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhVariant.hpp"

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
  if (pauseAt >= 0.0)
    transport.pauseAt(pauseAt);
  if (cue)
    transport.cue(from);
  if (restart) {
    // Stopped first, so a player that ran to its end does not go back to 0.
    if (!onLine || !transport.isPlaying())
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
    if (auto *graph = node.graph())
      commands.at = graph->startMoment();
  if (auto *from = node.findInput("from"); from && from->value().isValid())
    commands.from = from->value().toReal();
  if (auto *mute = node.findInput("mute");
      mute && pulsed(node, "mute", _lastMute))
    commands.mute = mute->value().toBool();
  hold(node, commands);
  return commands;
}

// Keeps back what has to wait, and lets go of what has waited.
void PhGraphTransportControl::hold(PhGraphNode &node,
                                   PhTransportCommands &commands) {
  auto *graph = node.graph();
  auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!_every || !graph || !audio) {
    _wait.end();
    _ending = {};
    return;
  }
  // All that one step asks for waits for one line.
  const double now =
      graph->startMoment() - PhShowClock::lead(PhGraph::kStartLead);
  if (commands.play || commands.restart || commands.stop || commands.pause) {
    _held = commands;
    commands.play = commands.restart = commands.stop = commands.pause = false;
    _wait.begin(*_every);
  }
  if (const auto line =
          _wait.due(audio->music(), now, PhShowClock::lead(PhBeatWait::kReach),
                    PhGraph::kStartLead)) {
    commands.at = audio->music().isPlaying() ? *line : graph->startMoment();
    if (_held.play || _held.restart) {
      commands.onLine = true;
      // Stopped and played at once, it begins anew.
      commands.restart = _held.restart || _held.stop;
      commands.play = !commands.restart;
      if (!_held.restart && _held.stop)
        commands.from = 0.0;
      _ending = {};
    } else {
      _ending = _held;
      _ending.at = commands.pauseAt = commands.at;
    }
  }
  if ((_ending.stop || _ending.pause) && now >= _ending.at) {
    commands.stop = _ending.stop;
    commands.pause = _ending.pause;
    commands.pauseAt = -1.0;
    _ending = {};
  }
}

bool PhGraphTransportControl::setQuantize(const std::string &quantize) {
  if (_quantize == quantize)
    return false;
  _quantize = quantize;
  _every = PhMusicalLength::parse(quantize);
  return true;
}

std::string PhGraphTransportControl::quantizeOptions() {
  return "\tat once\n" + PhMusicalLength::options();
}

void PhGraphTransportControl::reset() {
  _wait.end();
  _ending = {};
}

void PhGraphTransportControl::addStatusPorts(PhGraphNode &node) {
  node.addOutput("playing", "bool");
  node.addOutput("position", "number");
  node.addOutput("waiting", "bool");
  node.addExecOutput("ended");
}

void PhGraphTransportControl::report(PhGraphNode &node, PhPlaybackState state,
                                     double position) {
  if (auto *port = node.findOutput("playing"))
    port->setValue(PhVariant(state == PhPlaybackState::Playing));
  if (auto *port = node.findOutput("position"))
    port->setValue(PhVariant(position));
  if (auto *port = node.findOutput("waiting"))
    port->setValue(PhVariant(isWaiting()));
  if (state == PhPlaybackState::Ended && _reported != PhPlaybackState::Ended)
    if (auto *port = node.findOutput("ended"))
      port->setValue(++_endedPulse);
  _reported = state;
}
