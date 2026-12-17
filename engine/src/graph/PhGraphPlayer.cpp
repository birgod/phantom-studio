#include "graph/PhGraphPlayer.hpp"

#include "PhEngine.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/graph/PhGraphReferenceNode.hpp"
#include "graph/run/PhGraphLibrary.hpp"
#include "graph/run/PhGraphRunServer.hpp"

#include <chrono>
#include <map>
#include <utility>

using Values = std::map<std::string, PhVariant>;

struct PhGraphPlayer::Impl {
  PhGraph graph;
  PhGraphReferenceNode *node = nullptr;
  PhVariant inputs;
  std::string self;
  // What the node is, as last taken up here.
  std::shared_ptr<const PhGraphDefinition> definition;
  uint64_t revision = 0; // PhGraphLibrary::revision then
  bool playing = false;
  bool starts = false; // with the scene
  // One that plays Always is on.
  bool on = false;
  std::map<std::string, uint64_t> ends;
  PhGraphRunInfo info;
  PhSignal<PhGraphRunInfo> finished;

  // It has no end to come to.
  bool isContinuous() const { return node->mode() == PhGraphPartMode::Always; }
  bool isGraph() const {
    return definition && !definition->assetId.empty() &&
           definition->error.empty();
  }

  // Puts what is given on the node's pins.
  void give() {
    if (!definition)
      return;
    const auto given = inputs.getAs<Values>();
    for (const auto &parameter : definition->signature.inputs) {
      auto *pin = node->findInput(parameter.name);
      if (!pin || parameter.isExec())
        continue;
      const auto value =
          given ? given->find(parameter.name) : Values::iterator{};
      if (given && value != given->end())
        pin->setValue(value->second);
      else if (parameter.type == "node" && !self.empty() &&
               !parameter.fallback.isValid())
        pin->setValue(PhVariant(self));
      else if (pin->value().isValid())
        pin->setValue(PhVariant());
    }
  }

  // The node may have become another graph, or a newer version of it: at once,
  // or when what went on was over.
  void takeUp() {
    if (definition == node->definition())
      return;
    definition = node->definition();
    if (definition)
      node->setName(definition->name);
    give();
    noteEnds();
    settle();
  }

  // A graph that has an end listens for its start all the while; one that has
  // none plays when it is on.
  void settle() {
    const bool plays = playing && (on || !isContinuous());
    if (plays == graph.isStarted())
      return;
    if (plays) {
      graph.startNode();
      noteEnds();
    } else {
      graph.stopNode();
    }
  }

  void noteEnds() {
    for (const char *end : {"done", "failed", "cancelled"})
      ends[end] = node->pulses(end);
  }

  // Which end it came to since last asked; empty for none.
  std::string ended() {
    if (isContinuous())
      return {};
    std::string which;
    for (auto &[end, seen] : ends) {
      const uint64_t now = node->pulses(end);
      if (std::exchange(seen, now) != now)
        which = end;
    }
    return which;
  }

  void tell(PhGraphRunState state, const PhVariant &output,
            const std::string &error) {
    on = false;
    info.state = state;
    info.output = output;
    info.error = error;
    finished.notify(info);
  }
};

PhGraphPlayer::PhGraphPlayer() : _impl(std::make_unique<Impl>()) {
  _impl->node = static_cast<PhGraphReferenceNode *>(
      _impl->graph.addNode(std::make_shared<PhGraphReferenceNode>()));
}

PhGraphPlayer::~PhGraphPlayer() = default;

const std::string &PhGraphPlayer::graph() const { return _impl->node->asset(); }

void PhGraphPlayer::setGraph(const std::string &graph) {
  // What goes on was of the other one.
  if (!_impl->isContinuous())
    cancel();
  _impl->node->setAsset(graph);
  _impl->takeUp();
}

const PhVariant &PhGraphPlayer::inputs() const { return _impl->inputs; }

void PhGraphPlayer::setInputs(const PhVariant &inputs) {
  _impl->inputs = inputs.getAs<Values>() ? inputs : PhVariant();
  _impl->give();
}

void PhGraphPlayer::setInput(const std::string &name, const PhVariant &value) {
  const auto given = _impl->inputs.getAs<Values>();
  // A value on a pin is shared: never changed in place.
  auto changed = std::make_shared<Values>(given ? *given : Values());
  if (value.isValid())
    (*changed)[name] = value;
  else
    changed->erase(name);
  _impl->inputs = PhVariant(std::move(changed));
  _impl->give();
}

std::string PhGraphPlayer::choices() { return PhGraphLibrary::choices(); }

PhVariant PhGraphPlayer::parameters() const {
  const auto &definition = _impl->definition;
  return phDescribeParameters(definition ? definition->signature.inputs
                                         : std::vector<PhGraphParameter>());
}

void PhGraphPlayer::setSelf(const std::string &nodeId) {
  if (_impl->self == nodeId)
    return;
  _impl->self = nodeId;
  _impl->give();
}

PhVariant PhGraphPlayer::outputs() const {
  auto values = std::make_shared<Values>();
  if (_impl->definition)
    for (const auto &parameter : _impl->definition->signature.outputs)
      if (const auto *pin = _impl->node->findOutput(parameter.name);
          pin && !parameter.isExec())
        (*values)[parameter.name] = pin->value();
  return PhVariant(std::move(values));
}

PhVariant PhGraphPlayer::output(const std::string &name) const {
  const auto *pin = _impl->node->findOutput(name);
  return pin ? pin->value() : PhVariant();
}

void PhGraphPlayer::start() {
  if (!_impl->playing || !_impl->isGraph())
    return;
  const bool went = isRunning();
  _impl->on = true;
  _impl->settle();
  if (!went) {
    _impl->info = {};
    _impl->info.graph = _impl->node->getName();
    _impl->info.input = _impl->inputs;
    _impl->info.startedAt =
        std::chrono::duration<double>(
            std::chrono::system_clock::now().time_since_epoch())
            .count();
  }
  if (!_impl->isContinuous())
    pulse("start");
}

void PhGraphPlayer::cancel() {
  if (!_impl->playing || !isRunning())
    return;
  if (_impl->isContinuous()) {
    _impl->on = false;
    _impl->settle();
    return;
  }
  pulse("cancel");
}

PhGraphPartMode PhGraphPlayer::mode() const { return _impl->node->mode(); }

void PhGraphPlayer::setMode(PhGraphPartMode mode) {
  if (mode == this->mode())
    return;
  // What goes on is of the other way.
  cancel();
  _impl->node->setMode(mode);
  _impl->definition = nullptr;
  _impl->takeUp();
  _impl->on = _impl->playing && _impl->starts && _impl->isContinuous() &&
              _impl->isGraph();
  _impl->settle();
}

void PhGraphPlayer::pulse(const std::string &input) {
  _impl->node->pulse(input);
}

bool PhGraphPlayer::isRunning() const {
  return _impl->playing && (_impl->on || _impl->node->isGoing());
}

std::string PhGraphPlayer::error() const {
  if (_impl->isContinuous())
    return {};
  const auto *pin = _impl->node->findOutput("error");
  return pin && pin->value().isString() ? pin->value().toString()
                                        : std::string();
}

PhDiagnostic PhGraphPlayer::status() const { return _impl->node->status(); }

PhSignal<PhGraphRunInfo> &PhGraphPlayer::finished() { return _impl->finished; }

void PhGraphPlayer::load() { _impl->graph.loadNode(); }
void PhGraphPlayer::unload() { _impl->graph.unloadNode(); }

void PhGraphPlayer::play(bool starts) {
  _impl->playing = true;
  _impl->starts = starts;
  _impl->settle();
  if (starts)
    start();
}

void PhGraphPlayer::stop() {
  const bool ran = isRunning() && !_impl->isContinuous();
  _impl->graph.stopNode();
  _impl->playing = false;
  _impl->on = false;
  if (ran)
    _impl->tell(PhGraphRunState::Stopped, outputs(), "stopped");
}

void PhGraphPlayer::step(double deltaTime) {
  if (!_impl->playing)
    return;
  if (isRunning())
    _impl->info.duration += deltaTime;
  _impl->graph.updateNode(deltaTime);
  if (const std::string end = _impl->ended(); !end.empty())
    _impl->tell(end == "done"     ? PhGraphRunState::Succeeded
                : end == "failed" ? PhGraphRunState::Failed
                                  : PhGraphRunState::Stopped,
                outputs(), error());
  _impl->takeUp();
}

void PhGraphPlayer::refresh() {
  auto *runs = PhEngine::getInstance().findSubsystem<PhGraphRunServer>();
  const uint64_t revision = runs ? runs->library().revision() : 0;
  if (revision == _impl->revision)
    return;
  _impl->revision = revision;
  _impl->graph.refreshParts();
  _impl->takeUp();
}
