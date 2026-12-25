#include "animation/PhLottieContents.hpp"

#include "animation/PhLottieValue.hpp"
#include "core/PhGradient.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <utility>

namespace {

using Kind = PhLottie::Slot::Kind;
using Use = PhLottieContents::Use;
using Numbers = std::vector<double>;

// More are no use to anybody; ThorVG stops at as many.
constexpr size_t kMostSlots = 2000;
constexpr size_t kMostMarkers = 10000;
constexpr size_t kMostKeys = 10000;
constexpr size_t kMostStops = 256;
// Numbers and letters that the rules of a theme may make of themselves: a short
// one repeats what is long elsewhere at each of its keys.
constexpr size_t kMostMade = 1 << 20;
constexpr double kFarthest = 1e6;

size_t countOf(Kind kind) {
  switch (kind) {
  case Kind::Number:
  case Kind::Percent:
    return 1;
  case Kind::Point:
    return 2;
  case Kind::Color:
    return 4;
  case Kind::Text:
  case Kind::Gradient:
  case Kind::Picture:
    break;
  }
  return 0;
}

PhVariant valueOf(const std::vector<double> &numbers) {
  if (numbers.size() == 1)
    return PhVariant(numbers.front());
  return PhVariant(
      std::make_shared<std::vector<PhVariant>>(numbers.begin(), numbers.end()));
}

// Those of `value` that are numbers; the others stay as they are.
void putNumbers(const PhVariant &value, std::vector<double> &numbers) {
  const auto put = [&](size_t at, const PhVariant &number) {
    if (at < numbers.size() && number.isNumeric() &&
        std::isfinite(number.toDouble()))
      numbers[at] = number.toDouble();
  };
  if (const auto list = value.getAs<std::vector<PhVariant>>())
    for (size_t i = 0; i < list->size(); ++i)
      put(i, (*list)[i]);
  else
    put(0, value);
}

// What a property is, or is at first where it moves.
const PhArchive &firstOf(const PhArchive &property) {
  const PhArchive &value = property["k"];
  return value.isArray() && value[size_t{0}].isObject() ? value[size_t{0}]["s"]
                                                        : value;
}

// What is set is within these.
std::pair<double, double> limitsOf(Kind kind) {
  return kind == Kind::Color     ? std::pair{0.0, 1.0}
         : kind == Kind::Percent ? std::pair{0.0, 100.0}
                                 : std::pair{-kFarthest, kFarthest};
}

// As a person reads it and types it: a line ends in \n.
std::string shownText(std::string text) {
  std::ranges::replace(text, '\r', '\n');
  std::ranges::replace(text, '\3', '\n');
  return text;
}

// Its colours and how opaque they are in one; white where it has none.
PhVariant shownGradient(const PhArchive &property) {
  Numbers numbers;
  for (const PhArchive &number : firstOf(property["k"]).elements()) {
    if (numbers.size() >= kMostStops * 6)
      break;
    const double one = number.asDouble();
    numbers.push_back(std::isfinite(one) ? std::clamp(one, 0.0, 1.0) : 0.0);
  }
  const Numbers all = PhLottieValue::stopsOf(
      numbers,
      static_cast<size_t>(std::max<int64_t>(property["p"].asInt(), 0)));
  std::vector<PhGradientStop> stops;
  for (size_t i = 0; i + 5 <= all.size() && stops.size() < kMostStops; i += 5) {
    const auto at = [&](size_t part) {
      return static_cast<float>(all[i + part]);
    };
    stops.push_back({at(0), PhColor(at(1), at(2), at(3), at(4))});
  }
  if (stops.empty())
    stops = {{0.0f, {}}, {1.0f, {}}};
  return PhGradient(std::move(stops)).toPlain();
}

// The value of a slot as it is shown to a person; none if it is no such one.
PhVariant shownOf(Kind kind, const PhArchive &property) {
  if (kind == Kind::Gradient)
    return shownGradient(property);
  if (kind == Kind::Picture)
    return PhVariant(std::string());
  if (kind == Kind::Text) {
    const PhArchive &shown = property["k"][size_t{0}]["s"];
    return shown.isObject() ? PhVariant(shownText(shown.value("t", "")))
                            : PhVariant();
  }
  const PhArchive &value = firstOf(property);
  Numbers numbers(countOf(kind), 0.0);
  if (kind == Kind::Color)
    numbers[3] = 1.0;
  if (value.isNumber())
    numbers.front() = value.asDouble();
  // The fourth of a colour does nothing.
  for (size_t i = 0; i < std::min(value.size(), numbers.size()) && i < 3; ++i)
    if (value[i].isNumber())
      numbers[i] = value[i].asDouble();
  return valueOf(numbers);
}

// ── Themes ───────────────────────────────────────────────────────────────────

// `count` numbers of a rule, which may have more; none if it has not as many.
std::optional<Numbers> numbersOf(const PhArchive &value, size_t count,
                                 std::pair<double, double> limits) {
  Numbers numbers;
  for (size_t i = 0; i < count; ++i) {
    const PhArchive &number = value.isArray() ? value[i] : value;
    if (!number.isNumber() || !std::isfinite(number.asDouble()) ||
        (!value.isArray() && count > 1))
      return std::nullopt;
    numbers.push_back(
        std::clamp(number.asDouble(), limits.first, limits.second));
  }
  return numbers;
}

// Its easing, which a rule has as a Lottie file does.
void ease(const PhArchive &from, PhArchive &key) {
  const auto isNumber = [](const PhArchive &value) {
    return value.isNumber() ||
           (value.isArray() && !value.empty() &&
            std::ranges::all_of(value.elements(), &PhArchive::isNumber));
  };
  for (const auto &[name, to] :
       {std::pair{"inTangent", "i"}, std::pair{"outTangent", "o"}})
    if (const PhArchive &handle = from[name];
        isNumber(handle["x"]) && isNumber(handle["y"]))
      key[to] = PhArchive::object({{"x", handle["x"]}, {"y", handle["y"]}});
  if (from["hold"].asBool())
    key["h"] = PhArchive(1);
}

// The keys of a rule in their order, one at a time.
std::vector<const PhArchive *> keysOf(const PhArchive &rule) {
  std::vector<const PhArchive *> keys;
  if (!rule["keyframes"].isArray())
    return keys;
  for (const PhArchive &key : rule["keyframes"].elements())
    if (key["frame"].isNumber() &&
        std::abs(key["frame"].asDouble()) <= kFarthest &&
        keys.size() < kMostKeys)
      keys.push_back(&key);
  const auto at = [](const PhArchive *key) {
    return (*key)["frame"].asDouble();
  };
  std::ranges::stable_sort(keys, {}, at);
  const auto same = std::ranges::unique(keys, {}, at);
  keys.erase(same.begin(), same.end());
  return keys;
}

// `made` turns a value of the rule into one of the file, or null.
template <typename Made>
PhArchive propertyOf(const PhArchive &rule, const Made &made) {
  PhArchive keys = PhArchive::array();
  for (const PhArchive *each : keysOf(rule)) {
    const PhArchive value = made((*each)["value"]);
    if (value.isNull())
      continue;
    PhArchive key = PhArchive::object({{"t", (*each)["frame"]}});
    key["s"] = value.isArray() ? value : PhArchive::array({value});
    ease(*each, key);
    for (const auto &[name, to] : {std::pair{"valueInTangent", "ti"},
                                   std::pair{"valueOutTangent", "to"}})
      if (const auto tangent =
              numbersOf((*each)[name], 2, {-kFarthest, kFarthest}))
        key[to] = PhArchive::arrayOf(*tangent);
    keys.push(std::move(key));
  }
  if (!keys.empty())
    return PhArchive::object({{"a", 1}, {"k", std::move(keys)}});
  PhArchive value = made(rule["value"]);
  return value.isNull()
             ? value
             : PhArchive::object({{"a", 0}, {"k", std::move(value)}});
}

// Takes `count` times `each` of what is left, or all of it if that is less.
bool take(size_t &left, size_t count, size_t each) {
  if (each != 0 && count > left / each) {
    left = 0;
    return false;
  }
  left -= count * each;
  return true;
}

// Whether a rule of numbers is for such a value.
bool isFor(const std::string &type, Kind kind) {
  return kind == Kind::Color   ? type == "Color"
         : kind == Kind::Point ? type == "Position" || type == "Vector"
                               : type == "Scalar";
}
PhArchive numberProperty(const PhArchive &rule, Kind kind) {
  // The fourth of a colour does nothing.
  const size_t count = kind == Kind::Color ? 3 : countOf(kind);
  return propertyOf(rule, [&](const PhArchive &value) {
    const auto numbers = numbersOf(value, count, limitsOf(kind));
    return !numbers     ? PhArchive()
           : count == 1 ? PhArchive(numbers->front())
                        : PhArchive::arrayOf(*numbers);
  });
}

struct Stops {
  std::vector<Numbers> all; // where, and four of the colour

  bool isClear() const {
    return std::ranges::any_of(
        all, [](const Numbers &stop) { return stop[4] < 1.0; });
  }
  // First all the colours, then how opaque they are, if anything is clear.
  PhArchive numbers(bool isClear) const {
    Numbers made;
    for (const Numbers &stop : all)
      made.insert(made.end(), stop.begin(), stop.begin() + 4);
    if (isClear)
      for (const Numbers &stop : all)
        made.insert(made.end(), {stop[0], stop[4]});
    return PhArchive::arrayOf(made);
  }
};
Stops stopsOf(const PhArchive &value) {
  Stops stops;
  if (!value.isArray())
    return stops;
  for (const PhArchive &each : value.elements()) {
    const auto at = numbersOf(each["offset"], 1, {0.0, 1.0});
    const PhArchive &color = each["color"];
    auto parts = numbersOf(color, color.size() > 3 ? 4 : 3, {0.0, 1.0});
    if (!at || !parts || stops.all.size() >= kMostStops)
      continue;
    parts->resize(4, 1.0);
    parts->insert(parts->begin(), at->front());
    stops.all.push_back(std::move(*parts));
  }
  std::ranges::stable_sort(stops.all, {},
                           [](const Numbers &stop) { return stop.front(); });
  return stops;
}
// A file has one number of stops for all keys.
PhArchive gradientProperty(const PhArchive &rule, size_t &left) {
  size_t count = 0;
  bool isClear = false;
  const auto look = [&](const PhArchive &value) {
    const Stops stops = stopsOf(value);
    count = std::max(count, stops.all.size());
    isClear |= stops.isClear();
  };
  look(rule["value"]);
  const auto keys = keysOf(rule);
  for (const PhArchive *key : keys)
    look((*key)["value"]);
  if (!take(left, keys.size() + 1, count * (isClear ? 6 : 4)))
    return {};
  PhArchive property = propertyOf(rule, [&](const PhArchive &value) {
    Stops stops = stopsOf(value);
    if (stops.all.empty())
      return PhArchive();
    stops.all.resize(count, Numbers(stops.all.back()));
    return stops.numbers(isClear);
  });
  return property.isNull()
             ? property
             : PhArchive::object({{"p", count}, {"k", std::move(property)}});
}

PhArchive pictureProperty(const PhArchive &rule) {
  const PhArchive &value = rule["value"];
  const std::string source = value.value("src", "");
  const auto size = numbersOf(
      PhArchive::array({value["width"], value["height"]}), 2, {0.0, kFarthest});
  if (source.empty() || !size || source.starts_with("http:") ||
      source.starts_with("https:"))
    return {};
  const bool isInside = source.starts_with("data:");
  return PhArchive::object({{"id", "themed"},
                            {"w", size->at(0)},
                            {"h", size->at(1)},
                            {"u", isInside ? "" : "i/"},
                            {"p", source},
                            {"e", isInside ? 1 : 0}});
}

// The text of the file with what the rule says of it in place of its own.
PhArchive textOf(PhArchive text, const PhArchive &value,
                 const std::map<std::string, std::string> &fonts) {
  const auto number = [&](const char *name, const char *to, double least) {
    if (const auto one = numbersOf(value[name], 1, {least, kFarthest}))
      text[to] = PhArchive(one->front());
  };
  const auto numbers = [&](const char *name, const char *to, size_t count,
                           std::pair<double, double> limits) {
    if (const auto all = numbersOf(value[name], count, limits))
      text[to] = PhArchive::arrayOf(*all);
  };
  const auto oneOf = [&](const char *name, const char *to,
                         std::initializer_list<const char *> words) {
    int64_t i = 0;
    for (const char *word : words) {
      if (value.value(name, "") == word)
        text[to] = PhArchive(i);
      ++i;
    }
  };
  if (value["text"].isString()) {
    std::string said = value["text"].asString();
    std::ranges::replace(said, '\n', '\r');
    text["t"] = PhArchive(std::move(said));
  }
  if (const auto font = fonts.find(value.value("fontName", ""));
      font != fonts.end())
    text["f"] = PhArchive(font->second);
  number("fontSize", "s", 0.0);
  numbers("fillColor", "fc", 3, {0.0, 1.0});
  numbers("strokeColor", "sc", 3, {0.0, 1.0});
  number("strokeWidth", "sw", 0.0);
  if (value["strokeOverFill"].isBool())
    text["of"] = value["strokeOverFill"];
  // In sizes of the letters, where a file has pixels.
  if (const auto lines = numbersOf(value["lineHeight"], 1, {0.0, kFarthest}))
    text["lh"] = PhArchive(lines->front() * text["s"].asDouble());
  number("tracking", "tr", -kFarthest);
  oneOf("justify", "j",
        {"Left", "Right", "Center", "JustifyLastLeft", "JustifyLastRight",
         "JustifyLastCenter", "JustifyLastFull"});
  oneOf("textCaps", "ca", {"Regular", "AllCaps", "SmallCaps"});
  number("baselineShift", "ls", -kFarthest);
  numbers("wrapSize", "sz", 2, {0.0, kFarthest});
  numbers("wrapPosition", "ps", 2, {-kFarthest, kFarthest});
  return text;
}
PhArchive textProperty(const PhArchive &rule, const PhArchive &its,
                       const std::map<std::string, std::string> &fonts,
                       size_t &left) {
  const auto rules = keysOf(rule);
  if (!its["k"].isArray() || (rules.empty() && !rule["value"].isObject()))
    return {};
  // What stands once in the rule is at each key of the file, or the other way
  // round.
  if (!(rules.empty()
            ? take(left, its["k"].size(), rule["value"].toJson().size())
            : take(left, rules.size(), its["k"].toJson().size())))
    return {};
  PhArchive own = its;
  if (rules.empty()) {
    for (PhArchive &key : own["k"].elements())
      if (key["s"].isObject())
        key["s"] = textOf(key["s"], rule["value"], fonts);
    return own;
  }
  const PhArchive text = own["k"][size_t{0}]["s"];
  PhArchive keys = PhArchive::array();
  for (const PhArchive *each : rules)
    keys.push(PhArchive::object({{"s", textOf(text, (*each)["value"], fonts)},
                                 {"t", (*each)["frame"]}}));
  own["k"] = std::move(keys);
  return own;
}

// ── Names ────────────────────────────────────────────────────────────────────

// On one line, as a name is one of a list.
std::string nameOf(std::string name) {
  std::ranges::replace_if(
      name, [](char c) { return static_cast<unsigned char>(c) < 32; }, ' ');
  const size_t from = name.find_first_not_of(' ');
  if (from == std::string::npos)
    return {};
  return name.substr(from, name.find_last_not_of(' ') + 1 - from);
}

} // namespace

PhLottieContents::PhLottieContents(std::string_view json, double rate,
                                   double duration, const UseOf &useOf) {
  const bool slots = json.find("\"sid\"") != std::string_view::npos,
             markers = json.find("\"cm\"") != std::string_view::npos;
  // Most files have neither, and pictures in them make them large.
  if (!slots && !markers)
    return;
  const PhArchive file = PhArchive::fromJson(json);
  if (slots)
    readSlots(file, useOf);
  if (markers)
    readMarkers(file, rate, duration);
}

void PhLottieContents::readSlots(const PhArchive &file, const UseOf &useOf) {
  for (const PhArchive &font : file["fonts"]["list"].elements())
    if (const std::string name = font.value("fName", ""); !name.empty()) {
      _fonts.insert_or_assign(name, name);
      _fonts.try_emplace(font.value("fFamily", ""), name);
    }
  const auto add = [&](const std::string &name, const PhArchive &property) {
    if (name.empty() || _slots.size() >= kMostSlots || _known.contains(name))
      return;
    const Use use = useOf(name);
    PhLottie::Slot slot;
    slot.name = name;
    switch (use) {
    case Use::Number:
      slot.kind = Kind::Number;
      break;
    case Use::Percent:
      slot.kind = Kind::Percent;
      break;
    case Use::Point:
      slot.kind = Kind::Point;
      break;
    case Use::Color:
      slot.kind = Kind::Color;
      break;
    case Use::Text:
      slot.kind = Kind::Text;
      break;
    case Use::Gradient:
      slot.kind = Kind::Gradient;
      break;
    case Use::Picture:
      slot.kind = Kind::Picture;
      break;
    case Use::None:
      _known.emplace(name, Known{use});
      return;
    }
    slot.value = shownOf(slot.kind, property);
    if (!slot.value.isValid())
      return;
    PhArchive other;
    if (use == Use::Text) {
      other = property;
      // What is set is not worked out by an expression, nor open again.
      other.remove("x");
      other.remove("sid");
    } else if (use == Use::Picture) {
      other = PhArchive::object({{"w", property["w"]}, {"h", property["h"]}});
    }
    _known.emplace(name, Known{use, _slots.size()});
    _slots.push_back(std::move(slot));
    _others.push_back(std::move(other));
  };

  // Those that have their value in the list of them, in its order.
  if (const PhArchive &listed = file["slots"]; listed.isObject())
    for (const auto &[name, slot] : listed.members())
      if (slot["p"].isObject())
        add(name, slot["p"]);
  // The others have it where they are used. Not by calls in calls: how deep a
  // file goes is up to it.
  std::vector<const PhArchive *> left{&file};
  while (!left.empty()) {
    const PhArchive &at = *left.back();
    left.pop_back();
    if (at.isObject()) {
      if (const PhArchive &name = at["sid"]; name.isString())
        add(name.asString(), at);
      // Of a gradient it may be on the numbers, beside how many stops they are.
      if (const PhArchive &name = at["k"]["sid"];
          name.isString() && at["p"].isNumber())
        add(name.asString(), at);
      for (const auto &[key, member] : at.members() | std::views::reverse)
        if ((member.isObject() || member.isArray()) &&
            !(&at == &file && key == "slots"))
          left.push_back(&member);
    } else {
      for (const PhArchive &element : at.elements() | std::views::reverse)
        if (element.isObject() || element.isArray())
          left.push_back(&element);
    }
  }
}

void PhLottieContents::readMarkers(const PhArchive &file, double rate,
                                   double duration) {
  const PhArchive &listed = file["markers"];
  if (!listed.isArray() || !(rate > 0.0) || !(duration > 0.0))
    return;
  const double from = file["ip"].asDouble();
  struct Read {
    std::string name;
    double start, end; // in seconds
  };
  std::vector<Read> read;
  for (const PhArchive &marker : listed.elements()) {
    std::string name = nameOf(marker.value("cm", ""));
    const double start = (marker["tm"].asDouble() - from) / rate,
                 length = marker["dr"].asDouble() / rate;
    if (name.empty() || !std::isfinite(start) || !std::isfinite(length) ||
        start >= duration || read.size() >= kMostMarkers)
      continue;
    read.push_back({std::move(name), start, start + std::max(length, 0.0)});
  }
  std::ranges::stable_sort(read, {}, &Read::start);
  std::set<std::string> known;
  for (size_t i = 0; i < read.size(); ++i) {
    auto &[name, start, end] = read[i];
    // One that is only a moment goes on until the next.
    if (end <= start) {
      const auto next = std::ranges::upper_bound(read, start, {}, &Read::start);
      end = next == read.end() ? duration : next->start;
    }
    start = std::max(start, 0.0);
    end = std::min(end, duration);
    if (end > start && known.insert(name).second)
      _markers.push_back({std::move(name), start, end - start});
  }
}

PhArchive PhLottieContents::themed(const PhArchive &rules,
                                   const std::string &animation) const {
  PhArchive all = PhArchive::object();
  if (_known.empty() || !rules["rules"].isArray())
    return all;
  std::map<std::string, PhArchive> made;
  size_t left = kMostMade;
  // The last rule for a value is the one that counts.
  for (const PhArchive &rule : std::views::reverse(rules["rules"].elements())) {
    if (left == 0)
      break;
    const std::string name = rule.value("id", ""),
                      type = rule.value("type", "");
    const auto known = _known.find(name);
    if (known == _known.end() || made.contains(name))
      continue;
    const Use use = known->second.use;
    if (const PhArchive &only = rule["animations"];
        only.isArray() &&
        std::ranges::none_of(only.elements(), [&](const PhArchive &each) {
          return each.asString() == animation;
        }))
      continue;
    PhArchive property;
    if (use == Use::Gradient) {
      if (type == "Gradient")
        property = gradientProperty(rule, left);
    } else if (use == Use::Picture) {
      if (type == "Image")
        property = pictureProperty(rule);
    } else if (use != Use::None) {
      const Kind kind = _slots[known->second.slot].kind;
      if (kind == Kind::Text) {
        if (type == "Text")
          property =
              textProperty(rule, _others[known->second.slot], _fonts, left);
      } else if (isFor(type, kind)) {
        property = numberProperty(rule, kind);
      }
    }
    if (!property.isNull())
      made.emplace(name, std::move(property));
  }
  for (auto &[name, property] : made)
    all.members().emplace_back(name,
                               PhArchive::object({{"p", std::move(property)}}));
  return all;
}

std::vector<PhLottie::Slot>
PhLottieContents::openValues(const PhArchive &theme) const {
  std::vector<PhLottie::Slot> slots = _slots;
  for (PhLottie::Slot &slot : slots)
    if (const PhArchive &property = theme[slot.name]["p"]; property.isObject())
      if (PhVariant value = shownOf(slot.kind, property); value.isValid())
        slot.value = std::move(value);
  return slots;
}

PhArchive PhLottieContents::gradientOf(const PhVariant &value) {
  const auto gradient = PhGradient::fromPlain(value);
  if (!gradient)
    return {};
  Stops stops;
  for (const PhGradientStop &stop :
       gradient->stops() | std::views::take(kMostStops)) {
    Numbers one{stop.position, stop.color.r, stop.color.g, stop.color.b,
                stop.color.a};
    for (double &number : one)
      number = std::clamp(number, 0.0, 1.0);
    stops.all.push_back(std::move(one));
  }
  return PhArchive::object(
      {{"p", stops.all.size()},
       {"k",
        PhArchive::object({{"a", 0}, {"k", stops.numbers(stops.isClear())}})}});
}

PhArchive
PhLottieContents::pictures(const std::map<std::string, Picture> &given,
                           const PhArchive &theme) const {
  PhArchive all = PhArchive::object();
  for (size_t i = 0; i < _slots.size(); ++i) {
    if (_slots[i].kind != Kind::Picture)
      continue;
    const std::string &name = _slots[i].name;
    const PhArchive &themed = theme[name]["p"];
    const auto at = given.find(name);
    if (at == given.end()) {
      if (themed.isObject())
        all[name] = theme[name];
      continue;
    }
    const auto size =
        numbersOf(themed.isObject()
                      ? PhArchive::array({themed["w"], themed["h"]})
                      : PhArchive::array({_others[i]["w"], _others[i]["h"]}),
                  2, {0.0, kFarthest});
    const bool isSized = size && (*size)[0] > 0.0 && (*size)[1] > 0.0;
    all[name] = PhArchive::object(
        {{"p",
          PhArchive::object({{"id", "set"},
                             {"w", isSized ? (*size)[0] : at->second.width},
                             {"h", isSized ? (*size)[1] : at->second.height},
                             {"u", ""},
                             {"p", at->second.path},
                             {"e", 0}})}});
  }
  return all;
}

std::string
PhLottieContents::slotJson(const std::map<std::string, PhVariant> &values,
                           const PhArchive &theme,
                           const PhArchive &pictures) const {
  PhArchive all = theme.isObject() ? theme : PhArchive::object();
  if (pictures.isObject())
    for (const auto &[name, picture] : pictures.members())
      all[name] = picture;
  for (size_t i = 0; i < _slots.size(); ++i) {
    const PhLottie::Slot &slot = _slots[i];
    const auto given = values.find(slot.name);
    if (slot.kind == Kind::Picture || given == values.end() ||
        !given->second.isValid() || given->second.isNull())
      continue;
    const PhArchive &themed = theme[slot.name]["p"];
    PhArchive property;
    if (slot.kind == Kind::Gradient) {
      property = gradientOf(given->second);
      if (property.isNull())
        continue;
    } else if (slot.kind == Kind::Text) {
      if (!given->second.isString())
        continue;
      std::string text = given->second.toString();
      std::ranges::replace(text, '\n', '\r');
      property = themed.isObject() ? themed : _others[i];
      for (PhArchive &key : property["k"].elements())
        if (key["s"].isObject())
          key["s"]["t"] = PhArchive(text);
    } else {
      Numbers numbers(countOf(slot.kind));
      putNumbers(slot.value, numbers);
      if (themed.isObject())
        putNumbers(shownOf(slot.kind, themed), numbers);
      putNumbers(given->second, numbers);
      const auto [least, most] = limitsOf(slot.kind);
      for (double &number : numbers)
        number = std::clamp(number, least, most);
      property["k"] = numbers.size() == 1 ? PhArchive(numbers.front())
                                          : PhArchive::arrayOf(numbers);
    }
    all[slot.name] = PhArchive::object({{"p", std::move(property)}});
  }
  return all.empty() ? std::string() : all.toJson();
}
