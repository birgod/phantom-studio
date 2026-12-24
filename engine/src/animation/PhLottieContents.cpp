#include "animation/PhLottieContents.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <ranges>
#include <set>
#include <utility>

namespace {

using Kind = PhLottie::Slot::Kind;

// More are no use to anybody; ThorVG stops at as many.
constexpr size_t kMostSlots = 2000;
constexpr size_t kMostMarkers = 10000;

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

// As a person reads it and types it: a line ends in \n.
std::string shownText(std::string text) {
  std::ranges::replace(text, '\r', '\n');
  std::ranges::replace(text, '\3', '\n');
  return text;
}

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
                                   double duration, const KindOf &kindOf) {
  const bool slots = json.find("\"sid\"") != std::string_view::npos,
             markers = json.find("\"cm\"") != std::string_view::npos;
  // Most files have neither, and pictures in them make them large.
  if (!slots && !markers)
    return;
  const PhArchive file = PhArchive::fromJson(json);
  if (slots)
    readSlots(file, kindOf);
  if (markers)
    readMarkers(file, rate, duration);
}

void PhLottieContents::readSlots(const PhArchive &file, const KindOf &kindOf) {
  std::set<std::string> known;
  const auto add = [&](const std::string &name, const PhArchive &property) {
    if (name.empty() || _slots.size() >= kMostSlots || known.contains(name))
      return;
    PhLottie::Slot slot;
    slot.name = name;
    if (!kindOf(name, slot.kind)) {
      known.insert(name);
      return;
    }
    PhArchive text;
    if (slot.kind == Kind::Text) {
      const PhArchive &shown = property["k"][size_t{0}]["s"];
      if (!shown.isObject())
        return;
      slot.value = PhVariant(shownText(shown.value("t", "")));
      text = property;
      // What is set is not worked out by an expression, nor open again.
      text.remove("x");
      text.remove("sid");
    } else {
      const PhArchive &value = firstOf(property);
      std::vector<double> numbers(countOf(slot.kind), 0.0);
      if (slot.kind == Kind::Color)
        numbers[3] = 1.0;
      if (value.isNumber())
        numbers.front() = value.asDouble();
      // The fourth of a colour does nothing.
      for (size_t i = 0; i < std::min(value.size(), numbers.size()) && i < 3;
           ++i)
        if (value[i].isNumber())
          numbers[i] = value[i].asDouble();
      slot.value = valueOf(numbers);
    }
    known.insert(name);
    _slots.push_back(std::move(slot));
    _texts.push_back(std::move(text));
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

std::string PhLottieContents::slotJson(
    const std::map<std::string, PhVariant> &values) const {
  PhArchive all = PhArchive::object();
  for (size_t i = 0; i < _slots.size(); ++i) {
    const PhLottie::Slot &slot = _slots[i];
    const auto given = values.find(slot.name);
    if (given == values.end() || !given->second.isValid() ||
        given->second.isNull())
      continue;
    PhArchive property;
    if (slot.kind == Kind::Text) {
      if (!given->second.isString())
        continue;
      std::string text = given->second.toString();
      std::ranges::replace(text, '\n', '\r');
      property = _texts[i];
      for (PhArchive &key : property["k"].elements())
        if (key["s"].isObject())
          key["s"]["t"] = PhArchive(text);
    } else {
      std::vector<double> numbers(countOf(slot.kind));
      putNumbers(slot.value, numbers);
      putNumbers(given->second, numbers);
      const double most = slot.kind == Kind::Color     ? 1.0
                          : slot.kind == Kind::Percent ? 100.0
                                                       : 1e6;
      const double least =
          slot.kind == Kind::Color || slot.kind == Kind::Percent ? 0.0 : -most;
      for (double &number : numbers)
        number = std::clamp(number, least, most);
      property["k"] = numbers.size() == 1 ? PhArchive(numbers.front())
                                          : PhArchive::arrayOf(numbers);
    }
    all[slot.name] = PhArchive::object({{"p", std::move(property)}});
  }
  return all.empty() ? std::string() : all.toJson();
}
