#include "graph/run/PhGraphSession.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "core/PhRef.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphExecutor.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "graph/run/PhGraphClaims.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "graph/run/PhGraphRunServer.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <map>

struct PhGraphSession::Impl {
  enum class Phase {
    Over,
    Running,
    // What is started in it is ending.
    EndingParts,
    CleaningUp,
  };

  PhGraphContainer &contents;
  PhGraphExecutor &executor;
  // It may be removed while a start of an open graph goes on.
  PhRef<PhGraphInputNode> input;
  double timeout = 0.0;
  double stopTimeout = 0.0;
  std::shared_ptr<PhGraphRun> run;
  Phase phase = Phase::Over;
  double stoppingFor = 0.0;
  PhGraphRunInfo info;

  std::vector<PhContainerNode *> parts() const {
    std::vector<PhContainerNode *> going;
    for (auto *node : phNodesSteppedWith(contents))
      if (auto *part = dynamic_cast<PhContainerNode *>(node);
          part && part->isGoing())
        going.push_back(part);
    return going;
  }

  // What goes on in it would be cut off with it.
  void endParts() {
    phase = Phase::EndingParts;
    executor.holdPulses();
    for (auto *part : parts())
      part->cancel();
  }

  void cleanUp() {
    phase = Phase::CleaningUp;
    stoppingFor = 0.0;
    executor.holdPulses();
    if (auto *node = input.get()) {
      executor.follow(*node);
      node->trigger("stopping");
    }
  }

  bool over() {
    phase = Phase::Over;
    info.output = PhVariant(
        std::make_shared<std::map<std::string, PhVariant>>(run->output()));
    if (auto *runs = PhEngine::getInstance().findSubsystem<PhGraphRunServer>())
      runs->claims().release(run);
    executor.setRun(nullptr);
    if (info.state == PhGraphRunState::Failed) {
      const std::string kept = run ? run->keptId() : std::string();
      PH_LOG_WARN("Graph {} did not finish{}{}: {}", info.graph,
                  info.nodeName.empty() ? "" : " at " + info.nodeName,
                  kept.empty() ? "" : " (in run " + kept + ")", info.error);
    }
    run.reset();
    return true;
  }
};

PhGraphSession::PhGraphSession(PhGraphContainer &contents,
                               PhGraphExecutor &executor)
    : _impl(new Impl{contents, executor}) {}

PhGraphSession::~PhGraphSession() {
  if (isGoing())
    _impl->over();
}

bool PhGraphSession::isGoing() const {
  return _impl->phase != Impl::Phase::Over;
}
bool PhGraphSession::isStopping() const {
  return isGoing() && _impl->phase != Impl::Phase::Running;
}
const std::shared_ptr<PhGraphRun> &PhGraphSession::run() const {
  return _impl->run;
}
const PhGraphRunInfo &PhGraphSession::info() const { return _impl->info; }

PhVariant PhGraphSession::outputs() const {
  auto values = std::make_shared<std::map<std::string, PhVariant>>();
  if (const auto given =
          _impl->info.output.getAs<std::map<std::string, PhVariant>>())
    *values = *given;
  for (const auto *node : _impl->contents.getNodes())
    if (const auto *output = dynamic_cast<const PhGraphOutputNode *>(node))
      for (const auto *pin : output->getInputs())
        if (pin->isData())
          if (auto &value = (*values)[pin->getName()]; !value.isValid())
            value = pin->value();
  return PhVariant(std::move(values));
}

std::string PhGraphSession::begin(PhGraphInputNode *input,
                                  const PhVariant &values,
                                  const std::string &name,
                                  std::shared_ptr<PhGraphRun> outer,
                                  std::shared_ptr<PhGraphRun> given) {
  if (isGoing())
    return "it is going on";
  _impl->info = {};
  _impl->info.graph = name;
  _impl->info.input = values;
  _impl->info.startedAt =
      std::chrono::duration<double>(
          std::chrono::system_clock::now().time_since_epoch())
          .count();
  const auto refuse = [&](const std::string &why) {
    _impl->info.state = PhGraphRunState::Failed;
    _impl->info.error = why;
    PH_LOG_WARN("{} did not start: {}", name, why);
    return why;
  };
  if (!input)
    return refuse("it has no Graph Input to start from");

  auto run = given ? std::move(given) : std::make_shared<PhGraphRun>();
  if (outer) {
    run->outer = std::move(outer);
    run->stop = run->outer->stop;
  }

  // An input's name stands for what it was given.
  const auto parameters = phGraphParameters(input->inputs());
  std::vector<std::string> claimed;
  for (const auto &written : input->exclusive()) {
    const auto parameter =
        std::ranges::find(parameters, written, &PhGraphParameter::name);
    if (parameter == parameters.end()) {
      claimed.push_back(written);
      continue;
    }
    const auto given = values.getAs<std::map<std::string, PhVariant>>();
    const auto value = given ? given->find(written)
                             : std::map<std::string, PhVariant>::iterator{};
    claimed.push_back(phValueText(
        given && value != given->end() ? value->second : parameter->fallback));
  }
  if (auto *runs = PhEngine::getInstance().findSubsystem<PhGraphRunServer>())
    if (const std::string why = runs->claims().take(claimed, run, name);
        !why.empty())
      return refuse(why);

  _impl->input = input;
  _impl->timeout = input->timeout();
  _impl->stopTimeout = input->stopTimeout();
  _impl->run = std::move(run);
  _impl->phase = Impl::Phase::Running;
  _impl->info.state = PhGraphRunState::Running;
  _impl->executor.setRun(_impl->run);
  return {};
}

void PhGraphSession::stop(PhGraphRunState state, const std::string &why) {
  if (_impl->phase != Impl::Phase::Running)
    return;
  _impl->info.state = state;
  _impl->info.error = why;
  _impl->run->clearFailure();
  _impl->endParts();
  if (_impl->parts().empty())
    _impl->cleanUp();
}

bool PhGraphSession::settle(double deltaTime) {
  if (!isGoing())
    return false;
  PhGraphRun &run = *_impl->run;
  _impl->info.duration += deltaTime;
  if (_impl->phase == Impl::Phase::Running) {
    if (run.hasOutput()) {
      _impl->info.state = PhGraphRunState::Succeeded;
      if (_impl->parts().empty())
        return _impl->over();
      _impl->endParts();
      return false;
    }
    if (run.failed()) {
      _impl->info.nodeId = run.failedNode();
      _impl->info.nodeName = run.failedNodeName();
      stop(PhGraphRunState::Failed, run.failure());
    } else if (_impl->timeout > 0.0 && _impl->info.duration > _impl->timeout) {
      stop(PhGraphRunState::Failed,
           std::format("took longer than {} s", _impl->timeout));
    }
    return false;
  }

  // A failure here changes nothing about how it ends, and must not hold up the
  // rest of the clean-up.
  if (run.failed()) {
    PH_LOG_WARN("Graph {}: cleaning up, {} failed: {}", _impl->info.graph,
                run.failedNodeName(), run.failure());
    run.clearFailure();
  }
  if (_impl->phase == Impl::Phase::EndingParts) {
    if (!_impl->parts().empty())
      return false;
    if (_impl->info.state == PhGraphRunState::Succeeded)
      return _impl->over();
    _impl->cleanUp();
    return false;
  }
  _impl->stoppingFor += deltaTime;
  if (!run.hasOutput() && !_impl->executor.isQuiet()) {
    if (_impl->stoppingFor < _impl->stopTimeout)
      return false;
    PH_LOG_WARN("Graph {} was still cleaning up after {} s", _impl->info.graph,
                _impl->stopTimeout);
  }
  // What the clean-up said last.
  for (auto *node : _impl->contents.getNodes())
    if (dynamic_cast<PhGraphOutputNode *>(node))
      _impl->executor.readInputs(*node);
  return _impl->over();
}
