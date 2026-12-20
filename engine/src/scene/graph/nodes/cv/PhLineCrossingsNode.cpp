#include "scene/graph/nodes/cv/PhLineCrossingsNode.hpp"

#include "core/PhObjectMeta.hpp"
#include "core/PhString.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/nodes/scene/PhGetPropertyNode.hpp"

#include <charconv>
#include <deque>

namespace {

constexpr const char *kLineType = "CountingLineComponent2d";

struct Crossing {
  long long number = 0;
  std::string event;
  std::string label;
  int id = 0;
};

// "12\tenter\tcar\t31" a line (PhCountingLineComponent2d::recentCrossings).
std::vector<Crossing> crossingsIn(const std::string &text) {
  std::vector<Crossing> out;
  for (const auto line : PhString::split(text, '\n')) {
    const auto fields = PhString::split(line, '\t', /*keepEmpty=*/true);
    if (fields.size() < 4)
      continue;
    Crossing c;
    const auto number = fields[0];
    if (std::from_chars(number.data(), number.data() + number.size(), c.number)
            .ec != std::errc())
      continue;
    c.event = std::string(fields[1]);
    c.label = std::string(fields[2]);
    const auto id = fields[3];
    std::from_chars(id.data(), id.data() + id.size(), c.id);
    out.push_back(std::move(c));
  }
  return out;
}

} // namespace

struct PhLineCrossingsNode::Impl {
  std::string line;
  // The last crossing's number passed on (or skipped as before the start);
  // unknown until the line is first read.
  long long last = 0;
  bool primed = false;
  std::deque<Crossing> waiting;
};

PhLineCrossingsNode::PhLineCrossingsNode() : _impl(std::make_unique<Impl>()) {
  setName("Line Crossings");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("event", "string");
  addOutput("label", "string");
  addOutput("id", "number");
  addOutput("forwardCount", "number");
  addOutput("backwardCount", "number");
  addOutput("error", "string");
  addExecOutput("crossed");
  addExecOutput("forward");
  addExecOutput("backward");
}

PhLineCrossingsNode::~PhLineCrossingsNode() = default;

const std::string &PhLineCrossingsNode::line() const { return _impl->line; }
void PhLineCrossingsNode::setLine(const std::string &id) {
  if (_impl->line == id)
    return;
  _impl->line = id;
  _impl->primed = false;
  _impl->waiting.clear();
  notifyPropertyChanged("line");
}

void PhLineCrossingsNode::onStart() {
  _impl->primed = false;
  _impl->waiting.clear();
  findOutput("error")->setValue(std::string());
}

void PhLineCrossingsNode::process() {
  Impl &impl = *_impl;
  const auto read = [&](const char *property) {
    return phReadSceneProperty(*this, impl.line, property, kLineType);
  };
  const auto total = read("crossings");
  if (impl.line.empty() || !total) {
    findOutput("error")->setValue(std::string(
        impl.line.empty() ? "Choose a Counting Line (or the node it is on)."
                          : "The Counting Line is not in an open scene."));
    return;
  }
  findOutput("error")->setValue(std::string());
  const long long counted = total->toInteger();
  if (!impl.primed) {
    // What was counted before is not this graph's to send.
    impl.last = counted;
    impl.primed = true;
  } else if (counted < impl.last) {
    // The line started over (its scene was played again).
    impl.last = 0;
  }
  if (counted > impl.last)
    if (const auto recent = read("recentCrossings");
        recent && recent->isString())
      for (Crossing &c : crossingsIn(recent->toString()))
        if (c.number > impl.last) {
          impl.last = c.number;
          impl.waiting.push_back(std::move(c));
        }
  impl.last = std::max(impl.last, counted);

  if (const auto forward = read("forwardCount"))
    findOutput("forwardCount")->setValue(forward->toReal());
  if (const auto backward = read("backwardCount"))
    findOutput("backwardCount")->setValue(backward->toReal());

  if (impl.waiting.empty())
    return;
  const Crossing c = std::move(impl.waiting.front());
  impl.waiting.pop_front();
  findOutput("event")->setValue(c.event);
  findOutput("label")->setValue(c.label);
  findOutput("id")->setValue(static_cast<double>(c.id));
  const auto forwardName = read("forwardName");
  const bool isForward = forwardName && forwardName->isString() &&
                         forwardName->toString() == c.event;
  trigger("crossed");
  trigger(isForward ? "forward" : "backward");
}

PH_REGISTRATION {
  PhType<PhLineCrossingsNode>("LineCrossingsNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .type_meta(PhMeta::Label, "Line Crossings")
      .property("line", &PhLineCrossingsNode::line,
                &PhLineCrossingsNode::setLine)
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description,
            "The Counting Line component of a 2D scene whose crossings to "
            "pass on, or the node it is on");
}
