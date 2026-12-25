#include "animation/PhLottieMachine.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace {

using Machine = PhLottieMachine;
using Action = Machine::Action;
using Guard = Machine::Guard;
using When = Machine::Interaction::When;
using Value = Machine::Value;

template <typename T>
std::optional<T> of(const std::map<std::string, T> &known,
                    const std::string &name) {
  const auto at = known.find(name);
  return at == known.end() ? std::nullopt : std::optional(at->second);
}

class Reader {
public:
  Reader(Machine &machine, const PhArchive &json) : _to(machine), _json(json) {}

  void read() {
    readInputs();
    readStates();
    for (const PhArchive &each : list(_json, "interactions"))
      readInteraction(each);
  }

private:
  static const std::vector<PhArchive> &list(const PhArchive &of,
                                            const std::string &key) {
    static const std::vector<PhArchive> none;
    const PhArchive &found = of[key];
    return found.isArray() ? found.elements() : none;
  }

  // Only the first: it is for a person to look into the file.
  void leaveOut(const std::string &what) {
    if (_to.leftOut.empty())
      _to.leftOut = std::format("{} of the state machine {} is left out.", what,
                                _to.name);
  }

  void readInputs() {
    for (const PhArchive &each : list(_json, "inputs")) {
      const std::string name = each.value("name", "");
      const std::string type = each.value("type", "");
      const PhArchive &first = each["value"];
      Value value;
      if (type == "Numeric")
        value = std::isfinite(first.asDouble()) ? first.asDouble() : 0.0;
      else if (type == "Boolean")
        value = first.asBool();
      else if (type == "String")
        value = first.asString();
      else if (type != "Event") {
        leaveOut("An input");
        continue;
      }
      if (_inputs.try_emplace(name, static_cast<int>(_to.inputs.size())).second)
        _to.inputs.push_back({name, std::move(value)});
    }
  }

  // The input of that name which holds what T is, a leading $ or not.
  template <typename T> int inputOf(std::string name) const {
    if (name.starts_with('$'))
      name.erase(0, 1);
    const auto at = of(_inputs, name);
    return at && std::holds_alternative<T>(_to.inputs[*at].first) ? *at : -1;
  }

  template <typename T>
  std::optional<Machine::Operand> operand(const PhArchive &from) const {
    if constexpr (std::is_same_v<T, std::string>) {
      if (!from.isString())
        return std::nullopt;
      std::string text = from.asString();
      if (const int input = text.starts_with('$') ? inputOf<T>(text) : -1;
          input >= 0)
        return Machine::Operand{{}, input};
      return Machine::Operand{std::move(text), -1};
    } else {
      if (from.isString()) {
        const int input = inputOf<T>(from.asString());
        return input < 0 ? std::nullopt
                         : std::optional(Machine::Operand{{}, input});
      }
      if constexpr (std::is_same_v<T, bool>) {
        if (from.isBool())
          return Machine::Operand{from.asBool(), -1};
      } else {
        if (from.isNumber() && std::isfinite(from.asDouble()))
          return Machine::Operand{from.asDouble(), -1};
      }
      return std::nullopt;
    }
  }

  template <typename T>
  std::optional<Action> set(Action::Kind kind, const PhArchive &from) const {
    const auto value = operand<T>(from["value"]);
    const int input = inputOf<T>(from.value("inputName", ""));
    return value && input >= 0 ? std::optional(Action{kind, input, *value})
                               : std::nullopt;
  }

  std::optional<Action> readAction(const PhArchive &from) {
    using Kind = Action::Kind;
    const std::string type = from.value("type", "");
    const std::string name = from.value("inputName", "");
    if (type == "SetNumeric")
      return set<double>(Kind::Set, from);
    if (type == "SetBoolean")
      return set<bool>(Kind::Set, from);
    if (type == "SetString")
      return set<std::string>(Kind::Set, from);
    if (type == "Increment" || type == "Decrement") {
      const Kind kind = type == "Increment" ? Kind::Add : Kind::Subtract;
      if (from.has("value"))
        return set<double>(kind, from);
      const int input = inputOf<double>(name);
      return input < 0 ? std::nullopt
                       : std::optional(Action{kind, input, {Value(1.0), -1}});
    }
    if (type == "Toggle" || type == "Fire") {
      const bool isFired = type == "Fire";
      const int input =
          isFired ? inputOf<std::monostate>(name) : inputOf<bool>(name);
      return input < 0 ? std::nullopt
                       : std::optional(Action{
                             isFired ? Kind::Fire : Kind::Toggle, input, {}});
    }
    if (type == "Reset") {
      const auto input = of(_inputs, name);
      return input ? std::optional(Action{Kind::Reset, *input, {}})
                   : std::nullopt;
    }
    if (type == "SetFrame" || type == "SetProgress") {
      const auto value = operand<double>(from["value"]);
      return value
                 ? std::optional(Action{type == "SetFrame" ? Kind::SetFrame
                                                           : Kind::SetProgress,
                                        -1, *value})
                 : std::nullopt;
    }
    if (type == "SetTheme" || type == "FireCustomEvent") {
      const auto value = operand<std::string>(from["value"]);
      return value ? std::optional(Action{type == "SetTheme" ? Kind::SetTheme
                                                             : Kind::Tell,
                                          -1, *value})
                   : std::nullopt;
    }
    return std::nullopt; // OpenUrl too: nobody asked for a browser
  }

  std::vector<Action> actions(const PhArchive &from, const std::string &key) {
    std::vector<Action> actions;
    for (const PhArchive &each : list(from, key))
      if (auto action = readAction(each))
        actions.push_back(std::move(*action));
      else
        leaveOut("The action " + each.value("type", "").substr(0, 40));
    return actions;
  }

  std::optional<Guard> readGuard(const PhArchive &from) const {
    using Is = Guard::Is;
    static const std::map<std::string, Is> kinds{
        {"Equal", Is::Equal},
        {"NotEqual", Is::NotEqual},
        {"GreaterThan", Is::Greater},
        {"GreaterThanOrEqual", Is::GreaterOrEqual},
        {"LessThan", Is::Less},
        {"LessThanOrEqual", Is::LessOrEqual}};
    const std::string type = from.value("type", "");
    const std::string name = from.value("inputName", "");
    Guard guard;
    if (type == "Event") {
      guard.input = inputOf<std::monostate>(name);
      return guard.input < 0 ? std::nullopt : std::optional(guard);
    }
    const auto is = of(kinds, from.value("conditionType", ""));
    const PhArchive &with = from["compareTo"];
    std::optional<Machine::Operand> to;
    if (type == "Numeric") {
      guard.input = inputOf<double>(name);
      to = operand<double>(with);
    } else if (is == Is::Equal || is == Is::NotEqual) {
      if (type == "Boolean") {
        guard.input = inputOf<bool>(name);
        to = operand<bool>(with);
      } else if (type == "String") {
        guard.input = inputOf<std::string>(name);
        to = operand<std::string>(with);
      }
    }
    if (!is || !to || guard.input < 0)
      return std::nullopt;
    guard.is = *is;
    guard.to = std::move(*to);
    return guard;
  }

  // Nothing if it can never be gone.
  std::optional<Machine::Transition> readTransition(const PhArchive &from) {
    const auto to = of(_states, from.value("toState", ""));
    if (!to || _to.states[*to].isGlobal)
      return std::nullopt;
    Machine::Transition transition;
    transition.to = *to;
    for (const PhArchive &each : list(from, "guards")) {
      auto guard = readGuard(each);
      if (!guard)
        return std::nullopt;
      transition.guards.push_back(std::move(*guard));
    }
    if (from.value("type", "") != "Tweened")
      return transition;
    constexpr double kLongest = 3600.0;
    const double seconds = from["duration"].asDouble();
    if (std::isfinite(seconds))
      transition.seconds = std::clamp(seconds, 0.0, kLongest);
    const auto &easing = list(from, "easing");
    const auto part = [&](size_t i) {
      const auto value = static_cast<float>(easing[i].asDouble());
      return std::isfinite(value) ? std::clamp(value, -10.0f, 10.0f) : 0.0f;
    };
    if (easing.size() == 4) {
      transition.leave = {part(0), part(1)};
      transition.arrive = {part(2), part(3)};
    }
    return transition;
  }

  void readStates() {
    // Their names first: a transition leads to one that may come later.
    std::vector<const PhArchive *> read;
    for (const PhArchive &each : list(_json, "states")) {
      const std::string type = each.value("type", "");
      const std::string name = each.value("name", "");
      const bool isGlobal = type == "GlobalState";
      if ((!isGlobal && type != "PlaybackState") ||
          (isGlobal && _to.global >= 0) ||
          !_states.try_emplace(name, static_cast<int>(_to.states.size()))
               .second) {
        leaveOut("A state");
        continue;
      }
      if (isGlobal)
        _to.global = static_cast<int>(_to.states.size());
      read.push_back(&each);
      _to.states.push_back({});
      _to.states.back().name = name;
      _to.states.back().isGlobal = isGlobal;
    }
    _to.first = of(_states, _json.value("initial", "")).value_or(-1);
    for (size_t i = 0; i < read.size(); ++i)
      readState(*read[i], _to.states[i]);
  }

  void readState(const PhArchive &from, Machine::State &state) {
    state.clip = from.value("animation", "");
    state.marker = from.value("segment", "");
    state.isPlaying = from.value("autoplay", false);
    state.isLooping = from.value("loop", false);
    state.rounds = static_cast<int>(
        std::clamp<int64_t>(from["loopCount"].asInt(), 0, 1 << 30));
    const std::string mode = from.value("mode", "");
    state.isBackwards = mode.starts_with("Reverse");
    state.isBouncing = mode.ends_with("Bounce");
    if (const double speed = from["speed"].asDouble(1.0);
        std::isfinite(speed) && speed > 0.0)
      state.speed = std::min(speed, 1000.0);
    const auto rgba = static_cast<uint32_t>(from["backgroundColor"].asInt());
    const auto part = [&](int shift) { return (rgba >> shift & 255) / 255.0f; };
    state.background = {part(24), part(16), part(8), part(0)};
    state.isFinal = from.value("final", false);
    state.onEnter = actions(from, "entryActions");
    state.onLeave = actions(from, "exitActions");
    for (const PhArchive &each : list(from, "transitions"))
      if (auto transition = readTransition(each))
        state.transitions.push_back(std::move(*transition));
      else
        leaveOut("A transition of the state " + state.name.substr(0, 40));
  }

  void readInteraction(const PhArchive &from) {
    static const std::map<std::string, When> kinds{
        {"PointerDown", When::Press}, {"PointerUp", When::Release},
        {"Click", When::Click},       {"PointerEnter", When::Enter},
        {"PointerMove", When::Move},  {"PointerExit", When::Leave},
        {"OnComplete", When::End},    {"OnLoopComplete", When::Round},
    };
    const auto when = of(kinds, from.value("type", ""));
    Machine::Interaction interaction;
    const bool isOfState = when == When::End || when == When::Round;
    if (isOfState)
      interaction.state = of(_states, from.value("stateName", "")).value_or(-1);
    if (!when || (isOfState && interaction.state < 0)) {
      leaveOut("An interaction");
      return;
    }
    interaction.when = *when;
    if (!isOfState) {
      _to.takesPointer = true;
      _to.takesHover |=
          when == When::Enter || when == When::Move || when == When::Leave;
      interaction.layer = from.value("layerName", "");
      if (!interaction.layer.empty() &&
          _layers.insert(interaction.layer).second)
        _to.layers.push_back(interaction.layer);
    }
    interaction.actions = actions(from, "actions");
    _to.interactions.push_back(std::move(interaction));
  }

  Machine &_to;
  const PhArchive &_json;
  std::map<std::string, int> _inputs, _states;
  std::set<std::string> _layers;
};

template <typename T>
int indexOf(const std::vector<T> &list, const std::string &named) {
  const auto at = std::ranges::find(list, named, &T::name);
  return at == list.end() ? -1 : static_cast<int>(at - list.begin());
}

} // namespace

int PhLottieMachine::input(const std::string &named) const {
  return indexOf(inputs, named);
}
int PhLottieMachine::state(const std::string &named) const {
  return indexOf(states, named);
}

std::shared_ptr<const PhLottieMachine>
PhLottieMachine::read(const std::string &id, const std::string &name,
                      const PhArchive &json) {
  auto machine = std::make_shared<PhLottieMachine>();
  machine->id = id;
  machine->name = name.empty() ? id : name;
  if (json.isObject())
    Reader(*machine, json).read();
  return machine->first < 0 ? nullptr : machine;
}
