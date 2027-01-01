#include "output/PhVariations.hpp"

#include "audio/dsp/PhAudioChance.hpp"
#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

namespace {
using Numbers = std::vector<double>;

// Where `text` has `what` outside quotes and brackets.
size_t findOutside(std::string_view text, std::string_view what,
                   size_t from = 0) {
  bool inQuotes = false;
  int depth = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (i >= from && !inQuotes && depth == 0 &&
        text.substr(i, what.size()) == what)
      return i;
    if (c == '"' && (i == 0 || text[i - 1] != '\\'))
      inQuotes = !inQuotes;
    else if (!inQuotes && (c == '[' || c == '{'))
      ++depth;
    else if (!inQuotes && (c == ']' || c == '}') && depth > 0)
      --depth;
  }
  return std::string_view::npos;
}

std::optional<double> numberFrom(std::string_view text) {
  text = PhString::trim(text);
  double value = 0.0;
  if (text.empty() || PhString::parseDouble(text, value) != text.size() ||
      !std::isfinite(value))
    return std::nullopt;
  return value;
}

// "3", or "[1, 0, 0]".
std::optional<Numbers> numbersFrom(std::string_view text) {
  text = PhString::trim(text);
  if (const auto one = numberFrom(text))
    return Numbers{*one};
  if (text.size() < 2 || text.front() != '[' || text.back() != ']')
    return std::nullopt;
  Numbers numbers;
  for (const std::string_view each :
       PhString::split(text.substr(1, text.size() - 2), ',', true)) {
    const auto number = numberFrom(each);
    if (!number)
      return std::nullopt;
    numbers.push_back(*number);
  }
  // A list of one is not the number in it.
  return numbers.size() > 1 ? std::optional(std::move(numbers)) : std::nullopt;
}

// Short enough to read: nobody means the last digits of a third.
std::string textOf(const Numbers &numbers) {
  std::string text;
  for (const double number : numbers)
    text += (text.empty() ? "" : ", ") +
            std::format("{:.6g}", number == 0.0 ? 0.0 : number);
  return numbers.size() == 1 ? text : "[" + text + "]";
}

Numbers between(const Numbers &from, const Numbers &to, double part) {
  Numbers made(from.size());
  for (size_t i = 0; i < from.size(); ++i)
    made[i] = from[i] + (to[i] - from[i]) * part;
  return made;
}

// One of the values between the commas: one or more that are said, or anything
// from one to another.
struct Choice {
  std::vector<std::string> said;
  Numbers from;
  Numbers to;

  bool isAnything() const { return said.empty(); }
};

// `error` is set for a range that cannot be one.
Choice choiceFrom(std::string_view text, std::string &error) {
  text = PhString::trim(text);
  const Choice asItIs{{std::string(text)}, {}, {}};
  const size_t dots = findOutside(text, "..");
  if (dots == std::string_view::npos)
    return asItIs;
  const auto from = numbersFrom(text.substr(0, dots));
  std::string_view rest = PhString::trim(text.substr(dots + 2));
  // What follows the second number, or the list.
  double unused = 0.0;
  size_t end = rest.starts_with('[') ? rest.find(']') + 1
                                     : PhString::parseDouble(rest, unused);
  end = std::min(end, rest.size());
  const auto to = numbersFrom(rest.substr(0, end));
  // A path has dots too.
  if (!from || !to)
    return asItIs;
  if (from->size() != to->size()) {
    error = std::format("{} goes from {} numbers to {}", text, from->size(),
                        to->size());
    return {};
  }
  rest = PhString::trim(rest.substr(end));
  if (rest.empty())
    return {{}, *from, *to};
  constexpr std::string_view kStep = "step";
  const bool isStep = rest.starts_with(kStep);
  const auto amount = isStep                  ? numberFrom(rest.substr(4))
                      : rest.starts_with('x') ? numberFrom(rest.substr(1))
                                              : std::nullopt;
  const double most = PhVariationSettings::Most;
  if (!amount || *amount <= 0.0 || (isStep && from->size() != 1) ||
      (!isStep && (*amount != std::floor(*amount) || *amount > most))) {
    error = std::format(
        "{} is not understood: say how many, as in 1..10 x 5, or how far "
        "apart, as in 1..10 step 2",
        text);
    return {};
  }
  Choice choice;
  if (isStep) {
    const double length = std::abs(to->front() - from->front());
    // The last is there for all that it is not hit to the last digit.
    const double steps = std::floor(length / *amount + 1e-9);
    if (steps >= most) {
      error = std::format("{} is more than {} values", text,
                          PhVariationSettings::Most);
      return {};
    }
    const double way = to->front() < from->front() ? -*amount : *amount;
    for (int i = 0; i <= static_cast<int>(steps); ++i)
      choice.said.push_back(textOf({from->front() + way * i}));
    return choice;
  }
  const int count = static_cast<int>(*amount);
  for (int i = 0; i < count; ++i)
    choice.said.push_back(textOf(between(
        *from, *to, count > 1 ? static_cast<double>(i) / (count - 1) : 0.0)));
  return choice;
}

struct Line {
  std::string name;
  std::vector<Choice> choices;
  std::vector<std::string> values; // all that are said
};

std::optional<Line> lineFrom(const std::string &text, bool isRandom,
                             std::string &error) {
  const auto named = PhNamedValue::from(text);
  if (!named || named->value.empty()) {
    error = std::format("'{}' is not understood: write it as Lamp.intensity = "
                        "1, 3, 10",
                        text);
    return std::nullopt;
  }
  Line line{named->name, {}, {}};
  for (size_t at = 0; at <= named->value.size();) {
    const size_t comma =
        std::min(findOutside(named->value, ",", at), named->value.size());
    Choice choice = choiceFrom(
        std::string_view(named->value).substr(at, comma - at), error);
    if (!error.empty())
      return std::nullopt;
    at = comma + 1;
    if (choice.isAnything() && !isRandom) {
      error = std::format("{}: say how many of a range, as in {}..{} x 5",
                          line.name, textOf(choice.from), textOf(choice.to));
      return std::nullopt;
    }
    std::ranges::copy(choice.said, std::back_inserter(line.values));
    line.choices.push_back(std::move(choice));
  }
  return line;
}

std::string pickedFrom(const Line &line, PhAudioChance &chance) {
  // Of what is said each is as likely as the others.
  const Choice &choice =
      line.choices[chance.of(static_cast<int>(line.choices.size()))];
  return choice.isAnything()
             ? textOf(between(choice.from, choice.to, chance.part()))
             : choice.said[chance.of(static_cast<int>(choice.said.size()))];
}
} // namespace

std::vector<PhNamedValue> PhVariations::valuesOf(size_t row) const {
  std::vector<PhNamedValue> values;
  for (size_t i = 0; i < names.size(); ++i)
    values.push_back({names[i], rows[row][i]});
  return values;
}

PhVariations phVariations(const PhVariationSettings &settings,
                          std::string &error) {
  error.clear();
  const bool isRandom = settings.mix == PhVariationMix::Random;
  std::vector<Line> lines;
  for (const std::string &text : settings.values) {
    if (PhString::trim(text).empty())
      continue;
    auto line = lineFrom(text, isRandom, error);
    if (!line)
      return {};
    if (std::ranges::find(lines, line->name, &Line::name) != lines.end()) {
      error = line->name + " is there twice: put its values in one line";
      return {};
    }
    lines.push_back(std::move(*line));
  }
  if (lines.empty())
    return {};

  size_t count = 1;
  if (isRandom)
    count = static_cast<size_t>(std::max(1, settings.count));
  else
    for (const Line &line : lines) {
      if (settings.mix == PhVariationMix::Every)
        count *= line.values.size();
      else if (&line == &lines.front())
        count = line.values.size();
      else if (count != line.values.size()) {
        error = std::format("side by side every line needs as many values: {} "
                            "has {}, {} has {}",
                            lines.front().name, count, line.name,
                            line.values.size());
        return {};
      }
      if (count > PhVariationSettings::Most)
        break;
    }
  if (count > PhVariationSettings::Most) {
    error =
        std::format("that is more than {} movies", PhVariationSettings::Most);
    return {};
  }

  PhVariations made;
  for (const Line &line : lines)
    made.names.push_back(line.name);
  for (size_t i = 0; i < count; ++i) {
    std::vector<std::string> row(lines.size());
    size_t rest = i;
    for (size_t at = lines.size(); at-- > 0;) {
      const Line &line = lines[at];
      if (isRandom) {
        // Its own for each line and movie: another line more, or another
        // movie, changes none of the others.
        PhAudioChance chance(static_cast<uint32_t>(settings.seed), at, i);
        row[at] = pickedFrom(line, chance);
      } else if (settings.mix == PhVariationMix::SideBySide)
        row[at] = line.values[i];
      else {
        // The last line changes the fastest.
        row[at] = line.values[rest % line.values.size()];
        rest /= line.values.size();
      }
    }
    made.rows.push_back(std::move(row));
  }
  if (settings.mix == PhVariationMix::Every && lines.size() > 1)
    made.across = static_cast<int>(lines.back().values.size());
  return made;
}

PhVariationFiles::PhVariationFiles(const std::filesystem::path &file) {
  const std::string name = PhFilePath::toUtf8(file.filename());
  // Before the number of a picture, if it is pictures.
  size_t end = name.find('#');
  if (end == std::string::npos)
    end = PhFilePath::toUtf8(file.stem()).size();
  else
    while (end > 0 && (name[end - 1] == '.' || name[end - 1] == '_' ||
                       name[end - 1] == '-'))
      --end;
  _name = name.substr(0, end);
  _rest = name.substr(end);
  _folder = file.parent_path();
  if (!_name.empty() && PhFilePath::toUtf8(_folder.filename()) != _name)
    _folder /= PhFilePath::fromUtf8(_name);
}

std::filesystem::path PhVariationFiles::movie(size_t row) const {
  return _folder /
         PhFilePath::fromUtf8(std::format("{}_{:03}{}", _name, row + 1, _rest));
}
std::filesystem::path PhVariationFiles::table() const {
  return _folder / PhFilePath::fromUtf8(_name + "_values.csv");
}
std::filesystem::path PhVariationFiles::overview() const {
  return _folder / PhFilePath::fromUtf8(_name + "_overview.png");
}
std::filesystem::path PhVariationFiles::still(size_t row) const {
  return _folder / PhFilePath::fromUtf8(
                       std::format(".{}_{:03}.still.png", _name, row + 1));
}

PH_REGISTRATION {
  PhEnum<PhVariationMix>("VariationMix")
      .module("Output")
      .value("Every", PhVariationMix::Every)
      .value("SideBySide", PhVariationMix::SideBySide)
      .value("Random", PhVariationMix::Random);

  PhType<PhVariationSettings>("VariationSettings")
      .module("Output")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "A show to render over and over with other values")
      .property("values", &PhVariationSettings::values)
      .meta(PhMeta::Description,
            "A line for each value that changes: 'Lamp.intensity = 1, 3, 10', "
            "'Lamp.intensity = 1..10 x 5' (five of them), 'Lamp.intensity = "
            "0..10 step 2.5', 'Lamp.color = [1,0,0]..[0,0,1] x 4', or, for "
            "Random, a range alone. The names are those of an expression: "
            "Left/Lamp.position.y, Tree.values[height], Show.brightness of a "
            "Variables asset, Red.baseColor of a material")
      .property("mix", &PhVariationSettings::mix)
      .meta(PhMeta::Description,
            "Every: each value of a line with each of the others. SideBySide: "
            "the first of every line, then the second. Random: `count` of "
            "them by chance")
      .property("count", &PhVariationSettings::count)
      .meta(PhMeta::Description, "How many, of Random")
      .property("seed", &PhVariationSettings::seed)
      .meta(PhMeta::Description, "The same ones again for the same seed")
      .property("atOnce", &PhVariationSettings::atOnce)
      .meta(PhMeta::Description,
            "How many are rendered at the same time (1 to 8): each takes the "
            "memory of a whole show");
}
