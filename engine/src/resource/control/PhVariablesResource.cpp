#include "resource/control/PhVariablesResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhNumericValue.hpp"
#include "graph/run/PhGraphDefinition.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {

using Clock = std::chrono::steady_clock;
using Members = std::map<std::string, PhVariant>;

// Of all there are. A scene's thread looks one up while the main thread closes
// a project.
struct Registry {
  std::mutex mutex;
  std::vector<PhVariablesResource *> all;
  std::atomic<int> playing{0};
  std::atomic<uint64_t> changes{1};
};
Registry &registry() {
  // Never freed: an asset may outlive every static there is.
  static auto *instance = new Registry;
  return *instance;
}

// A timeline sets what it moves in every frame. One that has not for so long
// stands, or is done.
constexpr auto kAnimates = std::chrono::milliseconds(300);
// Two machines know the start of the same fade this well.
constexpr auto kSameMoment = std::chrono::milliseconds(3);

// How many numbers a value of this type is; 0 for one that is none.
size_t numbersIn(const std::string &type) {
  return type == "color"    ? 4
         : type == "vec3"   ? 3
         : type == "vec2"   ? 2
         : type == "number" ? 1
                            : 0;
}

// `value` as the variable has it; nothing when it cannot be that.
std::optional<PhVariant> taken(const PhGraphParameter &variable,
                               const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return std::nullopt;
  if (const size_t count = numbersIn(variable.type)) {
    auto numbers = PhNumericValue::from(value);
    if (!numbers || !numbers->isFinite() ||
        numbers->kind == PhNumericValue::Kind::Rotation)
      return std::nullopt;
    const bool opaque = variable.type == "color" && numbers->count() == 3;
    if (opaque)
      numbers->numbers.push_back(1.0);
    else if (numbers->count() != count)
      return std::nullopt;
    if (variable.min && variable.max)
      for (double &number : numbers->all())
        number = std::clamp(number, *variable.min, *variable.max);
    if (count == 1)
      return PhVariant(numbers->numbers[0]);
    numbers->kind = variable.type == "color" ? PhNumericValue::Kind::Color
                                             : PhNumericValue::Kind::Vector;
    return numbers->toVariant();
  }
  if (variable.type == "bool") {
    if (value.isString() &&
        (value.toString() == "true" || value.toString() == "false"))
      return PhVariant(value.toString() == "true");
    const auto number = PhNumericValue::from(value);
    if (!number || number->count() != 1)
      return std::nullopt;
    return PhVariant(number->numbers[0] != 0.0);
  }
  if (variable.type == "any" || variable.type == "json")
    return value;
  // A text, or the id of an asset or a node.
  if (value.isObjectRef() && !phIsStructured(value))
    return std::nullopt;
  return PhVariant(phValueText(value));
}

// Whether setting one from this to that is no change. What cannot be told is.
bool isSame(const PhVariant &a, const PhVariant &b) {
  const auto x = PhNumericValue::from(a);
  const auto y = PhNumericValue::from(b);
  if (x && y)
    return x->isLike(*y) && std::ranges::equal(x->all(), y->all());
  return a.isString() && b.isString() && a.toString() == b.toString();
}

// The value as a file and the panel have it.
PhVariant plain(const std::string &type, const PhVariant &value) {
  if (numbersIn(type) < 2)
    return value;
  const auto numbers = PhNumericValue::from(value);
  if (!numbers)
    return {};
  auto list = std::make_shared<std::vector<PhVariant>>();
  for (const double number : numbers->all())
    list->emplace_back(number);
  return PhVariant(std::move(list));
}

// What one starts with that nobody gave anything.
PhVariant blank(const PhGraphParameter &variable) {
  switch (numbersIn(variable.type)) {
  case 1:
    return *taken(variable, PhVariant(0.0));
  case 2:
  case 3: {
    PhNumericValue zero;
    zero.kind = PhNumericValue::Kind::Vector;
    zero.numbers.assign(numbersIn(variable.type), 0.0);
    return *taken(variable, zero.toVariant());
  }
  case 4: {
    PhNumericValue black;
    black.kind = PhNumericValue::Kind::Color;
    black.numbers = {0.0, 0.0, 0.0, 1.0};
    return *taken(variable, black.toVariant());
  }
  default:
    break;
  }
  if (variable.type == "bool")
    return PhVariant(false);
  if (variable.type == "any" || variable.type == "json")
    return {};
  return PhVariant(std::string());
}

} // namespace

struct PhVariablesResource::Impl {
  // What one was set to in this run.
  struct Set {
    PhVariant value;
    // On its way there from `before`, for as long as it takes; one that
    // switches is that until it has.
    PhVariant before;
    bool switches = false;
    Clock::time_point start;
    double seconds = 0.0;
    PhTweenEasing easing = PhTweenEasing::Linear;
    bool isAnimated = false;

    // Whether it says what `other` does, at every moment.
    bool isLike(const Set &other) const {
      if (seconds != other.seconds ||
          phValueJson(value) != phValueJson(other.value))
        return false;
      return seconds <= 0.0 ||
             (std::chrono::abs(start - other.start) <= kSameMoment &&
              easing == other.easing && switches == other.switches &&
              phValueJson(before) == phValueJson(other.before));
    }
    double progress(Clock::time_point now) const {
      return seconds > 0.0
                 ? std::chrono::duration<double>(now - start).count() / seconds
                 : 1.0;
    }
    PhVariant at(Clock::time_point now) const {
      const double t = progress(now);
      if (t >= 1.0)
        return value;
      if (switches)
        return before;
      const auto from = PhNumericValue::from(before);
      const auto to = PhNumericValue::from(value);
      if (!to || !from || !to->isLike(*from))
        return value;
      PhNumericValue between = *to;
      for (size_t i = 0; i < between.count(); ++i)
        between.numbers[i] =
            PhTween::evaluate(from->numbers[i], to->numbers[i], t, easing);
      return between.toVariant();
    }
  };

  mutable std::mutex mutex;
  std::vector<std::string> lines;
  std::vector<PhGraphParameter> variables;
  Members starts;
  bool resetWhenStopped = true;
  std::vector<std::string> switchAtStart;
  std::vector<std::string> switchAtEnd;

  std::map<std::string, Set> set;
  // How often each was set, on top of how often all of them changed.
  std::map<std::string, uint64_t> changes;
  uint64_t allChanges = 1;

  bool isShared = true;
  bool isFollowing = false;
  std::set<std::string> animated; // by the leader's timelines

  // --- The caller holds the mutex. ------------------------------------------

  const PhGraphParameter *find(const std::string &name) const {
    const auto it = std::ranges::find(variables, name, &PhGraphParameter::name);
    return it == variables.end() ? nullptr : &*it;
  }

  PhVariant startOf(const PhGraphParameter &variable) const {
    if (const auto it = starts.find(variable.name); it != starts.end())
      if (auto value = taken(variable, it->second))
        return std::move(*value);
    return taken(variable, variable.fallback).value_or(blank(variable));
  }

  PhVariant valueOf(const PhGraphParameter &variable,
                    Clock::time_point now) const {
    // Its line may have been changed to something else since it was set.
    if (const auto it = set.find(variable.name); it != set.end())
      if (auto value = taken(variable, it->second.at(now)))
        return std::move(*value);
    return startOf(variable);
  }

  bool switchesAtEnd(const std::string &name) const {
    return std::ranges::find(switchAtEnd, name) != switchAtEnd.end();
  }
  bool mixes(const PhGraphParameter &variable) const {
    return numbersIn(variable.type) > 0 && !switchesAtEnd(variable.name) &&
           std::ranges::find(switchAtStart, variable.name) ==
               switchAtStart.end();
  }

  void changedOne(const std::string &name) {
    ++changes[name];
    ++registry().changes;
  }
  void changedAll() {
    ++allChanges;
    ++registry().changes;
  }

  void put(const std::string &name, const PhVariant &value, double seconds,
           PhTweenEasing easing, Clock::time_point now, bool animates = false) {
    const PhGraphParameter *variable = find(name);
    if (!variable)
      throw std::invalid_argument("there is no variable " + name);
    const bool isOurs = !isFollowing || (animates && animated.contains(name));
    if (!value.isValid()) {
      if (!isOurs)
        return;
      set.erase(name);
      changedOne(name);
      return;
    }
    auto wanted = taken(*variable, value);
    if (!wanted)
      throw std::invalid_argument(name + " is a " + variable->type +
                                  ", and cannot be " + phValueText(value));
    if (!isOurs)
      return;
    const auto earlier = set.find(name);
    const bool moving =
        earlier != set.end() && earlier->second.progress(now) < 1.0;
    PhVariant before = valueOf(*variable, now);
    const bool same = !moving && isSame(before, *wanted);
    Set made{.value = std::move(*wanted),
             .start = now,
             .easing = easing,
             .isAnimated = animates};
    const bool switches = switchesAtEnd(name);
    if (seconds > 0.0 && (switches || mixes(*variable))) {
      made.before = std::move(before);
      made.switches = switches;
      made.seconds = seconds;
    }
    set[name] = std::move(made);
    // Whoever follows it need not look at what is as it was: a text is not
    // sent again for each step of a mix it is part of.
    if (!same)
      changedOne(name);
  }
};

PhVariablesResource::PhVariablesResource() : _impl(std::make_unique<Impl>()) {
  std::lock_guard lock(registry().mutex);
  registry().all.push_back(this);
}

PhVariablesResource::~PhVariablesResource() {
  std::lock_guard lock(registry().mutex);
  std::erase(registry().all, this);
}

std::vector<std::string> PhVariablesResource::variables() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lines;
}

void PhVariablesResource::setVariables(const std::vector<std::string> &lines) {
  auto variables = phGraphParameters(lines);
  // A pulse is no value.
  std::erase_if(variables, [](const auto &each) { return each.isExec(); });
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->lines == lines)
      return;
    _impl->lines = lines;
    _impl->variables = std::move(variables);
    _impl->changedAll();
  }
  notifyPropertyChanged("variables");
}

PhVariant PhVariablesResource::values() const {
  std::lock_guard lock(_impl->mutex);
  return PhVariant(std::make_shared<Members>(_impl->starts));
}

void PhVariablesResource::setValues(const PhVariant &values) {
  const auto given = values.getAs<Members>();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->starts = given ? *given : Members();
    _impl->changedAll();
  }
  notifyPropertyChanged("values");
}

bool PhVariablesResource::resetWhenStopped() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->resetWhenStopped;
}

void PhVariablesResource::setResetWhenStopped(bool reset) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->resetWhenStopped == reset)
      return;
    _impl->resetWhenStopped = reset;
  }
  notifyPropertyChanged("resetWhenStopped");
}

bool PhVariablesResource::sharedInShow() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->isShared;
}

void PhVariablesResource::setSharedInShow(bool shared) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->isShared == shared)
      return;
    _impl->isShared = shared;
  }
  // Whoever shares them looks again.
  ++registry().changes;
  notifyPropertyChanged("sharedInShow");
}

std::vector<std::string> PhVariablesResource::switchAtStart() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->switchAtStart;
}
void PhVariablesResource::setSwitchAtStart(
    const std::vector<std::string> &names) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->switchAtStart = names;
  }
  notifyPropertyChanged("switchAtStart");
}

std::vector<std::string> PhVariablesResource::switchAtEnd() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->switchAtEnd;
}
void PhVariablesResource::setSwitchAtEnd(
    const std::vector<std::string> &names) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->switchAtEnd = names;
  }
  notifyPropertyChanged("switchAtEnd");
}

PhVariant PhVariablesResource::parameters() const {
  std::vector<PhGraphParameter> described;
  {
    std::lock_guard lock(_impl->mutex);
    described = _impl->variables;
  }
  for (PhGraphParameter &each : described)
    each.fallback =
        plain(each.type, taken(each, each.fallback).value_or(blank(each)));
  return phDescribeParameters(described);
}

std::string PhVariablesResource::variableOptions() const {
  std::lock_guard lock(_impl->mutex);
  std::string options;
  for (const PhGraphParameter &each : _impl->variables)
    options += each.name + "\n";
  return options;
}

std::vector<std::string> PhVariablesResource::names() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<std::string> names;
  for (const PhGraphParameter &each : _impl->variables)
    names.push_back(each.name);
  return names;
}

bool PhVariablesResource::has(const std::string &name) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->find(name) != nullptr;
}

std::string PhVariablesResource::typeOf(const std::string &name) const {
  std::lock_guard lock(_impl->mutex);
  const PhGraphParameter *variable = _impl->find(name);
  return variable ? variable->type : std::string();
}

bool PhVariablesResource::mixes(const std::string &name) const {
  std::lock_guard lock(_impl->mutex);
  const PhGraphParameter *variable = _impl->find(name);
  return variable && _impl->mixes(*variable);
}

PhVariant PhVariablesResource::accepted(const std::string &name,
                                        const PhVariant &value) const {
  std::lock_guard lock(_impl->mutex);
  const PhGraphParameter *variable = _impl->find(name);
  return variable ? taken(*variable, value).value_or(PhVariant()) : PhVariant();
}

PhVariant PhVariablesResource::startValue(const std::string &name) const {
  std::lock_guard lock(_impl->mutex);
  const PhGraphParameter *variable = _impl->find(name);
  return variable ? _impl->startOf(*variable) : PhVariant();
}

PhVariant PhVariablesResource::startValues() const {
  auto all = std::make_shared<Members>();
  std::lock_guard lock(_impl->mutex);
  for (const PhGraphParameter &each : _impl->variables)
    (*all)[each.name] = plain(each.type, _impl->startOf(each));
  return PhVariant(std::move(all));
}

PhVariant PhVariablesResource::value(const std::string &name) const {
  std::lock_guard lock(_impl->mutex);
  const PhGraphParameter *variable = _impl->find(name);
  return variable ? _impl->valueOf(*variable, Clock::now()) : PhVariant();
}

void PhVariablesResource::setValue(const std::string &name,
                                   const PhVariant &value) {
  fadeTo(name, value, 0.0, PhTweenEasing::Linear);
}

void PhVariablesResource::fadeTo(const std::string &name,
                                 const PhVariant &value, double seconds,
                                 PhTweenEasing easing) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->put(name, value, seconds, easing, Clock::now());
  }
  notifyPropertyChanged("current");
}

void PhVariablesResource::animate(const std::string &name,
                                  const PhVariant &value) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->put(name, value, 0.0, PhTweenEasing::Linear, Clock::now(), true);
  }
  notifyPropertyChanged("current");
}

void PhVariablesResource::fadeAll(const PhVariant &values, double seconds,
                                  PhTweenEasing easing) {
  const auto given = values.getAs<Members>();
  if (!given)
    return;
  {
    std::lock_guard lock(_impl->mutex);
    const auto now = Clock::now();
    for (const auto &[name, value] : *given)
      _impl->put(name, value, seconds, easing, now);
  }
  notifyPropertyChanged("current");
}

bool PhVariablesResource::isFading(const std::string &name) const {
  std::lock_guard lock(_impl->mutex);
  const auto now = Clock::now();
  return std::ranges::any_of(_impl->set, [&](const auto &each) {
    return (name.empty() || each.first == name) &&
           each.second.progress(now) < 1.0;
  });
}

void PhVariablesResource::reset() {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->set.empty() || _impl->isFollowing)
      return;
    _impl->set.clear();
    _impl->changedAll();
  }
  notifyPropertyChanged("current");
}

PhVariant PhVariablesResource::current() const {
  auto all = std::make_shared<Members>();
  std::lock_guard lock(_impl->mutex);
  const auto now = Clock::now();
  for (const PhGraphParameter &each : _impl->variables)
    (*all)[each.name] = plain(each.type, _impl->valueOf(each, now));
  return PhVariant(std::move(all));
}

void PhVariablesResource::setCurrent(const PhVariant &values) {
  fadeAll(values, 0.0, PhTweenEasing::Linear);
}

bool PhVariablesResource::isLive() const {
  std::lock_guard lock(_impl->mutex);
  return registry().playing > 0 || !_impl->set.empty();
}

std::vector<PhVariablesResource::Setting>
PhVariablesResource::settings() const {
  std::vector<Setting> settings;
  std::lock_guard lock(_impl->mutex);
  for (const PhGraphParameter &variable : _impl->variables) {
    const auto found = _impl->set.find(variable.name);
    if (found == _impl->set.end())
      continue;
    const Impl::Set &set = found->second;
    const auto value = taken(variable, set.value);
    if (!value)
      continue;
    Setting &made = settings.emplace_back();
    made.name = variable.name;
    made.value = plain(variable.type, *value);
    made.isAnimated = set.isAnimated;
    if (set.seconds <= 0.0)
      continue;
    made.seconds = set.seconds;
    made.startNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                       set.start.time_since_epoch())
                       .count();
    made.easing = set.easing;
    made.switches = set.switches;
    made.before =
        plain(variable.type, taken(variable, set.before).value_or(PhVariant()));
  }
  return settings;
}

void PhVariablesResource::follow(const std::vector<Setting> &settings) {
  bool isChanged = false;
  {
    std::lock_guard lock(_impl->mutex);
    const auto now = Clock::now();
    _impl->isFollowing = true;
    _impl->animated.clear();
    std::map<std::string_view, const PhGraphParameter *> declared;
    for (const PhGraphParameter &variable : _impl->variables)
      declared.emplace(variable.name, &variable);
    std::map<std::string, Impl::Set> next;
    std::vector<std::string> changed;
    for (const Setting &setting : settings) {
      // Another version of the project may not have it, or as something else.
      const auto known = declared.find(setting.name);
      const PhGraphParameter *variable =
          known == declared.end() ? nullptr : known->second;
      auto value = variable ? taken(*variable, setting.value)
                            : std::optional<PhVariant>();
      if (!value)
        continue;
      const auto mine = _impl->set.find(setting.name);
      const bool isSet = mine != _impl->set.end();
      if (setting.isAnimated) {
        _impl->animated.insert(setting.name);
        if (isSet && mine->second.isAnimated &&
            now - mine->second.start < kAnimates) {
          next[setting.name] = mine->second;
          continue;
        }
      }
      Impl::Set made{.value = std::move(*value), .start = now};
      if (setting.seconds > 0.0)
        if (auto before = taken(*variable, setting.before)) {
          made.before = std::move(*before);
          made.switches = setting.switches;
          made.start =
              Clock::time_point(std::chrono::duration_cast<Clock::duration>(
                  std::chrono::nanoseconds(setting.startNs)));
          made.seconds = setting.seconds;
          made.easing = setting.easing;
        }
      if (isSet && mine->second.isLike(made)) {
        next[setting.name] = mine->second;
        continue;
      }
      if (made.progress(now) < 1.0 ||
          !isSame(_impl->valueOf(*variable, now), made.value))
        changed.push_back(setting.name);
      next[setting.name] = std::move(made);
    }
    for (const auto &[name, set] : _impl->set)
      if (!next.contains(name))
        changed.push_back(name);
    _impl->set = std::move(next);
    for (const std::string &name : changed)
      _impl->changedOne(name);
    isChanged = !changed.empty();
  }
  if (isChanged)
    notifyPropertyChanged("current");
}

void PhVariablesResource::letGo() {
  {
    std::lock_guard lock(_impl->mutex);
    if (!std::exchange(_impl->isFollowing, false))
      return;
    _impl->animated.clear();
  }
  // The end of the last scene would have done it.
  if (registry().playing == 0 && resetWhenStopped())
    reset();
}

bool PhVariablesResource::isFollowing() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->isFollowing;
}

uint64_t PhVariablesResource::changesOf(const std::string &name) const {
  std::lock_guard lock(_impl->mutex);
  const auto it = _impl->changes.find(name);
  return _impl->allChanges + (it == _impl->changes.end() ? 0 : it->second);
}

uint64_t PhVariablesResource::changes() { return registry().changes; }

std::vector<std::shared_ptr<PhVariablesResource>> PhVariablesResource::all() {
  std::vector<std::shared_ptr<PhVariablesResource>> found;
  std::lock_guard lock(registry().mutex);
  // One on its way out has nobody left to share it with.
  for (PhVariablesResource *each : registry().all)
    if (auto shared = each->weak_from_this().lock())
      found.push_back(std::move(shared));
  return found;
}

std::shared_ptr<PhVariablesResource>
PhVariablesResource::find(const std::string &id) {
  for (auto &each : all())
    if (each->id() == id)
      return std::move(each);
  return nullptr;
}

void PhVariablesResource::sceneStarted() {
  if (registry().playing++ == 0)
    for (const auto &each : all())
      each->notifyPropertyChanged("live");
}

void PhVariablesResource::sceneStopped() {
  if (--registry().playing > 0)
    return;
  for (const auto &each : all()) {
    if (each->resetWhenStopped())
      each->reset();
    each->notifyPropertyChanged("live");
  }
}

PH_REGISTRATION {
  using R = PhVariablesResource;
  PhType<R>("VariablesResource")
      .module("Resource")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Control")
      .typeMeta(PhMeta::AssetIcon, "adjustments")
      .typeMeta(PhMeta::Label, "Variables")
      .typeMeta(PhMeta::Description,
                "Values all scenes share: a graph reads and sets them with "
                "Get Variable and Set Variable, and an expression reads one "
                "as @Show.brightness, by the asset's name. What they are set "
                "to while scenes play is not saved.")
      .property("variables", &R::variables, &R::setVariables)
      .meta(PhMeta::Description,
            "One a line, as in \"brightness (number 0..1) = 0.5: of "
            "everything\". The type is number, bool, text, color, vec2, vec3, "
            "asset, node or json; the range, the start and the description "
            "may be left out.")
      .property("values", &R::values, &R::setValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::EditorVisibleWhen, "live")
      .meta(PhMeta::EditorVisibleEquals, PhVariant(false))
      .meta(PhMeta::Description,
            "What the variables start with, by their names, where it is not "
            "what their line says. A vector or a colour is a list of numbers.")
      .property("current", &R::current, &R::setCurrent)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::EditorVisibleWhen, "live")
      .meta(PhMeta::Description,
            "What the variables are now. Setting it sets those it names, and "
            "leaves the others.")
      .property("resetWhenStopped", &R::resetWhenStopped,
                &R::setResetWhenStopped)
      .meta(PhMeta::Description,
            "When the last scene stops, all are back at what they start "
            "with. Off, they stay as they are until the project is closed.")
      .property("sharedInShow", &R::sharedInShow, &R::setSharedInShow)
      .meta(PhMeta::Description,
            "In a Show Group, the followers have the values the leader has, "
            "and what is set on a follower is left out. Off, each machine has "
            "its own.")
      .property("switchAtStart", &R::switchAtStart, &R::setSwitchAtStart)
      .meta(PhMeta::Description,
            "The names of variables that switch as a fade starts, rather than "
            "go through what lies between. A text and a truth value do anyway.")
      .property("switchAtEnd", &R::switchAtEnd, &R::setSwitchAtEnd)
      .meta(PhMeta::Description,
            "The names of variables that switch as a fade ends.")
      .readOnlyProperty("live", &R::isLive)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("parameters", &R::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The variables: a list of {name, type, description, default, min, "
            "max}.")
      .method("variableOptions", &R::variableOptions)
      .meta(PhMeta::ReadOnly)
      .method("value", &R::value)
      .params({"name"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description, "What a variable is now.")
      .method("setValue", &R::setValue)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Set a variable; no value is what it starts with again.")
      .method("fadeTo", &R::fadeTo)
      .params({"name", "value", "seconds", "easing"})
      .defaults({PhVariant(static_cast<int64_t>(PhTweenEasing::SmoothStep))})
      .meta(PhMeta::Description,
            "Set a variable, getting there in so many seconds.")
      .method("fadeAll", &R::fadeAll)
      .params({"values", "seconds", "easing"})
      .defaults({PhVariant(static_cast<int64_t>(PhTweenEasing::SmoothStep))})
      .meta(PhMeta::Description,
            "Set the variables an object names, all of them getting there in "
            "so many seconds.")
      .method("reset", &R::reset)
      .meta(PhMeta::AssetAction, "Reset")
      .meta(PhMeta::Description, "All back at what they start with.");
}
