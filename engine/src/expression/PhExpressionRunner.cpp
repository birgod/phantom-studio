#include "expression/PhExpressionRunner.hpp"

#include "core/PhObject.hpp"
#include "core/PhObjectRegistry.hpp"
#include "expression/PhExpressionNames.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhSceneObjectDirectory.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {

using Value = PhExpressionValue;
using Target = PhObjectExpressions::Target;

// How often what could not be found is looked for again, and a scene without
// expressions is looked through for one that came into it.
constexpr uint64_t kStepsBetweenLooks = 30;

enum class Clock { None, Time, DeltaTime, Frame };

Clock clockNamed(const std::string &name) {
  return name == "time"        ? Clock::Time
         : name == "deltaTime" ? Clock::DeltaTime
         : name == "frame"     ? Clock::Frame
                               : Clock::None;
}

// A property an expression reads.
struct Source {
  // One of its own scene, read as it is.
  PhRef<PhObject> object;
  // One of another scene's, read from what that scene last published: its
  // objects are touched on its own thread only.
  std::string foreignId;
  std::string property;
  unsigned parts = 0;
};

struct Binding {
  PhRef<PhObject> object;
  std::string key;
  Target target;
  PhExpression expression;
  std::vector<Clock> clocks;
  std::vector<Source> sources;
  // Why it cannot be worked out, known before it is tried.
  std::string error;
};

using PropertyKey = std::pair<const PhObject *, std::string>;

} // namespace

struct PhExpressionRunner::Impl {
  double time = 0.0;
  double deltaTime = 0.0;
  uint64_t frame = 0;

  // The ones with expressions, as last looked.
  std::vector<PhObject *> found;
  std::vector<Binding> bindings; // each after those it reads
  uint64_t revision = 0;
  uint64_t steps = 0;
  bool lookAgain = false;

  // Only while a preview runs: what the properties would have.
  std::map<PropertyKey, Value> would;
  // Of the other scenes, only while a step runs.
  std::vector<PhSceneBoard::SceneEntry> scenes;
  bool haveScenes = false;

  // Brings `bindings` up to date. False when there is nothing to work out.
  bool refresh(const Objects &objects) {
    ++steps;
    if (!PhObjectExpressions::any()) {
      found.clear();
      bindings.clear();
      return false;
    }
    const uint64_t now = PhObjectExpressions::revision();
    const bool look = steps % kStepsBetweenLooks == 0;
    if (now == revision && found.empty() && !look)
      return false;
    std::vector<PhObject *> having;
    for (PhObject *object : objects())
      if (object && !PhObjectExpressions::of(*object).empty())
        having.push_back(object);
    if (now != revision || having != found || (lookAgain && look)) {
      revision = now;
      found = std::move(having);
      bind();
    }
    return !bindings.empty();
  }

  void bind() {
    bindings.clear();
    lookAgain = false;
    std::unordered_map<const PhObject *, PhObject *> world;
    std::optional<PhExpressionNames> names;
    for (PhObject *object : found)
      for (const auto &[key, entry] : PhObjectExpressions::of(*object)) {
        Binding binding{.object = PhRef<PhObject>(object),
                        .key = key,
                        .target = Target(key),
                        .expression = entry.expression};
        binding.error = entry.expression.error();
        if (binding.error.empty())
          binding.error = PhObjectExpressions::whyNot(*object, key);
        for (const std::string &name : entry.expression.names()) {
          binding.clocks.push_back(clockNamed(name));
          if (binding.clocks.back() == Clock::None && binding.error.empty())
            binding.error =
                std::format("{} is nothing here: write time, or a property of "
                            "an object, such as @self.{} or @Slider.value",
                            name, name);
        }
        for (const auto &reference : entry.expression.references())
          binding.sources.push_back(
              sourceOf(*object, reference, names, binding.error));
        bindings.push_back(std::move(binding));
      }
    order();
  }

  Source sourceOf(PhObject &owner, const PhExpressionReference &reference,
                  std::optional<PhExpressionNames> &names, std::string &error) {
    Source source{.property = reference.property, .parts = reference.parts};
    const auto fail = [&](std::string why) {
      if (error.empty())
        error = std::move(why);
      lookAgain = true;
      return source;
    };
    if (!reference.byId && reference.object == "self") {
      PhObject *holder = phPropertyHolder(owner, reference);
      if (!holder)
        return fail(std::format("This has no property {}", reference.property));
      source.object = PhRef<PhObject>(holder);
      return source;
    }
    std::string id = reference.object;
    if (!reference.byId) {
      if (!names)
        names.emplace(owner);
      std::string why;
      id = names->find(reference, why);
      if (id.empty())
        return fail(std::move(why));
    }
    if (const PhRef<PhObject> own = PhObjectRegistry::find(id);
        own.get() && own.affinity() == owner.affinity()) {
      PhObject *holder = phPropertyHolder(*own.get(), reference);
      if (!holder)
        return fail(std::format("{} has no property {}", own.get()->name(),
                                reference.property));
      source.object = PhRef<PhObject>(holder);
      return source;
    }
    source.foreignId = id;
    return source;
  }

  // --- The order ------------------------------------------------------------

  // Each after what it reads: after the expression of that very property, which
  // it must be, and after the others of the object read and of what that one is
  // on, where it can be: where a thing is in the world follows from where its
  // parents are.
  void order() {
    const size_t count = bindings.size();
    std::unordered_map<const PhObject *, std::vector<size_t>> on;
    for (size_t i = 0; i < count; ++i)
      on[bindings[i].object.get()].push_back(i);

    std::vector<std::set<size_t>> must(count); // before this one
    std::vector<std::set<size_t>> should(count);
    for (size_t i = 0; i < count; ++i)
      for (const Source &source : bindings[i].sources) {
        const PhObject *object = source.object.get();
        const auto *node = dynamic_cast<const PhSceneNode *>(object);
        for (bool first = true; object; first = false) {
          if (const auto there = on.find(object); there != on.end())
            for (const size_t j : there->second) {
              const Target &target = bindings[j].target;
              if (first && target.property == source.property) {
                if (target.parts() & source.parts)
                  must[i].insert(j);
              } else if (i != j) {
                should[i].insert(j);
              }
            }
          if (first && !node)
            if (const auto *component =
                    dynamic_cast<const PhComponent *>(object)) {
              node = component->ownerNode();
              object = node;
              continue;
            }
          node = node ? node->parentNode() : nullptr;
          object = node;
        }
      }

    std::vector<std::vector<size_t>> after(count);
    std::vector<size_t> musts(count);
    std::vector<size_t> shoulds(count);
    std::set<size_t> ready;
    std::set<size_t> possible; // but for one it should come after
    std::set<size_t> left;
    const auto sort = [&](size_t i) {
      if (musts[i] == 0)
        (shoulds[i] == 0 ? ready : possible).insert(i);
    };
    for (size_t i = 0; i < count; ++i) {
      left.insert(i);
      musts[i] = must[i].size();
      for (const size_t j : must[i])
        should[i].erase(j);
      shoulds[i] = should[i].size();
      for (const auto *before : {&must[i], &should[i]})
        for (const size_t j : *before)
          after[j].push_back(i);
      sort(i);
    }

    std::vector<Binding> ordered;
    ordered.reserve(count);
    std::vector<char> done(count, 0);
    const auto take = [&](size_t i) {
      ready.erase(i);
      possible.erase(i);
      left.erase(i);
      done[i] = 1;
      for (const size_t j : after[i]) {
        if (done[j])
          continue;
        possible.erase(j);
        --(must[j].contains(i) ? musts : shoulds)[j];
        sort(j);
      }
      ordered.push_back(std::move(bindings[i]));
    };
    while (!left.empty()) {
      if (!ready.empty() || !possible.empty()) {
        take(*(ready.empty() ? possible : ready).begin());
        continue;
      }
      // All that is left waits for something: some for themselves. Those have
      // no answer, and what only waits for them reads what is there instead.
      std::vector<size_t> round;
      for (const size_t i : left)
        if (reaches(i, must, done))
          round.push_back(i);
      for (const size_t i : round)
        if (bindings[i].error.empty())
          bindings[i].error =
              must[i].contains(i)
                  ? "It reads the very value it is for"
                  : "It goes round in a circle: what it reads is worked out "
                    "from this";
      for (const size_t i : round)
        take(i);
    }
    bindings = std::move(ordered);
  }

  static bool reaches(size_t from, const std::vector<std::set<size_t>> &must,
                      const std::vector<char> &done) {
    std::vector<size_t> open{from};
    std::unordered_set<size_t> seen;
    while (!open.empty()) {
      const size_t at = open.back();
      open.pop_back();
      for (const size_t next : must[at]) {
        if (next == from)
          return true;
        if (!done[next] && seen.insert(next).second)
          open.push_back(next);
      }
    }
    return false;
  }

  // --- Working them out -----------------------------------------------------

  double clock(Clock which) const {
    return which == Clock::Time        ? time
           : which == Clock::DeltaTime ? deltaTime
                                       : static_cast<double>(frame);
  }

  std::optional<Value> valueOf(const Source &source, bool applying,
                               std::string &error) {
    if (source.foreignId.empty()) {
      const PhObject *object = source.object.get();
      if (!object) {
        lookAgain = true;
        error = "An object it reads is gone";
        return std::nullopt;
      }
      if (!applying)
        if (const auto it = would.find({object, source.property});
            it != would.end())
          return it->second;
      if (const auto value =
              PhObjectExpressions::read(*object, source.property))
        return value;
      error = std::format("{} is no number, vector or colour", source.property);
      return std::nullopt;
    }
    if (!haveScenes) {
      scenes = PhSceneBoard::scenes();
      haveScenes = true;
    }
    for (const PhSceneBoard::SceneEntry &scene : scenes) {
      const auto *entry = scene.directory
                              ? scene.directory->findObject(source.foreignId)
                              : nullptr;
      if (!entry)
        continue;
      const auto value = entry->propertyValues.find(source.property);
      if (value != entry->propertyValues.end())
        if (const auto numbers = Value::from(value->second))
          return numbers;
      error = std::format("{} has no number, vector or colour {}", entry->name,
                          source.property);
      return std::nullopt;
    }
    lookAgain = true;
    error = "An object it reads is gone, or its scene is not open";
    return std::nullopt;
  }

  std::optional<Value> valueOf(const Binding &binding, bool applying,
                               std::string &error) {
    std::vector<Value> given;
    given.reserve(binding.clocks.size() + binding.sources.size());
    for (const Clock which : binding.clocks)
      given.emplace_back(clock(which));
    for (const Source &source : binding.sources) {
      const auto value = valueOf(source, applying, error);
      if (!value)
        return std::nullopt;
      given.push_back(*value);
    }
    auto value = binding.expression.evaluate(given, &error);
    if (value && !value->isFinite()) {
      error = "It comes to no number, as the root of a negative one does";
      return std::nullopt;
    }
    return value;
  }

  void run(bool applying) {
    for (Binding &binding : bindings) {
      PhObject *object = binding.object.get();
      if (!object)
        continue;
      std::string error = binding.error;
      std::optional<Value> value;
      if (error.empty())
        value = valueOf(binding, applying, error);
      if (value && applying) {
        error = PhObjectExpressions::write(*object, binding.target, *value);
      } else if (value) {
        const PropertyKey key{object, binding.target.property};
        const auto known = would.find(key);
        const auto base = known != would.end()
                              ? std::optional(known->second)
                              : PhObjectExpressions::read(*object, key.second);
        if (base)
          if (const auto fitted = PhObjectExpressions::fit(
                  *object, binding.target, *base, *value, error))
            would[key] = *fitted;
      }
      if (!error.empty() && applying)
        PhObjectExpressions::letGo(*object, binding.target);
      PhObjectExpressions::tell(
          *object, binding.key,
          error.empty() && value ? value->toVariant() : PhVariant(), error);
    }
    would.clear();
    scenes.clear();
    haveScenes = false;
  }
};

PhExpressionRunner::PhExpressionRunner() : _impl(std::make_unique<Impl>()) {}
PhExpressionRunner::~PhExpressionRunner() = default;

void PhExpressionRunner::start(const Objects &objects) {
  _impl->time = 0.0;
  _impl->deltaTime = 0.0;
  _impl->frame = 0;
  // Whatever may have come while it stood still.
  _impl->revision = 0;
  if (_impl->refresh(objects))
    for (PhObject *object : _impl->found)
      PhObjectExpressions::begin(*object);
}

void PhExpressionRunner::step(const Objects &objects, double deltaTime) {
  _impl->time += deltaTime;
  _impl->deltaTime = deltaTime;
  if (_impl->refresh(objects))
    _impl->run(true);
  ++_impl->frame;
}

void PhExpressionRunner::preview(const Objects &objects) {
  _impl->time = 0.0;
  _impl->deltaTime = 0.0;
  _impl->frame = 0;
  if (!_impl->refresh(objects))
    return;
  // One that was out of the scene as it stopped, and is back.
  for (PhObject *object : _impl->found)
    PhObjectExpressions::letGo(*object);
  _impl->run(false);
}

void PhExpressionRunner::stop() {
  for (Binding &binding : _impl->bindings)
    if (PhObject *object = binding.object.get())
      PhObjectExpressions::letGo(*object);
  _impl->bindings.clear();
  _impl->found.clear();
  _impl->revision = 0;
}
