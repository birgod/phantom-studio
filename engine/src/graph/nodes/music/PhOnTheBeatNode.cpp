#include "graph/nodes/music/PhOnTheBeatNode.hpp"

#include "PhEngine.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <utility>

PhOnTheBeatNode::PhOnTheBeatNode() {
  setName("On the Beat");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("in");
  addExecInput("cancel");
  addExecOutput("out");
  addOutput("waiting", "bool");
}

void PhOnTheBeatNode::setEvery(const std::string &every) {
  if (_every == every)
    return;
  _every = every;
  notifyPropertyChanged("every");
}
std::string PhOnTheBeatNode::everyOptions() const {
  return PhMusicalLength::options();
}

void PhOnTheBeatNode::onStart() {
  _seenIn = findInput("in")->revision();
  _seenCancel = findInput("cancel")->revision();
  _wait.end();
}

void PhOnTheBeatNode::process() {
  const auto pulsed = [&](const char *pin, uint64_t &seen) {
    const uint64_t revision = findInput(pin)->revision();
    return std::exchange(seen, revision) != revision;
  };
  if (pulsed("cancel", _seenCancel))
    _wait.end();
  // Another while one waits is for the same line.
  if (pulsed("in", _seenIn) && !_wait.isWaiting())
    if (const auto length = PhMusicalLength::parse(_every))
      _wait.begin(*length);
  if (auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
      server && _wait.due(server->music(), server->mixTime(), 0.0, 0.0))
    findOutput("out")->setValue(++_pulses);
  findOutput("waiting")->setValue(_wait.isWaiting());
}

PH_REGISTRATION {
  PhType<PhOnTheBeatNode>("OnTheBeatNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Holds a pulse back until the next bar or beat of the music. "
                "At once while the music stands. A player is more exact with "
                "its own Quantize.")
      .method("everyOptions", &PhOnTheBeatNode::everyOptions)
      .property("every", &PhOnTheBeatNode::every, &PhOnTheBeatNode::setEvery)
      .meta(PhMeta::OptionsMethod, "everyOptions")
      .meta(PhMeta::Description, "What it waits for: 1/4, 1 bar, 4 bars.");
}
