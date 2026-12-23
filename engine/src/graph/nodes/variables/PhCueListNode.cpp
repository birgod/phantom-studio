#include "graph/nodes/variables/PhCueListNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphTriggerState.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhNumericValue.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhVariablesPresetResource.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace {

// The outputs it has whatever its cues are called.
const std::vector<std::string_view> kFixedOutputs = {
    "number",  "name", "upcoming", "progress", "error",
    "started", "done", "ended",    "failed"};

} // namespace

bool PhCue::operator==(const PhCue &other) const {
  return name == other.name && preset.get() == other.preset.get() &&
         duration == other.duration && easing == other.easing &&
         autoNext == other.autoNext && wait == other.wait;
}

struct PhCueListNode::Impl {
  using Clock = std::chrono::steady_clock;

  std::vector<PhCue> cues;
  bool loop = false;

  PhGraphTriggerState next;
  PhGraphTriggerState previous;
  PhGraphTriggerState go;
  PhGraphTriggerState reset;

  // The cue started last, from 1; 0 before the first.
  size_t number = 0;
  Clock::time_point begun;
  // When it will have got there, and when the next one follows it.
  std::optional<Clock::time_point> end;
  std::optional<Clock::time_point> follow;
  std::string error;

  const PhCue *current() const {
    return number > 0 && number <= cues.size() ? &cues[number - 1] : nullptr;
  }
  static Clock::duration seconds(double given) {
    return std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(std::max(0.0, given)));
  }
  double progress() const {
    if (!current())
      return 0.0;
    if (!end || *end <= begun)
      return 1.0;
    const std::chrono::duration<double> gone = Clock::now() - begun;
    const std::chrono::duration<double> whole = *end - begun;
    return std::clamp(gone / whole, 0.0, 1.0);
  }
  void rest() {
    end.reset();
    follow.reset();
  }
};

PhCueListNode::PhCueListNode() : _impl(std::make_unique<Impl>()) {
  setName("Cue List");
  // Every frame, as Go To Preset is: a pulse is taken while a cue is on its
  // way.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("next");
  addExecInput("previous");
  addExecInput("go");
  addExecInput("reset");
  addInput("cue", "any");
  addOutput("number", "number");
  addOutput("name", "string");
  addOutput("upcoming", "string");
  addOutput("progress", "number");
  addOutput("error", "string");
  addExecOutput("started");
  addExecOutput("done");
  addExecOutput("ended");
  addExecOutput("failed");
}

PhCueListNode::~PhCueListNode() = default;

std::vector<PhCue> PhCueListNode::cues() const { return _impl->cues; }
void PhCueListNode::setCues(const std::vector<PhCue> &cues) {
  if (_impl->cues == cues)
    return;
  _impl->cues = cues;
  syncPins();
  notifyPropertyChanged("cues");
}

bool PhCueListNode::loop() const { return _impl->loop; }
void PhCueListNode::setLoop(bool loop) {
  if (_impl->loop == loop)
    return;
  _impl->loop = loop;
  notifyPropertyChanged("loop");
}

// A pulse for each name there is; cues of one name share it.
void PhCueListNode::syncPins() {
  std::vector<PhGraphParameter> pins;
  for (const PhCue &cue : _impl->cues)
    if (!cue.name.empty() &&
        std::ranges::find(pins, cue.name, &PhGraphParameter::name) ==
            pins.end())
      pins.push_back({.name = cue.name, .type = "exec"});
  phSyncParameterPorts(*this, PhGraphPortDirection::Output, pins, kFixedOutputs,
                       PhAbsentPin::KeepWired);
}

void PhCueListNode::onStart() {
  PhGraphNode::onStart();
  _impl->next.reset();
  _impl->previous.reset();
  _impl->go.reset();
  _impl->reset.reset();
  _impl->number = 0;
  _impl->rest();
  _impl->error.clear();
}

void PhCueListNode::onStop() {
  _impl->rest();
  PhGraphNode::onStop();
}

bool PhCueListNode::needsGraphTick() const {
  return _impl->end || _impl->follow;
}

std::string PhCueListNode::failureMessage() const { return _impl->error; }

size_t PhCueListNode::after(size_t number) const {
  if (number < _impl->cues.size())
    return number + 1;
  return _impl->loop && !_impl->cues.empty() ? 1 : 0;
}

size_t PhCueListNode::asked() const {
  const PhVariant &value = findInput("cue")->value();
  if (!value.isValid())
    throw std::invalid_argument("no cue to go to: give its name or number");
  const std::string text = phValueText(value);
  if (value.isString())
    if (const auto found = std::ranges::find(_impl->cues, text, &PhCue::name);
        found != _impl->cues.end())
      return static_cast<size_t>(found - _impl->cues.begin()) + 1;
  double number = 0.0;
  if (const auto numbers = PhNumericValue::from(value);
      numbers && numbers->count() == 1)
    number = numbers->numbers[0];
  else if (value.isString())
    number = value.toReal();
  if (!(number >= 1.0 && number <= static_cast<double>(_impl->cues.size())) ||
      number != std::floor(number))
    throw std::invalid_argument("there is no cue " + text);
  return static_cast<size_t>(number);
}

// Throws std::invalid_argument when its preset cannot be gone to: it is then
// the current one all the same, for `next` to lead past it.
void PhCueListNode::start(size_t number) {
  _impl->number = number;
  _impl->rest();
  _impl->begun = Impl::Clock::now();
  const PhCue &cue = _impl->cues[number - 1];
  if (cue.preset)
    cue.preset->goTo(cue.duration, cue.easing);
  _impl->end = _impl->begun + Impl::seconds(cue.duration);
}

void PhCueListNode::tell() {
  const auto nameOf = [this](size_t number) {
    return number > 0 && number <= _impl->cues.size()
               ? _impl->cues[number - 1].name
               : std::string();
  };
  const auto say = [this](const char *pin, const PhVariant &value) {
    if (auto *output = findOutput(pin); !(output->value() == value))
      output->setValue(value);
  };
  say("number", PhVariant(static_cast<double>(_impl->number)));
  say("name", PhVariant(nameOf(_impl->number)));
  say("upcoming", PhVariant(nameOf(after(_impl->number))));
  say("progress", PhVariant(_impl->progress()));
  say("error", PhVariant(_impl->error));
}

void PhCueListNode::process() {
  // Every pulse is taken, also those another one goes before.
  const bool reset = _impl->reset.detect(findInput("reset")->value());
  const bool go = _impl->go.detect(findInput("go")->value());
  const bool previous = _impl->previous.detect(findInput("previous")->value());
  bool next = _impl->next.detect(findInput("next")->value());
  if (_impl->follow && Impl::Clock::now() >= *_impl->follow) {
    _impl->follow.reset();
    next = true;
  }
  // There may be fewer of them now.
  _impl->number = std::min(_impl->number, _impl->cues.size());

  size_t started = 0;
  bool failed = false;
  if (reset) {
    _impl->number = 0;
    _impl->rest();
    _impl->error.clear();
  } else if (go || previous || next) {
    try {
      const size_t wanted = go         ? asked()
                            : previous ? _impl->number - (_impl->number ? 1 : 0)
                                       : after(_impl->number);
      // Before the first and after the last there is nothing to do.
      if (wanted > 0) {
        _impl->error.clear();
        start(wanted);
        started = wanted;
      }
    } catch (const std::invalid_argument &e) {
      _impl->error = e.what();
      failed = true;
    }
  }

  bool done = false;
  bool ended = false;
  if (_impl->end && Impl::Clock::now() >= *_impl->end) {
    done = true;
    const PhCue *cue = _impl->current();
    const bool leadsOn = cue && cue->autoNext && after(_impl->number) > 0;
    if (leadsOn)
      _impl->follow = *_impl->end + Impl::seconds(cue->wait);
    ended = _impl->number == _impl->cues.size() && !_impl->loop;
    _impl->end.reset();
  }

  tell();
  if (failed)
    trigger("failed");
  if (started) {
    trigger("started");
    if (const std::string &name = _impl->cues[started - 1].name;
        !name.empty() &&
        std::ranges::find(kFixedOutputs, name) == kFixedOutputs.end())
      trigger(name);
  }
  if (done)
    trigger("done");
  if (ended)
    trigger("ended");
}

PH_REGISTRATION {
  PhType<PhCue>("Cue")
      .module("Graph")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "One step of a Cue List: the Variables Preset it goes to, in "
                "how long, and whether the next one follows on its own.")
      .property("name", &PhCue::name)
      .meta(PhMeta::Description,
            "What it is called: the node has an output of that name, fired "
            "as it starts.")
      .property("preset", &PhCue::preset)
      .meta(PhMeta::Description,
            "The Variables Preset it goes to. None for one that only fires "
            "its output.")
      .property("duration", &PhCue::duration)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long it takes to get there.")
      .property("easing", &PhCue::easing)
      .property("autoNext", &PhCue::autoNext)
      .meta(PhMeta::Description,
            "The next one starts by itself once this one is over.")
      .property("wait", &PhCue::wait)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::EditorVisibleWhen, "autoNext")
      .meta(PhMeta::Description,
            "How long after this one is over the next starts.");

  using N = PhCueListNode;
  PhType<N>("CueListNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Variables")
      .typeMeta(PhMeta::Description,
                "The cues of a show, one after another: a pulse at `next` "
                "starts the one that comes, `go` the one that `cue` says by "
                "its name or number. Each goes to a Variables Preset and fires "
                "an output of its name.")
      .property("cues", &N::cues, &N::setCues)
      .meta(PhMeta::Widget, "records")
      .meta(PhMeta::Description, "In the order they come.")
      .property("loop", &N::loop, &N::setLoop)
      .meta(PhMeta::Description, "After the last the first comes again.");
}
