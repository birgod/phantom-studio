#include "expression/PhObjectExpressions.hpp"

#include "core/PhColor.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhString.hpp"
#include "expression/PhExpressionNames.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <limits>
#include <sstream>

namespace {

using Value = PhExpressionValue;
using Texts = std::map<std::string, PhVariant>;

std::atomic<size_t> gHolders{0};
std::atomic<uint64_t> gRevision{1};

// A property and the object its getter and setter take.
struct Place {
  PhPropertyInfo *property = nullptr;
  void *at = nullptr;

  Place() = default;
  Place(const PhObject &object, const std::string &name) {
    at = const_cast<PhObject *>(&object);
    if (auto *type = object.typeInfo())
      property = type->resolveProperty(name, at, &at);
  }
  explicit operator bool() const { return property && at; }
  PhVariant get() const { return property->getValue(at); }
};

// The numbers a property holds, when that is what it holds: not the text
// "12", nor the number behind an enum's name.
std::optional<Value> numbersOf(const PhPropertyInfo &property,
                               const PhVariant &value) {
  if (!value.isValid() || value.isNull() || value.isString() ||
      property.enumInfo() || value.getAs<std::vector<PhVariant>>())
    return std::nullopt;
  return Value::from(value);
}

bool isWhole(const PhVariant &value) {
  return value.isNumeric() &&
         value.valueType() != PhVariant::ValueType::FLOAT &&
         value.valueType() != PhVariant::ValueType::DOUBLE;
}

// `numbers` as the kind of value `like` is.
PhVariant valueLike(const PhVariant &like, const Value &numbers) {
  if (like.isBool())
    return PhVariant(numbers.v[0] != 0.0);
  if (isWhole(like)) {
    // Outside what an int64 holds the cast has no answer.
    constexpr double kMost = 9.0e18;
    return PhVariant(static_cast<int64_t>(
        std::llround(std::clamp(numbers.v[0], -kMost, kMost))));
  }
  if (like.getAs<PhColor>())
    return PhVariant(std::make_shared<PhColor>(
        static_cast<float>(numbers.v[0]), static_cast<float>(numbers.v[1]),
        static_cast<float>(numbers.v[2]), static_cast<float>(numbers.v[3])));
  return numbers.toVariant();
}

bool same(const Value &a, const Value &b) {
  return a.width == b.width &&
         std::equal(a.v.begin(), a.v.begin() + a.width, b.v.begin());
}

std::string sizeText(int width) {
  return width == 1 ? std::string("a single number")
                    : std::format("a vector of {}", width);
}

} // namespace

PhObjectExpressions::Target::Target(std::string_view key) {
  const size_t dot = key.rfind('.');
  if (dot != std::string_view::npos && dot + 2 == key.size()) {
    const char part = key.back();
    for (const std::string_view names : {"xyzw", "rgba"})
      if (const size_t at = names.find(part); at != std::string_view::npos) {
        this->part = static_cast<int>(at);
        key = key.substr(0, dot);
        break;
      }
  }
  property = key;
}

Value PhObjectExpressions::Target::of(const Value &all) const {
  if (part < 0)
    return all;
  return Value(all.v[static_cast<size_t>(part)]);
}

namespace {
constexpr std::string_view kLink = "<->";
constexpr std::string_view kMoved = "~>";
constexpr std::string_view kPassed = "|>";
} // namespace

std::pair<std::string_view, std::string_view>
PhObjectExpressions::split(std::string_view text) {
  const auto trim = [&] {
    while (!text.empty() && PhString::isAsciiSpace(text.front()))
      text.remove_prefix(1);
  };
  const std::string_view whole = text;
  trim();
  for (const std::string_view sign : {kLink, kMoved, kPassed})
    if (text.starts_with(sign)) {
      text.remove_prefix(sign.size());
      trim();
      return {sign, text};
    }
  return {{}, whole};
}

PhObjectExpressions::Takeover
PhObjectExpressions::takeoverOf(std::string_view text) {
  const std::string_view sign = split(text).first;
  return sign == kMoved    ? Takeover::Moved
         : sign == kPassed ? Takeover::Passed
                           : Takeover::Jump;
}

std::string PhObjectExpressions::withTakeover(std::string_view text,
                                              Takeover takeover) {
  const std::string_view formula = split(text).second;
  if (takeover == Takeover::Jump)
    return std::string(formula);
  return std::format("{} {}", takeover == Takeover::Moved ? kMoved : kPassed,
                     formula);
}

std::string PhObjectExpressions::link(std::string_view reference) {
  return std::format("{} {}", kLink, reference);
}

std::optional<std::string_view>
PhObjectExpressions::linkedTo(std::string_view text) {
  const auto [sign, rest] = split(text);
  return sign == kLink ? std::optional(rest) : std::nullopt;
}

PhObjectExpressions::~PhObjectExpressions() {
  if (!_entries.empty())
    --gHolders;
}

bool PhObjectExpressions::any() { return gHolders.load() != 0; }
uint64_t PhObjectExpressions::revision() { return gRevision.load(); }

void PhObjectExpressions::changed(size_t before) {
  if (before == 0 && !_entries.empty())
    ++gHolders;
  else if (before != 0 && _entries.empty())
    --gHolders;
  ++gRevision;
}

const PhObjectExpressions::Entries &
PhObjectExpressions::of(const PhObject &object) {
  // Never freed: scenes still open as the process ends are closed by the
  // engine's destructor, which runs after that of a static made later.
  static const auto *none = new Entries;
  return object.expressions() ? object.expressions()->_entries : *none;
}

void PhObjectExpressions::set(PhObject &object, const std::string &key,
                              const std::string &text) {
  auto texts = std::make_shared<Texts>();
  const Target target(key);
  for (const auto &[name, entry] : of(object)) {
    const Target other(name);
    if (other.property != target.property || !(other.parts() & target.parts()))
      (*texts)[name] = PhVariant(entry.text);
  }
  if (!text.empty())
    (*texts)[key] = PhVariant(text);
  setTexts(object, PhVariant(std::move(texts)));
}

PhVariant PhObjectExpressions::texts(const PhObject &object) {
  const Entries &entries = of(object);
  if (entries.empty())
    return {};
  auto texts = std::make_shared<Texts>();
  for (const auto &[key, entry] : entries)
    (*texts)[key] = PhVariant(entry.text);
  return PhVariant(std::move(texts));
}

void PhObjectExpressions::setTexts(PhObject &object, const PhVariant &texts) {
  Entries entries;
  if (const auto given = texts.getAs<Texts>())
    for (const auto &[key, text] : *given) {
      // A file may have a bare number there.
      const std::string written = text.isValid() ? text.toString() : "";
      if (key.empty() || written.empty())
        continue;
      Entry &entry = entries[key];
      entry.text = written;
      entry.link = linkedTo(written).has_value();
      entry.takeover = takeoverOf(written);
      entry.expression = PhExpression(split(written).second);
      entry.error = entry.expression.error();
    }
  PhObjectExpressions *mine = object.expressions();
  if (!mine && entries.empty())
    return;
  std::shared_ptr<PhObjectExpressions> added;
  if (!mine) {
    added = std::make_shared<PhObjectExpressions>();
    mine = added.get();
  }
  for (const auto &[key, entry] : mine->_entries)
    if (!entries.contains(key))
      letGo(object, Target(key));
  // One that stays as it was keeps what it came to.
  for (auto &[key, entry] : entries)
    if (const auto before = mine->_entries.find(key);
        before != mine->_entries.end() && before->second.text == entry.text)
      entry = before->second;
  const size_t before = mine->_entries.size();
  mine->_entries = std::move(entries);
  mine->changed(before);
  if (added)
    object.setExpressions(std::move(added));
  else
    object.setExpressions(mine->shared_from_this());
}

std::string PhObjectExpressions::whyNot(const PhObject &object,
                                        std::string_view key) {
  const Target target(key);
  const Place place(object, target.property);
  if (!place)
    return std::format("There is no property {}", target.property);
  if (place.property->isReadOnly())
    return std::format("{} cannot be set", target.property);
  const auto numbers = numbersOf(*place.property, place.get());
  if (!numbers)
    return "Only a number, a truth value, a vector or a colour can have an "
           "expression";
  if (target.part >= numbers->width || (target.part >= 0 && numbers->width < 2))
    return std::format("{} is {}, and has no .{}", target.property,
                       sizeText(numbers->width), key.back());
  return {};
}

std::optional<Value> PhObjectExpressions::read(const PhObject &object,
                                               const std::string &property) {
  const Place place(object, property);
  return place ? numbersOf(*place.property, place.get()) : std::nullopt;
}

std::optional<Value> PhObjectExpressions::fit(const PhObject &object,
                                              const Target &target, Value base,
                                              const Value &value,
                                              std::string &error) {
  if (target.part >= 0) {
    if (value.width != 1) {
      error = std::format("This takes a single number, and it comes to {}: use "
                          "one part of it, such as .x",
                          sizeText(value.width));
      return std::nullopt;
    }
    base.v[static_cast<size_t>(target.part)] = value.v[0];
    return base;
  }
  const Place place(object, target.property);
  const bool color = place && place.get().getAs<PhColor>();
  if (value.width != 1 && value.width != base.width &&
      !(color && value.width == 3)) {
    error = std::format("This takes {}, and it comes to {}",
                        sizeText(base.width), sizeText(value.width));
    return std::nullopt;
  }
  const int filled = color && value.width != 4 ? 3 : base.width;
  for (int i = 0; i < filled; ++i)
    base.v[static_cast<size_t>(i)] =
        value.v[value.width == 1 ? 0 : static_cast<size_t>(i)];
  return base;
}

void PhObjectExpressions::tell(PhObject &object, const std::string &key,
                               PhVariant result, std::string error) {
  if (PhObjectExpressions *mine = object.expressions())
    if (const auto entry = mine->_entries.find(key);
        entry != mine->_entries.end()) {
      entry->second.result = std::move(result);
      entry->second.error = std::move(error);
    }
}

PhObjectExpressions::Entry *PhObjectExpressions::entry(PhObject &object,
                                                       const std::string &key) {
  PhObjectExpressions *mine = object.expressions();
  if (!mine)
    return nullptr;
  const auto found = mine->_entries.find(key);
  return found == mine->_entries.end() ? nullptr : &found->second;
}

std::string PhObjectExpressions::assign(PhObject &object, const Target &target,
                                        const Value &value) {
  const Place place(object, target.property);
  if (!place)
    return std::format("There is no property {}", target.property);
  const PhVariant current = place.get();
  const auto now = numbersOf(*place.property, current);
  if (!now)
    return "Only a number, a truth value, a vector or a colour can be linked";
  std::string error;
  const auto next = fit(object, target, *now, value, error);
  if (!next)
    return error;
  if (same(*next, *now))
    return {};
  const PhPropertyResult result =
      place.property->trySetValue(place.at, valueLike(current, *next));
  return result.success ? std::string() : result.diagnostic;
}

void PhObjectExpressions::begin(PhObject &object) {
  PhObjectExpressions *mine = object.expressions();
  if (!mine)
    return;
  letGo(object);
  for (auto &[key, entry] : mine->_entries) {
    if (entry.link)
      continue;
    entry.hasTaken = entry.isStill = false;
    entry.set.reset();
    entry.last.reset();
    entry.passed = 0;
    const Target target(key);
    const auto now = read(object, target.property);
    if (!now)
      continue;
    Held &held = mine->_held[target.property];
    held.hand = *now;
    held.parts |= target.parts();
  }
}

std::string PhObjectExpressions::write(PhObject &object, const Target &target,
                                       const Value &value) {
  PhObjectExpressions *mine = object.expressions();
  const Place place(object, target.property);
  if (!mine || !place)
    return std::format("There is no property {}", target.property);
  const PhVariant current = place.get();
  const auto now = numbersOf(*place.property, current);
  if (!now)
    return "Only a number, a truth value, a vector or a colour can have an "
           "expression";

  Held &held = mine->_held[target.property];
  held.hand.width = now->width;
  for (size_t i = 0; i < 4; ++i)
    if (const unsigned part = 1u << i;
        (target.parts() & part) && !(held.parts & part)) {
      held.hand.v[i] = now->v[i];
      held.parts |= part;
    }
  if (!held.wrote) {
    held.savedAs.clear();
    std::istringstream names(place.property->meta(PhMeta::SavedAs));
    for (std::string name; names >> name;)
      if (const Place saved(object, name); saved)
        held.savedAs.push_back({.property = name, .hand = saved.get()});
  }

  // ⚠️ The parts it does not write are as whoever else sets them has them --
  // but taken from what was written, not from what came back, as long as
  // nobody has: angles come back as an equal triple with other numbers in
  // every part.
  const bool ours = held.wrote && same(*now, held.back);
  std::string error;
  const auto next =
      fit(object, target, ours ? held.written : *now, value, error);
  if (!next)
    return error;
  if (ours && same(*next, held.written))
    return {};
  // Told nothing new, it is not set: whoever listens has nothing to do.
  if (!same(*next, *now)) {
    const PhPropertyResult result =
        place.property->trySetValue(place.at, valueLike(current, *next));
    if (!result.success)
      return result.diagnostic;
  }
  held.wrote = true;
  held.written = *next;
  held.back = read(object, target.property).value_or(*next);
  for (Held::Saved &saved : held.savedAs)
    if (const Place at(object, saved.property); at)
      saved.after = at.get();
  return {};
}

void PhObjectExpressions::letGo(PhObject &object, const Target &target) {
  PhObjectExpressions *mine = object.expressions();
  if (!mine)
    return;
  const auto found = mine->_held.find(target.property);
  if (found == mine->_held.end())
    return;
  Held &held = found->second;
  const unsigned parts = held.parts & target.parts();
  const Place place(object, target.property);
  if (held.wrote && parts && place) {
    const PhVariant current = place.get();
    if (const auto now = numbersOf(*place.property, current)) {
      const bool ours = same(*now, held.back);
      Value next = ours ? held.written : *now;
      for (size_t i = 0; i < static_cast<size_t>(now->width); ++i)
        if ((parts & (1u << i)) && now->v[i] == held.back.v[i])
          next.v[i] = held.hand.v[i];
      if (!same(next, *now))
        place.property->trySetValue(place.at, valueLike(current, next));
      held.written = next;
      held.back = read(object, target.property).value_or(next);
      // The very values, not ones worked out from the angles again.
      if (ours && parts == held.parts)
        for (const Held::Saved &saved : held.savedAs)
          if (const Place at(object, saved.property); at)
            at.property->trySetValue(at.at, saved.hand);
    }
  }
  held.parts &= ~target.parts();
  if (!held.parts)
    mine->_held.erase(found);
}

void PhObjectExpressions::letGo(PhObject &object) {
  PhObjectExpressions *mine = object.expressions();
  while (mine && !mine->_held.empty())
    letGo(object, Target(std::string_view(mine->_held.begin()->first)));
}

bool PhObjectExpressions::isDriving(const PhObject &object,
                                    std::string_view key) {
  const PhObjectExpressions *mine = object.expressions();
  if (!mine)
    return false;
  const Target target(key);
  unsigned free = 0;
  for (const auto &[name, entry] : mine->_entries) {
    const Target other(name);
    if (other.property != target.property)
      continue;
    if (entry.link && entry.onlyFollows && (other.parts() & target.parts()))
      return true;
    if (entry.takeover != Takeover::Jump)
      free |= other.parts();
  }
  const auto held = mine->_held.find(target.property);
  return held != mine->_held.end() && held->second.wrote &&
         (held->second.parts & target.parts() & ~free);
}

namespace {

// What a file gets for one that is linked: what it gets for the other, which
// may have an expression's value in it just now.
PhVariant linkedValue(const PhObject &object, const PhPropertyInfo &property,
                      PhVariant current) {
  // One not looked at yet may go round in a circle.
  thread_local int depth = 0;
  constexpr int kDeepest = 16;
  if (depth >= kDeepest)
    return current;
  ++depth;
  for (const auto &[key, entry] : PhObjectExpressions::of(object)) {
    const PhExpressionReference *to =
        entry.link ? entry.expression.onlyReference() : nullptr;
    const PhObjectExpressions::Target target(key);
    if (!to || !entry.error.empty() || target.property != property.name())
      continue;
    PhRef<PhObject> named;
    if (to->byId)
      named = PhObjectRegistry::find(to->object);
    else if (to->object == "self")
      named = PhRef<PhObject>(const_cast<PhObject *>(&object));
    if (!named.get() || named.affinity() != object.affinity())
      continue;
    const PhObject *other = phPropertyHolder(*named.get(), *to);
    const Place place = other ? Place(*other, to->property) : Place();
    if (!place)
      continue;
    const PhVariant there = place.get();
    const auto shows = numbersOf(*place.property, there);
    const auto kept = numbersOf(
        *place.property,
        PhObjectExpressions::savedValue(*other, *place.property, there));
    const auto now = numbersOf(property, current);
    if (!shows || !kept || !now || same(*shows, *kept))
      continue;
    std::string error;
    if (const auto fitted = PhObjectExpressions::fit(
            object, target, *now,
            PhObjectExpressions::Target(to->property, to->part()).of(*kept),
            error))
      current = valueLike(current, *fitted);
  }
  --depth;
  return current;
}

} // namespace

PhVariant PhObjectExpressions::savedValue(const PhObject &object,
                                          const PhPropertyInfo &property,
                                          PhVariant current) {
  const PhObjectExpressions *mine = object.expressions();
  if (!mine)
    return current;
  current = linkedValue(object, property, std::move(current));
  if (mine->_held.empty())
    return current;
  if (const auto found = mine->_held.find(property.name());
      found != mine->_held.end() && found->second.wrote) {
    const Held &held = found->second;
    const auto now = numbersOf(property, current);
    if (!now)
      return current;
    Value kept = *now;
    for (size_t i = 0; i < static_cast<size_t>(now->width); ++i)
      if ((held.parts & (1u << i)) && now->v[i] == held.back.v[i])
        kept.v[i] = held.hand.v[i];
    return same(kept, *now) ? current : valueLike(current, kept);
  }
  for (const auto &[name, held] : mine->_held)
    for (const Held::Saved &saved : held.savedAs)
      if (held.wrote && saved.property == property.name() &&
          PhReflectionArchive::valueEquals(current, saved.after))
        return saved.hand;
  return current;
}

void phDeclareExpressionMembers(PhType<PhObject> &type) {
  type.property("expressions", &PhObjectExpressions::texts,
                &PhObjectExpressions::setTexts)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::OmitWhen, "empty")
      .meta(
          PhMeta::Description,
          "The formulas properties are worked out from while the scene "
          "plays, by property: {\"position.x\": \"sin(time * 2)\", "
          "\"scale\": \"@Slider.value * 0.5 + 1\"}. For the objects of a "
          "scene and the nodes of a graph. \"<-> @Slider.value\" links the two "
          "instead: they are one value, whichever of them is changed, also "
          "while nothing plays.");
}
