#include "audio/PhMusicalText.hpp"

#include "core/PhString.hpp"

#include <charconv>
#include <cmath>
#include <format>

namespace {

constexpr size_t kMostSteps = 1024;
constexpr size_t kMostNotes = 16; // in a chord

std::string_view trimmed(std::string_view text) {
  const size_t first = text.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos)
    return {};
  return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

// The number `text` begins with, which is taken off it.
std::optional<double> takeNumber(std::string_view &text) {
  double number = 0.0;
  const size_t length = PhString::parseDouble(text, number);
  if (length == 0 || !std::isfinite(number))
    return std::nullopt;
  text.remove_prefix(length);
  return number;
}

std::optional<double> number(std::string_view text) {
  const auto value = takeNumber(text);
  return text.empty() ? value : std::nullopt;
}

} // namespace

std::optional<PhMusicalLength> PhMusicalLength::parse(std::string_view text) {
  text = trimmed(text);
  const auto first = takeNumber(text);
  if (!first || *first <= 0.0)
    return std::nullopt;
  PhMusicalLength length;
  length.amount = *first;
  text = trimmed(text);
  if (text == "bar" || text == "bars") {
    length.unit = Unit::Bars;
    return length;
  }
  if (text == "ms" || text == "s") {
    length.unit = Unit::Seconds;
    if (text == "ms")
      length.amount /= 1000.0;
    return length;
  }
  if (!text.starts_with('/'))
    return std::nullopt;
  text.remove_prefix(1);
  // A whole number: the dot after it says that it is dotted.
  int part = 0;
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), part);
  if (error != std::errc() || part <= 0)
    return std::nullopt;
  text.remove_prefix(static_cast<size_t>(end - text.data()));
  length.amount = *first / part * 4.0;
  if (text.empty())
    return length;
  if (text == "t")
    length.amount *= 2.0 / 3.0;
  else if (text == ".")
    length.amount *= 1.5;
  else
    return std::nullopt;
  return length;
}

std::string PhMusicalLength::options() {
  return "4 bars\n2 bars\n1 bar\n1/2\n1/4\n1/4t\n1/8\n1/8t\n1/8.\n1/16\n1/16t"
         "\n1/32";
}

std::optional<int> phParseNote(std::string_view text) {
  text = trimmed(text);
  if (text.empty())
    return std::nullopt;
  int note = 0;
  const auto whole = [](std::string_view digits) -> std::optional<int> {
    int value = 0;
    const auto [end, error] =
        std::from_chars(digits.data(), digits.data() + digits.size(), value);
    if (error != std::errc() || end != digits.data() + digits.size())
      return std::nullopt;
    return value;
  };
  if (const auto plain = whole(text)) {
    note = *plain;
  } else {
    constexpr int kKeys[] = {9, 11, 0, 2, 4, 5, 7}; // A to G
    const char letter = static_cast<char>(text[0] & ~0x20);
    if (letter < 'A' || letter > 'G')
      return std::nullopt;
    note = kKeys[letter - 'A'];
    text.remove_prefix(1);
    if (text.starts_with('#') || text.starts_with('b')) {
      note += text[0] == '#' ? 1 : -1;
      text.remove_prefix(1);
    }
    const auto octave = whole(text);
    if (!octave || *octave < -1 || *octave > 9)
      return std::nullopt;
    note += (*octave + 1) * 12;
  }
  return note >= 0 && note <= 127 ? std::optional(note) : std::nullopt;
}

std::string phNoteName(int note) {
  constexpr const char *kNames[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                    "F#", "G",  "G#", "A",  "A#", "B"};
  return note >= 0 && note <= 127
             ? std::format("{}{}", kNames[note % 12], note / 12 - 1)
             : std::string();
}

std::optional<std::vector<PhMusicalStep>> phParseSteps(std::string_view text,
                                                       std::string *why) {
  const auto fail = [&](std::string reason) {
    if (why)
      *why = std::move(reason);
    return std::nullopt;
  };
  std::vector<PhMusicalStep> steps;
  size_t sounding = 0; // one past the step a hold makes longer; 0 for none
  while (!(text = trimmed(text)).empty()) {
    const size_t end = std::min(text.find_first_of(" \t\r\n|"), text.size());
    if (end == 0) { // a bar line
      text.remove_prefix(1);
      continue;
    }
    std::string_view word = text.substr(0, end);
    text.remove_prefix(end);
    if (steps.size() == kMostSteps)
      return fail(std::format("There can be {} steps", kMostSteps));

    PhMusicalStep step;
    if (word == "_") {
      if (sounding > 0)
        ++steps[sounding - 1].steps;
      steps.push_back(step);
      continue;
    }
    if (word == ".") {
      sounding = 0;
      steps.push_back(step);
      continue;
    }
    for (const char mark : {'?', ':'}) {
      const size_t at = word.find(mark);
      if (at == std::string_view::npos)
        continue;
      const auto value = number(word.substr(at + 1));
      if (!value || *value < 0.0 || *value > 1.0)
        return fail(
            std::format("After {} comes a number from 0 to 1: {}", mark, word));
      (mark == '?' ? step.chance : step.velocity) = static_cast<float>(*value);
      word = word.substr(0, at);
    }
    for (std::string_view rest = word;;) {
      const size_t plus = std::min(rest.find('+'), rest.size());
      const auto note = phParseNote(rest.substr(0, plus));
      if (!note)
        return fail(std::format("\"{}\" is no note: write C4, F#3 or 60",
                                rest.substr(0, plus)));
      if (step.notes.size() == kMostNotes)
        return fail(std::format("A chord has at most {} notes", kMostNotes));
      step.notes.push_back(*note);
      if (plus == rest.size())
        break;
      rest.remove_prefix(plus + 1);
    }
    steps.push_back(std::move(step));
    sounding = steps.size();
  }
  return steps;
}
