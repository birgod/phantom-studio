#include "animation/PhLottieMachineRun.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace {
// Of guards looked at and actions done for one thing that happened: far more
// than anyone waits for. Another state counts as many.
constexpr size_t kMostSteps = 100'000;
constexpr size_t kOfAState = 1000;
} // namespace

PhLottieMachineRun::Stage::~Stage() = default;

PhLottieMachineRun::PhLottieMachineRun(
    const Machine &machine, Stage &stage,
    const std::map<std::string, Value> &inputs)
    : _machine(machine), _stage(stage), _state(machine.first) {
  _inputs.reserve(machine.inputs.size());
  for (const Machine::Input &each : machine.inputs) {
    const auto given = inputs.find(each.name);
    const bool isGiven = !each.isEvent() && given != inputs.end() &&
                         given->second.index() == each.first.index();
    _inputs.push_back(isGiven ? given->second : each.first);
  }
  enter(machine.first, true);
  settle();
}

bool PhLottieMachineRun::spend(size_t steps) {
  _spent += steps;
  if (_spent > kMostSteps && _problem.empty())
    _problem = "The state machine " + _machine.name +
               " goes round without an end, and was stopped.";
  return _problem.empty();
}

PhLottieMachineRun::Value
PhLottieMachineRun::input(const std::string &name) const {
  const int at = _machine.input(name);
  return at < 0 ? Value() : _inputs[static_cast<size_t>(at)];
}

bool PhLottieMachineRun::setInput(const std::string &name, const Value &value) {
  const int at = _machine.input(name);
  if (at < 0 || value.index() == 0 ||
      _machine.inputs[static_cast<size_t>(at)].first.index() != value.index())
    return false;
  begin();
  _inputs[static_cast<size_t>(at)] = value;
  settle();
  return true;
}

bool PhLottieMachineRun::fire(const std::string &event) {
  const int at = _machine.input(event);
  if (at < 0 || !_machine.inputs[static_cast<size_t>(at)].isEvent())
    return false;
  begin();
  _fired = at;
  settle();
  return true;
}

// ── From state to state ─────────────────────────────────────────────────────

const PhLottieMachineRun::Value &
PhLottieMachineRun::valueOf(const Machine::Operand &operand) const {
  return operand.input < 0 ? operand.value
                           : _inputs[static_cast<size_t>(operand.input)];
}

bool PhLottieMachineRun::holds(const Machine::Guard &guard) const {
  using Is = Machine::Guard::Is;
  if (guard.is == Is::Fired)
    return _fired == guard.input;
  const Value &a = _inputs[static_cast<size_t>(guard.input)];
  const Value &b = valueOf(guard.to);
  if (guard.is == Is::Equal || guard.is == Is::NotEqual)
    return (a == b) == (guard.is == Is::Equal);
  const double *left = std::get_if<double>(&a),
               *right = std::get_if<double>(&b);
  if (!left || !right)
    return false;
  switch (guard.is) {
  case Is::Greater:
    return *left > *right;
  case Is::GreaterOrEqual:
    return *left >= *right;
  case Is::Less:
    return *left < *right;
  default:
    return *left <= *right;
  }
}

const PhLottieMachineRun::Machine::Transition *
PhLottieMachineRun::wayFrom(int state) {
  using Transition = Machine::Transition;
  const Transition *otherwise = nullptr;
  for (const Transition &each :
       _machine.states[static_cast<size_t>(state)].transitions) {
    if (!spend(1 + each.guards.size()))
      return nullptr;
    // To where it is already it only goes for an event: what an input is at, it
    // still is there.
    if (each.to == _state &&
        (state == _machine.global ||
         std::ranges::none_of(each.guards, [](const Machine::Guard &guard) {
           return guard.is == Machine::Guard::Is::Fired;
         })))
      continue;
    if (each.guards.empty())
      otherwise = otherwise ? otherwise : &each;
    else if (std::ranges::all_of(each.guards, [&](const Machine::Guard &guard) {
               return holds(guard);
             }))
      return &each;
  }
  return otherwise;
}

void PhLottieMachineRun::settle() {
  // On its way it looks at nothing. What happens meanwhile is seen after it.
  while (!isBlending() && _problem.empty() && !state().isFinal) {
    const Machine::Transition *by =
        _machine.global >= 0 ? wayFrom(_machine.global) : nullptr;
    if (!by && _state != _machine.global)
      by = wayFrom(_state);
    if (!by) {
      _fired = -1;
      return;
    }
    go(*by);
  }
}

void PhLottieMachineRun::go(const Machine::Transition &by) {
  if (!spend(kOfAState))
    return;
  _fired = -1; // what is fired from here on is for the state to come
  act(state().onLeave);
  if (by.seconds > 0.0 &&
      _stage.blend(_machine.states[static_cast<size_t>(by.to)], by))
    _next = by.to;
  else
    enter(by.to, false);
}

void PhLottieMachineRun::enter(int state, bool fromStart) {
  _state = state;
  const Machine::State &entered = this->state();
  if (!entered.isGlobal)
    _stage.show(entered, fromStart);
  act(entered.onEnter);
}

void PhLottieMachineRun::blended() {
  if (!isBlending())
    return;
  begin();
  enter(std::exchange(_next, -1), true);
  settle();
}

// ── What it does ────────────────────────────────────────────────────────────

void PhLottieMachineRun::act(const std::vector<Machine::Action> &actions) {
  for (const Machine::Action &each : actions)
    act(each);
}

void PhLottieMachineRun::act(const Machine::Action &action) {
  using Kind = Machine::Action::Kind;
  if (!spend())
    return;
  const Value value = valueOf(action.value);
  const auto at = static_cast<size_t>(std::max(action.input, 0));
  const auto add = [&](double sign) {
    const double sum =
        std::get<double>(_inputs[at]) + sign * std::get<double>(value);
    if (std::isfinite(sum))
      _inputs[at] = sum;
  };
  switch (action.kind) {
  case Kind::Set:
    _inputs[at] = value;
    break;
  case Kind::Add:
    add(1.0);
    break;
  case Kind::Subtract:
    add(-1.0);
    break;
  case Kind::Toggle:
    _inputs[at] = !std::get<bool>(_inputs[at]);
    break;
  case Kind::Reset:
    _inputs[at] = _machine.inputs[at].first;
    break;
  case Kind::Fire:
    _fired = action.input;
    break;
  case Kind::SetTheme:
    _stage.setTheme(std::get<std::string>(value));
    break;
  case Kind::SetFrame:
    _stage.setFrame(std::get<double>(value));
    break;
  case Kind::SetProgress:
    _stage.setProgress(std::get<double>(value));
    break;
  case Kind::Tell:
    _stage.tell(std::get<std::string>(value));
    break;
  }
}

// ── What happens ────────────────────────────────────────────────────────────

void PhLottieMachineRun::played(int rounds, bool isOver) {
  begin();
  // Only that of the state it happened in.
  const int in = _state;
  const auto happened = [&](When when) {
    for (const Machine::Interaction &each : _machine.interactions)
      if (each.when == when && each.state == in)
        for (const Machine::Action &action : each.actions) {
          act(action);
          settle();
        }
  };
  for (int i = 0; i < rounds && _state == in && !isBlending(); ++i)
    happened(When::Round);
  if (isOver && _state == in && !isBlending())
    happened(When::End);
}

// Those for what is in `under`, and not those for what is in `except` too.
void PhLottieMachineRun::interact(When when, const Layers *under,
                                  const Layers *except) {
  if (!under)
    return;
  for (const Machine::Interaction &each : _machine.interactions) {
    const auto isIn = [&](const Layers *layers) {
      return layers && (each.layer.empty() || layers->contains(each.layer));
    };
    if (each.when != when || !isIn(under) || isIn(except))
      continue;
    for (const Machine::Action &action : each.actions) {
      act(action);
      settle();
    }
  }
}

void PhLottieMachineRun::cross(Pointer &pointer, const Layers *under) {
  const std::optional<Layers> before = std::exchange(
      pointer.under, under ? std::optional(*under) : std::optional<Layers>());
  interact(When::Leave, before ? &*before : nullptr, under);
  interact(When::Enter, under, before ? &*before : nullptr);
}

void PhLottieMachineRun::move(int pointer, const Layers *under) {
  begin();
  Pointer &one = _pointers[pointer];
  one.isHovering |= !one.pressed;
  cross(one, under);
  interact(When::Move, under);
}

void PhLottieMachineRun::press(int pointer, const Layers *under) {
  begin();
  Pointer &one = _pointers[pointer];
  // A finger was nowhere before.
  cross(one, under);
  one.pressed = one.under;
  interact(When::Press, under);
}

void PhLottieMachineRun::release(int pointer, const Layers *under) {
  const auto at = _pointers.find(pointer);
  if (at == _pointers.end() || !at->second.pressed)
    return;
  begin();
  Pointer &one = at->second;
  cross(one, under);
  interact(When::Release, under);
  if (under) {
    // On both it was, and is: one it slid onto is not clicked.
    Layers both;
    std::ranges::set_intersection(*std::exchange(one.pressed, std::nullopt),
                                  *under, std::inserter(both, both.end()));
    interact(When::Click, &both);
  }
  one.pressed.reset();
  if (!one.isHovering)
    leave(pointer);
}

void PhLottieMachineRun::leave(int pointer) {
  const auto at = _pointers.find(pointer);
  if (at == _pointers.end())
    return;
  begin();
  cross(at->second, nullptr);
  _pointers.erase(at);
}
