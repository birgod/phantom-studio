#include "resource/control/PhSnapshotsResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhString.hpp"
#include "expression/PhExpressionNames.hpp"
#include "graph/PhChannels.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhListValue.hpp"
#include "graph/PhNumericValue.hpp"
#include "math/PhExpression.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhVariablesResource.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace {

using Clock = std::chrono::steady_clock;

// How long after its end a move waits for the scene its object is in to make
// it: one that is paused, or does not play, does not.
constexpr double kPatience = 0.5;

struct Registry {
  std::mutex mutex;
  std::set<PhSnapshotsResource *> all;
  std::atomic<int> playing{0};
  std::atomic<int> moving{0}; // of all of them, for a frame to ask quickly
  std::atomic<PhSnapshotScenes *> scenes{nullptr};
};
Registry &registry() {
  // Never freed: an asset may outlive every static there is.
  static auto *instance = new Registry;
  return *instance;
}

std::vector<std::shared_ptr<PhSnapshotsResource>> allSnapshots() {
  std::vector<std::shared_ptr<PhSnapshotsResource>> found;
  std::lock_guard lock(registry().mutex);
  // One on its way out has nobody left to share it with.
  for (PhSnapshotsResource *each : registry().all)
    if (auto shared = each->weak_from_this().lock())
      found.push_back(std::move(shared));
  return found;
}

constexpr unsigned kAllParts = 0b1111;

std::string keyFor(const std::string &id, const std::string &property,
                   unsigned parts = kAllParts) {
  std::string key = std::format("@[{}].{}", id, property);
  if (parts != kAllParts) {
    key += '.';
    for (size_t i = 0; i < 4; ++i)
      if (parts & (1u << i))
        key += "xyzw"[i];
  }
  return key;
}

// What a line names. Without a property it is a Variables asset, all of it.
struct Item {
  std::string id;
  std::string property;
  unsigned parts = kAllParts; // as PhExpressionReference has them

  std::string key() const { return keyFor(id, property, parts); }
};
std::optional<Item> itemFrom(const std::string &line) {
  const PhExpression whole(line);
  if (const PhExpressionReference *one = whole.onlyReference())
    return one->byId
               ? std::optional(Item{one->object, one->property, one->parts})
               : std::nullopt;
  const PhExpression asset(line + ".all");
  if (const PhExpressionReference *one = asset.onlyReference();
      one && one->byId && line.ends_with(']'))
    return Item{one->object, {}, kAllParts};
  return std::nullopt;
}

// With ids for names, where there is such an object.
std::string storedLine(const PhExpressionNames &names,
                       const std::string &line) {
  const std::string stored = names.stored(line);
  if (itemFrom(stored) || line.find('.') != std::string::npos)
    return stored;
  for (const auto &variables : PhVariablesResource::all())
    if (line == "@" + variables->name() ||
        line == std::format("@\"{}\"", variables->name()))
      return std::format("@[{}]", variables->id());
  return stored;
}
std::string shownLine(const PhExpressionNames &names, const std::string &line) {
  if (const auto item = itemFrom(line); item && item->property.empty())
    if (const auto variables = PhVariablesResource::find(item->id))
      return std::ranges::all_of(
                 variables->name(),
                 [](char c) { return PhString::isAsciiAlnum(c) || c == '_'; })
                 ? "@" + variables->name()
                 : std::format("@\"{}\"", variables->name());
  return names.shown(line);
}

// --- Reading -----------------------------------------------------------------

// What cannot be kept in a file is nothing.
std::optional<PhVariant> readWhole(const Item &item, const PhGraph *graph) {
  if (const auto variables = PhVariablesResource::find(item.id))
    return phKeptValue(variables->value(item.property));
  PhSnapshotScenes *scenes = registry().scenes;
  return scenes ? scenes->value(item.id, item.property, graph) : std::nullopt;
}

// Of a value with several numbers, those the item is about.
std::optional<PhVariant> read(const Item &item, const PhGraph *graph) {
  auto value = readWhole(item, graph);
  if (!value || item.parts == kAllParts)
    return value;
  const PhValueList numbers = phItemsOf(*value);
  PhValueList picked;
  for (size_t i = 0; i < 4; ++i)
    if (item.parts & (1u << i)) {
      if (i >= numbers.size() || !numbers[i].isNumeric())
        return std::nullopt;
      picked.push_back(numbers[i]);
    }
  return phListValue(std::move(picked));
}

// --- Moving ------------------------------------------------------------------

// Where one value goes: to `to`, or a part of the way from it to `beyond`.
struct Goal {
  PhVariant to;
  std::optional<PhVariant> beyond;
  double part = 0.0;
  unsigned parts = kAllParts;

  // As numbers of the kind the property has now; nothing for what has nothing
  // in between.
  std::optional<PhNumericValue> numbers(const PhVariant &now) const {
    // The numbers of what is one in a list, a text or a choice, are not its.
    if (now.isBool() || now.isString() || phIsStructured(now))
      return std::nullopt;
    const auto like = PhNumericValue::from(now);
    const auto one = [&](const PhVariant &value) {
      if (parts != kAllParts) {
        // The others are what they are now.
        const PhValueList picked = phItemsOf(value);
        auto made = like;
        size_t next = 0;
        for (size_t i = 0; made && i < 4; ++i)
          if (parts & (1u << i)) {
            if (i >= made->count() || next >= picked.size() ||
                !picked[next].isNumeric())
              made.reset();
            else
              made->numbers[i] = picked[next++].toReal();
          }
        return made;
      }
      auto made = value.isString() || value.isBool()
                      ? std::nullopt
                      : PhNumericValue::from(value);
      if (!made || !like || made->count() != like->count())
        return std::optional<PhNumericValue>();
      auto same = like;
      same->numbers = std::move(made->numbers);
      return same;
    };
    auto made = one(to);
    if (!made || !beyond)
      return made;
    auto other = one(*beyond);
    if (!other)
      return std::nullopt;
    other->turnTowards(*made);
    for (size_t i = 0; i < made->count(); ++i)
      made->numbers[i] += (other->numbers[i] - made->numbers[i]) * part;
    return made;
  }
  const PhVariant &nearest() const {
    return beyond && part >= 0.5 ? *beyond : to;
  }
};

// Whole where the property is.
PhVariant asHeld(const PhNumericValue &numbers, const PhVariant &now) {
  return now.isInteger()
             ? PhVariant(static_cast<int64_t>(std::llround(numbers.numbers[0])))
             : numbers.toVariant();
}

// One property on its way. Only the thread of the scene its object is in
// touches it, but for `isOver`.
struct Move {
  std::string id;
  std::string property;
  Goal goal;
  bool begun = false;
  std::optional<PhNumericValue> from;
  std::optional<PhNumericValue> to;
  std::atomic<bool> isOver{false};

  // The value at `t` of the way; nothing when it is there already.
  std::optional<PhVariant> at(PhObject &object, double t) {
    void *owner = &object;
    PhTypeInfo *type = object.typeInfo();
    const PhPropertyInfo *info =
        type ? type->resolveProperty(property, owner, &owner) : nullptr;
    if (!info) { // it has become something else since
      isOver = true;
      return std::nullopt;
    }
    const PhVariant now = info->getValue(owner);
    if (!std::exchange(begun, true)) {
      to = info->enumInfo() ? std::nullopt : goal.numbers(now);
      from = to ? PhNumericValue::from(now) : std::nullopt;
      if (from)
        from->turnTowards(*to);
    }
    if (!to || !from || t >= 1.0) {
      isOver = true;
      if (!to && goal.parts != kAllParts)
        return std::nullopt; // no longer has those numbers
      if (to && goal.parts != kAllParts)
        keepOthers(*to, now);
      return to ? asHeld(*to, now) : goal.nearest();
    }
    PhNumericValue between = *to;
    for (size_t i = 0; i < between.count(); ++i)
      between.numbers[i] =
          from->numbers[i] + (to->numbers[i] - from->numbers[i]) * t;
    if (goal.parts != kAllParts)
      keepOthers(between, now);
    return asHeld(between, now);
  }

private:
  // Another may move those meanwhile.
  void keepOthers(PhNumericValue &value, const PhVariant &now) const {
    if (const auto held = PhNumericValue::from(now))
      for (size_t i = 0; i < std::min(value.count(), held->count()); ++i)
        if (!(goal.parts & (1u << i)))
          value.numbers[i] = held->numbers[i];
  }
};

struct Fade {
  std::vector<std::unique_ptr<Move>> moves;
  Clock::time_point start;
  double seconds = 0.0;
  PhTweenEasing easing = PhTweenEasing::Linear;

  double since(Clock::time_point now) const {
    return std::chrono::duration<double>(now - start).count();
  }
  double progress(Clock::time_point now) const {
    return seconds > 0.0 ? PhTween::ease(since(now) / seconds, easing) : 1.0;
  }
};

// Has the scenes the objects are in, playing or not, put them at the end.
void deliver(const std::shared_ptr<Fade> &fade, const std::string &undoLabel) {
  PhSnapshotScenes *scenes = registry().scenes;
  if (!scenes)
    return;
  std::vector<PhSnapshotScenes::Edit> edits;
  for (const auto &move : fade->moves)
    if (!move->isOver)
      edits.push_back({move->id, move->property,
                       [fade, move = move.get()](PhObject &object) {
                         return move->isOver ? std::nullopt
                                             : move->at(object, 1.0);
                       }});
  scenes->edit(std::move(edits), undoLabel);
}

struct Snapshot {
  std::string name;
  PhValueObject values; // by keyFor()
};

} // namespace

struct PhSnapshotsResource::Impl {
  explicit Impl(PhSnapshotsResource *owner)
      : status(owner, PhDiagnostic::info("Nothing stored yet")) {}

  mutable std::mutex mutex;
  std::vector<std::string> items;
  std::vector<Snapshot> snapshots;
  std::vector<std::shared_ptr<Fade>> fades;
  std::string selected;
  double fade = 0.0;
  PhStatus status;

  // --- The caller holds the mutex. ------------------------------------------

  std::vector<Snapshot>::iterator find(const std::string &name) {
    return std::ranges::find(snapshots, name, &Snapshot::name);
  }

  // What was on its way to somewhere else is not any more.
  void begin(std::shared_ptr<Fade> fade) {
    // With each, which of its numbers.
    std::map<std::pair<std::string, std::string>, unsigned> moved;
    for (const auto &move : fade->moves)
      moved[{move->id, move->property}] |= move->goal.parts;
    for (const auto &old : fades)
      for (const auto &move : old->moves)
        if (const auto found = moved.find({move->id, move->property});
            found != moved.end() && (move->goal.parts & ~found->second) == 0)
          move->isOver = true;
    fades.push_back(std::move(fade));
    ++registry().moving;
  }
  void dropFades() {
    registry().moving -= static_cast<int>(fades.size());
    fades.clear();
  }

  // ------------------------------------------------------------------------

  // Sends everything to its goal: the variables themselves, and the rest with
  // a fade.
  void go(const std::map<std::string, Goal> &goals, double seconds,
          PhTweenEasing easing, const std::string &label) {
    auto made = std::make_shared<Fade>();
    made->start = Clock::now();
    made->seconds = std::max(0.0, seconds);
    made->easing = easing;
    for (const auto &[key, wanted] : goals) {
      const auto item = itemFrom(key);
      if (!item)
        continue;
      Goal goal = wanted;
      goal.parts = item->parts;
      if (const auto variables = PhVariablesResource::find(item->id)) {
        if (!variables->has(item->property))
          continue;
        const PhVariant now = variables->value(item->property);
        // One that switches has nothing in between here, either.
        if (goal.beyond && !variables->mixes(item->property)) {
          goal.to = goal.nearest();
          goal.beyond.reset();
        }
        const auto numbers = goal.beyond || goal.parts != kAllParts
                                 ? goal.numbers(now)
                                 : std::nullopt;
        if (!numbers && goal.parts != kAllParts)
          continue;
        try {
          variables->fadeTo(item->property,
                            numbers ? numbers->toVariant() : goal.nearest(),
                            seconds, easing);
        } catch (const std::invalid_argument &) {
          // It has become another kind of variable since.
        }
        continue;
      }
      auto move = std::make_unique<Move>();
      move->id = item->id;
      move->property = item->property;
      move->goal = goal;
      made->moves.push_back(std::move(move));
    }
    if (made->moves.empty())
      return;
    if (registry().playing == 0) {
      // Nothing moves in a scene that does not play: it is an edit.
      deliver(made, label);
      return;
    }
    std::lock_guard lock(mutex);
    begin(std::move(made));
  }
};

std::optional<PhVariant> phKeptValue(const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return std::nullopt;
  if (value.getAs<PhChannels>())
    return phObjectValue(phMembersOf(value));
  if (value.isBool() || value.isNumeric() || value.isString() ||
      phIsStructured(value))
    return value;
  if (const auto numbers = PhNumericValue::from(value))
    return phListValue({numbers->all().begin(), numbers->all().end()});
  return std::nullopt;
}

PhSnapshotsResource::PhSnapshotsResource()
    : _impl(std::make_unique<Impl>(this)) {
  std::lock_guard lock(registry().mutex);
  registry().all.insert(this);
}

PhSnapshotsResource::~PhSnapshotsResource() {
  std::lock_guard lock(registry().mutex);
  registry().all.erase(this);
  _impl->dropFades();
}

std::vector<std::string> PhSnapshotsResource::remembers() const {
  std::vector<std::string> lines = items();
  if (!lines.empty()) {
    const PhExpressionNames names{std::string()};
    for (std::string &line : lines)
      line = shownLine(names, line);
  }
  return lines;
}

void PhSnapshotsResource::setRemembers(const std::vector<std::string> &lines) {
  std::vector<std::string> stored = lines;
  if (!stored.empty()) {
    const PhExpressionNames names{std::string()};
    for (std::string &line : stored)
      line = storedLine(names, line);
  }
  setItems(stored);
}

std::vector<std::string> PhSnapshotsResource::items() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->items;
}

void PhSnapshotsResource::setItems(const std::vector<std::string> &items) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->items == items)
      return;
    _impl->items = items;
  }
  markDirty();
  notifyPropertyChanged("remembers");
}

void PhSnapshotsResource::remember(const std::string &objectId,
                                   const std::string &property) {
  if (objectId.empty() || property.empty() || isRemembered(objectId, property))
    return;
  std::vector<std::string> longer = items();
  longer.push_back(keyFor(objectId, property));
  setItems(longer);
}

void PhSnapshotsResource::forget(const std::string &objectId,
                                 const std::string &property) {
  std::vector<std::string> shorter = items();
  std::erase(shorter, keyFor(objectId, property));
  setItems(shorter);
}

bool PhSnapshotsResource::isRemembered(const std::string &objectId,
                                       const std::string &property) const {
  std::lock_guard lock(_impl->mutex);
  return std::ranges::find(_impl->items, keyFor(objectId, property)) !=
         _impl->items.end();
}

PhVariant PhSnapshotsResource::snapshots() const {
  PhValueList list;
  std::lock_guard lock(_impl->mutex);
  for (const Snapshot &each : _impl->snapshots)
    list.push_back(phObjectValue({{"name", PhVariant(each.name)},
                                  {"values", phObjectValue(each.values)}}));
  return phListValue(std::move(list));
}

void PhSnapshotsResource::setSnapshots(const PhVariant &snapshots) {
  std::vector<Snapshot> read;
  for (const PhVariant &each : phItemsOf(snapshots)) {
    PhValueObject members = phMembersOf(each);
    Snapshot made{phValueText(members["name"]), phMembersOf(members["values"])};
    if (!made.name.empty() &&
        std::ranges::find(read, made.name, &Snapshot::name) == read.end())
      read.push_back(std::move(made));
  }
  {
    std::lock_guard lock(_impl->mutex);
    _impl->snapshots = std::move(read);
  }
  notifyPropertyChanged("snapshots");
}

std::vector<std::string> PhSnapshotsResource::names() const {
  std::vector<std::string> names;
  std::lock_guard lock(_impl->mutex);
  for (const Snapshot &each : _impl->snapshots)
    names.push_back(each.name);
  return names;
}

std::string PhSnapshotsResource::nameOptions() const {
  std::string options;
  for (const std::string &name : names())
    options += name + "\n";
  return options;
}

bool PhSnapshotsResource::has(const std::string &name) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->find(name) != _impl->snapshots.end();
}

bool PhSnapshotsResource::store(const std::string &name) {
  return storeFrom(name, nullptr);
}

bool PhSnapshotsResource::storeFrom(const std::string &name,
                                    const PhGraph *graph) {
  if (name.empty()) {
    _impl->status.error("No name to store it under");
    return false;
  }
  const std::vector<std::string> lines = items();
  Snapshot made{name, {}};
  std::vector<std::string> missing;
  std::optional<PhExpressionNames> names;
  const auto world = [&]() -> const PhExpressionNames & {
    if (!names)
      names.emplace(std::string());
    return *names;
  };
  const auto take = [&](const Item &item) {
    if (auto value = read(item, graph))
      made.values[item.key()] = std::move(*value);
    else
      missing.push_back(world().shown(item.key()));
  };
  for (const std::string &line : lines) {
    // One written before there was such an object.
    auto item = itemFrom(line);
    if (!item)
      item = itemFrom(storedLine(world(), line));
    if (!item)
      missing.push_back(line);
    else if (!item->property.empty())
      take(*item);
    else if (const auto variables = PhVariablesResource::find(item->id))
      for (const auto &[variable, value] : phMembersOf(variables->current()))
        take({item->id, variable, kAllParts});
    else
      missing.push_back(line);
  }
  if (made.values.empty()) {
    _impl->status.error(lines.empty()
                            ? "Nothing to remember: name a property, such as "
                              "@Lamp.intensity"
                            : "Nothing it remembers is in an open scene");
    return false;
  }
  const size_t count = made.values.size();
  {
    std::lock_guard lock(_impl->mutex);
    if (const auto old = _impl->find(name); old != _impl->snapshots.end())
      *old = std::move(made);
    else
      _impl->snapshots.push_back(std::move(made));
  }
  if (missing.empty())
    _impl->status.ok(std::format("Stored {}: {} values", name, count));
  else
    _impl->status.warning(std::format(
        "Stored {} without {}{}", name, missing.front(),
        missing.size() > 1 ? std::format(" and {} more", missing.size() - 1)
                           : ""));
  markDirty();
  notifyPropertyChanged("snapshots");
  return true;
}

void PhSnapshotsResource::remove(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    const auto at = _impl->find(name);
    if (at == _impl->snapshots.end())
      return;
    _impl->snapshots.erase(at);
  }
  markDirty();
  notifyPropertyChanged("snapshots");
}

void PhSnapshotsResource::rename(const std::string &name,
                                 const std::string &to) {
  {
    std::lock_guard lock(_impl->mutex);
    const auto at = _impl->find(name);
    if (at == _impl->snapshots.end())
      throw std::invalid_argument("there is no snapshot " + name);
    if (name == to)
      return;
    if (to.empty() || _impl->find(to) != _impl->snapshots.end())
      throw std::invalid_argument(to.empty() ? "a snapshot needs a name"
                                             : "there is a snapshot " + to +
                                                   " already");
    at->name = to;
  }
  markDirty();
  notifyPropertyChanged("snapshots");
}

void PhSnapshotsResource::recall(const std::string &name, double seconds,
                                 PhTweenEasing easing) {
  std::map<std::string, Goal> goals;
  {
    std::lock_guard lock(_impl->mutex);
    const auto at = _impl->find(name);
    if (at == _impl->snapshots.end())
      throw std::invalid_argument(name.empty()
                                      ? "no snapshot: choose one"
                                      : "there is no snapshot " + name);
    for (const auto &[key, value] : at->values)
      goals[key] = {value, std::nullopt, 0.0};
  }
  _impl->go(goals, seconds, easing, "Recall " + name);
}

void PhSnapshotsResource::morph(double position) {
  std::map<std::string, Goal> goals;
  {
    std::lock_guard lock(_impl->mutex);
    const auto &all = _impl->snapshots;
    if (all.empty())
      throw std::invalid_argument("there are no snapshots");
    if (!std::isfinite(position))
      return;
    position = std::clamp(position, 0.0, static_cast<double>(all.size() - 1));
    const auto first = static_cast<size_t>(position);
    const double part = position - static_cast<double>(first);
    for (const auto &[key, value] : all[first].values)
      goals[key] = {value, std::nullopt, 0.0};
    if (part > 0.0)
      for (const auto &[key, value] : all[first + 1].values) {
        const auto found = goals.find(key);
        if (found == goals.end()) {
          goals[key] = {value, std::nullopt, 0.0};
          continue;
        }
        found->second.beyond = value;
        found->second.part = part;
      }
  }
  _impl->go(goals, 0.0, PhTweenEasing::Linear, "Morph Snapshots");
}

const std::string PhSnapshotsResource::selected() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->selected;
}
void PhSnapshotsResource::setSelected(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->selected = name;
  }
  notifyPropertyChanged("selected");
}

double PhSnapshotsResource::fade() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->fade;
}
void PhSnapshotsResource::setFade(double seconds) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->fade = std::max(0.0, seconds);
  }
  notifyPropertyChanged("fade");
}

void PhSnapshotsResource::storeSelected() { store(selected()); }
void PhSnapshotsResource::recallSelected() {
  try {
    recall(selected(), fade());
    _impl->status.ok("Recalled " + selected());
  } catch (const std::invalid_argument &e) {
    _impl->status.error(e.what());
  }
}
void PhSnapshotsResource::removeSelected() { remove(selected()); }

PhDiagnostic PhSnapshotsResource::status() const { return _impl->status.get(); }

void PhSnapshotsResource::sceneStarted() { ++registry().playing; }

void PhSnapshotsResource::sceneStopped() {
  if (--registry().playing > 0)
    return;
  for (const auto &each : allSnapshots()) {
    std::lock_guard lock(each->_impl->mutex);
    each->_impl->dropFades();
  }
}

void PhSnapshotsResource::setScenes(PhSnapshotScenes *scenes) {
  registry().scenes = scenes;
}

void PhSnapshotsResource::step(
    const std::function<std::vector<PhObject *>()> &objectsOf) {
  if (registry().moving == 0)
    return;
  const auto now = Clock::now();
  std::unordered_map<std::string, PhObject *> objects;
  for (const auto &each : allSnapshots()) {
    std::vector<std::shared_ptr<Fade>> fades;
    std::vector<std::shared_ptr<Fade>> late;
    {
      std::lock_guard lock(each->_impl->mutex);
      fades = each->_impl->fades;
    }
    // Looked for once, and only while something moves.
    if (!fades.empty() && objects.empty())
      for (PhObject *object : objectsOf())
        if (object)
          objects.emplace(object->id(), object);
    // Not with the lock: what a property tells of itself may come back here.
    for (const auto &fade : fades) {
      const double t = fade->progress(now);
      for (const auto &move : fade->moves)
        if (const auto object = objects.find(move->id);
            object != objects.end() && !move->isOver)
          if (const auto value = move->at(*object->second, t))
            PhPropertyEditSession::applyDirect(object->second, move->property,
                                               *value);
    }
    {
      std::lock_guard lock(each->_impl->mutex);
      std::erase_if(each->_impl->fades, [&](const std::shared_ptr<Fade> &fade) {
        const bool isOver = std::ranges::all_of(
            fade->moves, [](const auto &move) { return move->isOver.load(); });
        const bool isLate = fade->since(now) > fade->seconds + kPatience;
        if (!isOver && isLate)
          late.push_back(fade);
        if (isOver || isLate)
          --registry().moving;
        return isOver || isLate;
      });
    }
    for (const auto &fade : late)
      deliver(fade, {});
  }
}

PH_REGISTRATION {
  using R = PhSnapshotsResource;
  PhType<R>("SnapshotsResource")
      .module("Resource")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Control")
      .typeMeta(PhMeta::AssetIcon, "camera")
      .typeMeta(PhMeta::Label, "Snapshots")
      .typeMeta(PhMeta::Description,
                "The state of a show under names: what chosen properties of "
                "any scenes, and the variables, were when each was stored, to "
                "be recalled at once or over a time.")
      .property("remembers", &R::remembers, &R::setRemembers)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "What each snapshot keeps, one a line: a property as in an "
            "expression, @Lamp.intensity; a variable, @Show.brightness; or all "
            "of a Variables asset, @Show. A property's own menu adds it, too.")
      .property("items", &R::items, &R::setItems)
      .meta(PhMeta::EditorVisible, false)
      .property("snapshots", &R::snapshots, &R::setSnapshots)
      .meta(PhMeta::EditorVisible, false)
      .property("selected", &R::selected, &R::setSelected)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Label, "Snapshot")
      .meta(PhMeta::OptionsMethod, "nameOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The one Store, Recall and Remove are about: choose it, or write a "
            "new name to store one.")
      .property("fade", &R::fade, &R::setFade)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long Recall takes while scenes play. Otherwise it is an edit, "
            "there at once and undone as one.")
      .method("names", &R::names)
      .meta(PhMeta::ReadOnly)
      .method("nameOptions", &R::nameOptions)
      .meta(PhMeta::ReadOnly)
      .method("storeSelected", &R::storeSelected)
      .meta(PhMeta::AssetAction, "Store")
      .method("recallSelected", &R::recallSelected)
      .meta(PhMeta::AssetAction, "Recall")
      .method("removeSelected", &R::removeSelected)
      .meta(PhMeta::AssetAction, "Remove")
      .method("store", &R::store)
      .params({"name"})
      .meta(PhMeta::Description,
            "Keep what everything it remembers is now under a name. False when "
            "there is nothing to keep.")
      .method("recall", &R::recall)
      .params({"name", "seconds", "easing"})
      .defaults({PhVariant(0.0),
                 PhVariant(static_cast<int64_t>(PhTweenEasing::SmoothStep))})
      .meta(PhMeta::Description,
            "Bring everything back to how it was, in so many seconds.")
      .method("morph", &R::morph)
      .params({"position"})
      .meta(PhMeta::Description,
            "Go between the snapshots by their order: 0 is the first, 1.5 "
            "halfway from the second to the third.")
      .method("remember", &R::remember)
      .params({"objectId", "property"})
      .method("forget", &R::forget)
      .params({"objectId", "property"})
      .method("remove", &R::remove)
      .params({"name"})
      .method("rename", &R::rename)
      .params({"name", "to"})
      .readOnlyProperty("status", &R::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "What was done last, and what was left out.");
}
