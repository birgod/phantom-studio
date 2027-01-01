#include "expression/PhExpressionRunner.hpp"

#include "PhEngine.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhLease.hpp"
#include "core/PhNode.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectRegistry.hpp"
#include "expression/PhExpressionNames.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "reflection/PhNumberText.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/control/PhVariablesResource.hpp"
#include "resource/device/PhControlDeviceResource.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhSceneObjectDirectory.hpp"

#include <algorithm>
#include <cmath>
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
using Entry = PhObjectExpressions::Entry;
using Takeover = PhObjectExpressions::Takeover;

// How often what could not be found is looked for again, and a scene without
// expressions is looked through for one that came into it.
constexpr uint64_t kStepsBetweenLooks = 30;

// How many steps a value sent to another scene is waited for: to arrive, and
// then to be seen in what that scene publishes, some 15 times a second.
constexpr int kStepsToArrive = 120;
constexpr int kStepsToBeSeen = 30;

enum class Clock { None, Time, DeltaTime, Frame, Beat, Bar, Tempo };

Clock clockNamed(const std::string &name) {
  return name == "time"        ? Clock::Time
         : name == "deltaTime" ? Clock::DeltaTime
         : name == "frame"     ? Clock::Frame
         : name == "beat"      ? Clock::Beat
         : name == "bar"       ? Clock::Bar
         : name == "tempo"     ? Clock::Tempo
                               : Clock::None;
}

// A property an expression reads.
struct Source {
  // One of its own scene, read as it is.
  PhRef<PhObject> object;
  // One of another scene's, read from what that scene last published: its
  // objects are touched on its own thread only.
  std::string foreignId;
  // A variable, which any thread may read.
  std::shared_ptr<const PhVariablesResource> variables;
  // A knob, the same.
  std::shared_ptr<PhControlDeviceResource> controls;
  std::string property;
  unsigned parts = 0;
  int part = -1;

  Target target() const { return Target(property, part); }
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
  // Its property and the one of sources[0] are to be one value.
  bool link = false;
  // This time round: it takes the other's value, whatever it has.
  bool gives = false;
};

bool same(const Value &a, const Value &b) {
  return a.width == b.width &&
         std::equal(a.v.begin(), a.v.begin() + a.width, b.v.begin());
}

// A number that was held as a float, as the decimal it was meant to be: 0.1,
// and not 0.10000000149, in a property that can tell the two apart.
Value asWritten(Value value) {
  for (double &number : value.v)
    if (const auto held = static_cast<float>(number);
        static_cast<double>(held) == number)
      PhNumberText::parseReal(std::format("{}", held), number);
  return value;
}

bool cannotBeSet(const PhObject &object, const Target &target) {
  auto *type = object.typeInfo();
  void *at = const_cast<PhObject *>(&object);
  const auto *property =
      type ? type->resolveProperty(target.property, at, &at) : nullptr;
  if (!property || property->isReadOnly())
    return true;
  if (const auto *node = dynamic_cast<const PhNode *>(&object);
      node && node->isPropertyLocked(target.property))
    return true;
  for (int part = 0; part < 4; ++part)
    if ((target.parts() & (1u << part)) &&
        PhObjectExpressions::isDriving(object,
                                       target.property + "." + "xyzw"[part]))
      return true;
  return false;
}

bool cannotBeSet(const PhSceneObjectDirectoryEntry &entry,
                 const Target &target) {
  if (entry.lockedInHierarchy)
    return true;
  for (const PhSceneObjectExpression &each : entry.expressions)
    if (const Target driven(each.key); each.driving &&
                                       driven.property == target.property &&
                                       (driven.parts() & target.parts()))
      return true;
  if (const PhTypeInfo *type = PhTypeRegistry::findType(entry.typeName))
    for (const PhTypeInfo *each : type->lineage())
      if (const auto *property =
              const_cast<PhTypeInfo *>(each)->findProperty(target.property))
        return property->isReadOnly();
  return true;
}

using PropertyKey = std::pair<const PhObject *, std::string>;

} // namespace

struct PhExpressionRunner::Impl {
  double time = 0.0;
  double deltaTime = 0.0;
  uint64_t frame = 0;
  // The music's, as this step finds it: how many beats and bars it is from its
  // beginning, and its quarter notes a minute.
  double beat = 0.0;
  double bar = 0.0;
  double tempo = 120.0;

  // The ones with expressions, as last looked.
  std::vector<PhObject *> found;
  std::vector<Binding> bindings; // each after those it reads
  uint64_t revision = 0;
  uint64_t steps = 0;
  bool lookAgain = false;

  // The controllers they read run while this plays.
  bool playing = false;
  std::vector<PhLease<PhControlDeviceResource>> running;

  // Whether a property came to another value, of those that are shown.
  bool isShowing = false;
  bool hasChanged = false;

  // Only while a preview runs: what the properties would have.
  std::map<PropertyKey, Value> would;
  // Of the other scenes, only while a step runs.
  std::vector<PhSceneBoard::SceneEntry> scenes;
  bool haveScenes = false;

  // What the scenes had published as the links were last settled, and what is
  // on its way to them.
  std::vector<std::shared_ptr<const PhSceneObjectDirectory>> seen;
  std::vector<PhLinkEdit> edits;
  uint64_t seenVariables = 0;
  // One a link follows was on its way as it was last read: where it got to
  // is still to be read.
  bool sawFade = false;

  // Brings `bindings` up to date. False when there is nothing to work out.
  // `lookNow` for what is asked seldom, and stands for what there is now.
  bool refresh(const Objects &objects, bool lookNow = false) {
    ++steps;
    if (!PhObjectExpressions::any()) {
      found.clear();
      bindings.clear();
      return false;
    }
    const uint64_t now = PhObjectExpressions::revision();
    const bool look = lookNow || steps % kStepsBetweenLooks == 0;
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
                        .expression = entry.expression,
                        .link = entry.link};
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
        if (binding.link && binding.error.empty())
          binding.error = whyNotLink(binding);
        bindings.push_back(std::move(binding));
      }
    order();
    runControls();
  }

  void runControls() {
    std::vector<std::shared_ptr<PhControlDeviceResource>> read;
    for (const Binding &binding : bindings)
      for (const Source &source : binding.sources)
        if (playing && source.controls &&
            std::ranges::find(read, source.controls) == read.end())
          read.push_back(source.controls);
    // The new are up before the old are let go: one that stays runs on.
    std::vector<PhLease<PhControlDeviceResource>> leases;
    for (auto &each : read)
      leases.emplace_back(std::move(each));
    running = std::move(leases);
  }

  Source sourceOf(PhObject &owner, const PhExpressionReference &reference,
                  std::optional<PhExpressionNames> &names, std::string &error) {
    Source source{.property = reference.property,
                  .parts = reference.parts,
                  .part = reference.part()};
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
    if (auto variables = PhVariablesResource::find(id)) {
      if (!variables->has(reference.property))
        return fail(std::format("{} has no variable {}", variables->name(),
                                reference.property));
      source.variables = std::move(variables);
      return source;
    }
    if (auto controls = PhControlDeviceResource::withId(id)) {
      if (!controls->hasControl(reference.property))
        return fail(std::format("{} has no control {}", controls->name(),
                                reference.property));
      source.controls = std::move(controls);
      return source;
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

  static std::string whyNotLink(const Binding &binding) {
    if (!binding.expression.onlyReference())
      return "A link is to one property of an object, such as @Slider.value. "
             "To calculate with it, set this by an expression instead";
    // Two scenes that each have this end linked to the other's: neither has
    // the value.
    const Source &source = binding.sources[0];
    if (!source.foreignId.empty())
      for (const PhSceneBoard::SceneEntry &scene : PhSceneBoard::scenes())
        if (const auto *entry =
                scene.directory ? scene.directory->findObject(source.foreignId)
                                : nullptr)
          for (const PhSceneObjectExpression &each : entry->expressions)
            if (const Target theirs(each.key);
                theirs.property == source.property &&
                (theirs.parts() & source.parts) &&
                PhObjectExpressions::linkedTo(each.text) &&
                each.text.find("@[" + binding.object.id() + "]") !=
                    std::string::npos)
              return "It goes round in a circle: what it is linked to is "
                     "linked to this";
    return {};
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

  // --- What is linked -------------------------------------------------------

  // Forgets what the two ends were, so that the other's value counts.
  void forget() {
    for (const Binding &binding : bindings)
      if (binding.link)
        if (PhObject *object = binding.object.get())
          if (Entry *entry = PhObjectExpressions::entry(*object, binding.key))
            forget(*entry);
  }
  static void forget(Entry &entry) {
    entry.mine.reset();
    entry.theirs.reset();
    entry.sent.reset();
  }

  // The two ends as they are.
  struct Ends {
    PhObject *object = nullptr;
    Entry *entry = nullptr;
    Value mine;
    Value theirs;
  };
  std::optional<Ends> endsOf(const Binding &binding, std::string &error) {
    Ends ends{.object = binding.object.get()};
    if (ends.object)
      ends.entry = PhObjectExpressions::entry(*ends.object, binding.key);
    if (!ends.entry)
      return std::nullopt;
    error = binding.error;
    if (!error.empty())
      return std::nullopt;
    const auto theirs = valueOf(binding.sources[0], true, error);
    const auto mine =
        PhObjectExpressions::read(*ends.object, binding.target.property);
    if (!theirs || !mine)
      return std::nullopt;
    if (binding.sources[0].part >= theirs->width) {
      error = std::format("{} has no part .{}", binding.sources[0].property,
                          "xyzw"[binding.sources[0].part]);
      return std::nullopt;
    }
    ends.mine = binding.target.of(*mine);
    ends.theirs = binding.sources[0].target().of(*theirs);
    if (ends.mine.width != ends.theirs.width) {
      error =
          std::format("This has {} and the other {}: link one part of it, "
                      "such as .x",
                      sizeText(ends.mine.width), sizeText(ends.theirs.width));
      return std::nullopt;
    }
    return ends;
  }

  static std::string sizeText(int width) {
    return width == 1 ? "1 number" : std::format("{} numbers", width);
  }

  bool canSet(const Source &source) {
    // Any scene's to read, and set by those that say so: a Set Variable node.
    // And nobody but a hand sets a knob.
    if (source.variables || source.controls)
      return false;
    if (const PhObject *object = source.object.get())
      return !cannotBeSet(*object, source.target());
    const auto *entry = foreign(source.foreignId);
    return entry && !cannotBeSet(*entry, source.target());
  }

  // What was changed here goes to the other end: those that depend on others
  // first, so that it gets all the way in one go.
  bool give() {
    bool any = false;
    for (auto it = bindings.rbegin(); it != bindings.rend(); ++it) {
      Binding &binding = *it;
      if (!binding.link)
        continue;
      binding.gives = false;
      std::string error;
      const auto ends = endsOf(binding, error);
      if (!ends)
        continue;
      Entry &entry = *ends->entry;
      const Source &source = binding.sources[0];
      entry.onlyFollows = !canSet(source);
      if (!entry.mine || !entry.theirs || same(ends->mine, *entry.mine))
        continue;
      // ⚠️ With both changed the other's counts: it is the one that has the
      // value. Unless what changed there is only what was sent from here.
      if (entry.onlyFollows ||
          (!entry.sent && !same(ends->theirs, *entry.theirs))) {
        binding.gives = true;
        continue;
      }
      const Value value = asWritten(ends->mine);
      if (PhObject *other = source.object.get()) {
        PhObjectExpressions::assign(*other, source.target(), value);
        // It may have taken another value than this, or none.
        binding.gives = true;
        any = true;
        continue;
      }
      entry.mine = ends->mine;
      entry.sent = std::make_shared<PhLinkReceipt>();
      entry.patience = kStepsToArrive;
      std::string key = source.property;
      if (source.part >= 0)
        key += std::string(".") + "xyzw"[source.part];
      edits.push_back({source.foreignId, std::move(key), value, entry.sent});
    }
    return any;
  }

  // Whether what the other scene publishes is still from before it had what
  // was sent.
  static bool isWaiting(Entry &entry, const Value &theirs) {
    if (!entry.sent)
      return false;
    if (entry.sent->arrived.load(std::memory_order_acquire)) {
      entry.patience = std::min(entry.patience, kStepsToBeSeen);
      if (!entry.sent->took || same(*entry.sent->took, theirs))
        entry.patience = 0;
    }
    if (entry.patience-- > 0)
      return true;
    entry.sent.reset();
    // Whatever it made of it.
    entry.theirs.reset();
    return false;
  }

  // The other way, for one of them: whether this end was set.
  bool take(Binding &binding, bool stepped) {
    std::string error;
    const auto ends = endsOf(binding, error);
    PhObject *object = binding.object.get();
    bool any = false;
    if (ends) {
      Entry &entry = *ends->entry;
      if (stepped || !entry.sent) {
        if (!isWaiting(entry, ends->theirs) &&
            (binding.gives || !entry.mine || !entry.theirs ||
             !same(ends->theirs, *entry.theirs))) {
          if (!same(ends->mine, ends->theirs)) {
            error = PhObjectExpressions::assign(*object, binding.target,
                                                asWritten(ends->theirs));
            any = error.empty();
          }
          if (const auto now =
                  PhObjectExpressions::read(*object, binding.target.property))
            entry.mine = binding.target.of(*now);
          entry.theirs = ends->theirs;
        }
      }
    }
    binding.gives = false;
    if (!object)
      return any;
    if (Entry *entry = PhObjectExpressions::entry(*object, binding.key);
        entry && !error.empty()) {
      forget(*entry);
      entry->onlyFollows = false;
    }
    PhObjectExpressions::tell(*object, binding.key,
                              ends ? ends->theirs.toVariant() : PhVariant(),
                              error);
    return any;
  }

  bool followsFade() const {
    return std::ranges::any_of(bindings, [](const Binding &binding) {
      if (!binding.link || binding.sources.empty())
        return false;
      const Source &source = binding.sources[0];
      return source.variables && source.variables->isFading(source.property);
    });
  }

  bool settle(bool stepped) {
    if (std::ranges::none_of(bindings, &Binding::link))
      return false;
    seenVariables = PhVariablesResource::changes();
    sawFade = followsFade();
    bool any = give();
    sawFade = sawFade || followsFade();
    for (Binding &binding : bindings)
      if (binding.link && take(binding, stepped))
        any = true;
    return any;
  }

  // Whether a scene some link leads to has said something new, or something is
  // on its way there.
  bool othersChanged() {
    bool leads = false;
    for (const Binding &binding : bindings) {
      if (!binding.link || binding.sources.empty())
        continue;
      if (const Source &source = binding.sources[0];
          source.variables &&
          (seenVariables != PhVariablesResource::changes() || sawFade ||
           source.variables->isFading(source.property)))
        return true;
      if (binding.sources[0].foreignId.empty())
        continue;
      leads = true;
      if (const PhObject *object = binding.object.get())
        if (const auto &entries = PhObjectExpressions::of(*object);
            entries.contains(binding.key) && entries.at(binding.key).sent)
          return true;
    }
    if (!leads)
      return false;
    look();
    return std::ranges::any_of(scenes, [&](const auto &scene) {
      return std::ranges::find(seen, scene.directory) == seen.end();
    });
  }

  // --- The other scenes -----------------------------------------------------

  void look() {
    if (!haveScenes)
      scenes = PhSceneBoard::scenes();
    haveScenes = true;
  }
  void lookedAll() {
    if (haveScenes) {
      seen.clear();
      for (const auto &scene : scenes)
        seen.push_back(scene.directory);
    }
    scenes.clear();
    haveScenes = false;
  }
  const PhSceneObjectDirectoryEntry *foreign(const std::string &id) {
    look();
    for (const PhSceneBoard::SceneEntry &scene : scenes)
      if (const auto *entry =
              scene.directory ? scene.directory->findObject(id) : nullptr)
        return entry;
    return nullptr;
  }

  // --- Working them out -----------------------------------------------------

  double clock(Clock which) const {
    switch (which) {
    case Clock::Time:
      return time;
    case Clock::DeltaTime:
      return deltaTime;
    case Clock::Beat:
      return beat;
    case Clock::Bar:
      return bar;
    case Clock::Tempo:
      return tempo;
    case Clock::Frame:
    case Clock::None:
      break;
    }
    return static_cast<double>(frame);
  }

  void hearMusic() {
    const auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
    if (!server)
      return;
    const PhMusicalClock &music = server->music();
    const double quarters = music.position();
    beat = quarters * music.beatUnit() / 4.0;
    bar = beat / music.beatsPerBar();
    tempo = music.tempo();
  }

  // Without an `error` it is to be waited for: a knob not moved yet.
  std::optional<Value> valueOf(const Source &source, bool applying,
                               std::string &error) {
    if (source.controls) {
      const auto value = source.controls->controlValue(source.property);
      return value ? std::optional(Value(*value)) : std::nullopt;
    }
    if (source.variables) {
      if (const auto value = source.variables->value(source.property);
          value.isValid())
        if (const auto numbers = Value::from(value))
          return numbers;
      // Its line may be gone, and come back.
      lookAgain = true;
      error = std::format("{} has no number, vector or colour {}",
                          source.variables->name(), source.property);
      return std::nullopt;
    }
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
    if (const auto *entry = foreign(source.foreignId)) {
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
    hearMusic();
    give();
    for (Binding &binding : bindings) {
      PhObject *object = binding.object.get();
      if (!object)
        continue;
      if (binding.link) {
        take(binding, true);
        // What it would have, when the other end only would have it as well.
        if (!applying && binding.sources.size() == 1 && binding.error.empty())
          if (const auto other = would.find({binding.sources[0].object.get(),
                                             binding.sources[0].property});
              other != would.end())
            foresee(*object, binding.target,
                    binding.sources[0].target().of(other->second));
        continue;
      }
      std::string error = binding.error;
      std::optional<Value> value;
      if (error.empty())
        value = valueOf(binding, applying, error);
      if (Entry *entry = PhObjectExpressions::entry(*object, binding.key);
          entry && entry->takeover != Takeover::Jump && error.empty()) {
        // Nothing of it is seen while nothing plays: what there is stays until
        // it takes over.
        if (applying)
          error = takeOver(*object, *entry, binding.target, value);
        if (!error.empty())
          PhObjectExpressions::letGo(*object, binding.target);
        PhObjectExpressions::tell(
            *object, binding.key,
            error.empty() && value ? value->toVariant() : PhVariant(), error);
        continue;
      }
      if (value && applying) {
        const auto before =
            isShowing
                ? PhObjectExpressions::read(*object, binding.target.property)
                : std::nullopt;
        error = PhObjectExpressions::write(*object, binding.target, *value);
        if (before && !hasChanged)
          if (const auto now =
                  PhObjectExpressions::read(*object, binding.target.property))
            hasChanged = !same(*before, *now);
      } else if (value) {
        error = foresee(*object, binding.target, *value);
      }
      if ((!error.empty() || !value) && applying)
        PhObjectExpressions::letGo(*object, binding.target);
      PhObjectExpressions::tell(
          *object, binding.key,
          error.empty() && value ? value->toVariant() : PhVariant(), error);
    }
    would.clear();
    lookedAll();
  }

  // One that sets its property only once it has taken it over.
  static std::string takeOver(PhObject &object, Entry &entry,
                              const Target &target,
                              const std::optional<Value> &value) {
    if (!value) {
      entry.isStill = true;
      return {};
    }
    const auto all = PhObjectExpressions::read(object, target.property);
    if (!all)
      return std::format("There is no property {}", target.property);
    std::string error;
    const auto fitted =
        PhObjectExpressions::fit(object, target, *all, *value, error);
    if (!fitted)
      return error;
    const Value now = target.of(*all);
    const Value next = target.of(*fitted);
    if (entry.hasTaken && entry.set && !same(now, *entry.set)) {
      // Somebody else has it now.
      entry.hasTaken = false;
      entry.passed = 0;
    }
    if (!entry.hasTaken) {
      if (entry.takeover == Takeover::Moved) {
        entry.hasTaken = entry.last ? !same(next, *entry.last) : entry.isStill;
      } else {
        const Value &last = entry.last ? *entry.last : next;
        for (int i = 0; i < next.width; ++i) {
          const auto at = static_cast<size_t>(i);
          // As near as a float is to its number.
          const double near = 1e-6 * std::max(1.0, std::abs(now.v[at]));
          const double from = last.v[at] - now.v[at];
          const double to = next.v[at] - now.v[at];
          if (std::abs(to) <= near || from * to < 0.0)
            entry.passed |= 1u << i;
        }
        entry.hasTaken = entry.passed == (1u << next.width) - 1;
      }
    }
    entry.last = next;
    if (!entry.hasTaken)
      return {};
    error = PhObjectExpressions::write(object, target, *value);
    if (const auto set = PhObjectExpressions::read(object, target.property))
      entry.set = target.of(*set);
    return error;
  }

  std::string foresee(PhObject &object, const Target &target,
                      const Value &value) {
    std::string error;
    const PropertyKey key{&object, target.property};
    const auto known = would.find(key);
    const auto base = known != would.end()
                          ? std::optional(known->second)
                          : PhObjectExpressions::read(object, key.second);
    if (base)
      if (const auto fitted =
              PhObjectExpressions::fit(object, target, *base, value, error))
        would[key] = *fitted;
    return error;
  }
};

void PhLinkEdit::apply(PhObject *object) const {
  const Target target(key);
  if (object && !cannotBeSet(*object, target))
    PhObjectExpressions::assign(*object, target, value);
  if (object)
    if (const auto now = PhObjectExpressions::read(*object, target.property))
      receipt->took = target.of(*now);
  receipt->arrived.store(true, std::memory_order_release);
}

PhExpressionRunner::PhExpressionRunner() : _impl(std::make_unique<Impl>()) {}
PhExpressionRunner::~PhExpressionRunner() = default;

void PhExpressionRunner::start(const Objects &objects) {
  _impl->time = 0.0;
  _impl->deltaTime = 0.0;
  _impl->frame = 0;
  _impl->playing = true;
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
  if (!_impl->refresh(objects, true))
    return;
  // One that was out of the scene as it stopped, and is back.
  for (PhObject *object : _impl->found)
    PhObjectExpressions::letGo(*object);
  _impl->run(false);
}

bool PhExpressionRunner::show(const Objects &objects) {
  _impl->time = 0.0;
  _impl->deltaTime = 0.0;
  _impl->frame = 0;
  std::vector<PhRef<PhObject>> before;
  before.reserve(_impl->bindings.size());
  for (const Binding &binding : _impl->bindings)
    before.push_back(binding.object);
  const bool any = _impl->refresh(objects);
  _impl->hasChanged = false;
  for (const PhRef<PhObject> &each : before)
    if (PhObject *object = each.get();
        object && std::ranges::find(_impl->found, object) == _impl->found.end())
      PhObjectExpressions::letGo(*object);
  if (!any)
    return false;
  _impl->isShowing = true;
  _impl->run(true);
  _impl->isShowing = false;
  return _impl->hasChanged;
}

bool PhExpressionRunner::settle(const Objects &objects, bool ifOthersChanged) {
  if (ifOthersChanged) {
    if (!PhObjectExpressions::any() || !_impl->othersChanged()) {
      _impl->scenes.clear();
      _impl->haveScenes = false;
      return false;
    }
  } else if (!_impl->refresh(objects, true)) {
    return false;
  }
  const bool any = _impl->settle(ifOthersChanged);
  _impl->lookedAll();
  return any;
}

std::vector<PhLinkEdit> PhExpressionRunner::takeEdits() {
  return std::exchange(_impl->edits, {});
}

void PhExpressionRunner::stop() {
  // A scene that puts itself back as it was does so on this end of a link too,
  // and that is nothing for the other end to follow.
  _impl->forget();
  for (Binding &binding : _impl->bindings)
    if (PhObject *object = binding.object.get())
      PhObjectExpressions::letGo(*object);
  _impl->bindings.clear();
  _impl->found.clear();
  _impl->revision = 0;
  _impl->playing = false;
  _impl->running.clear();
}
