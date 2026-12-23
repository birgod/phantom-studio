#include "graph/nodes/text/PhTextNodes.hpp"

#include "core/PhCharset.hpp"
#include "core/PhCodePoints.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhListValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <regex>
#include <utility>

namespace {

std::string textOf(const PhGraphNode &node, const char *input) {
  return phValueText(node.findInput(input)->value());
}

void give(PhGraphNode &node, const char *output, PhVariant value) {
  node.findOutput(output)->setValue(std::move(value));
}

std::u32string_view trimmed(std::u32string_view text) {
  while (!text.empty() && phIsSpace(text.front()))
    text.remove_prefix(1);
  while (!text.empty() && phIsSpace(text.back()))
    text.remove_suffix(1);
  return text;
}

// "\n", "\t", "\r" and "\\" as they are typed in one line.
std::string unescaped(const std::string &text) {
  std::string made;
  for (size_t i = 0; i < text.size(); ++i) {
    const char next = i + 1 < text.size() ? text[i + 1] : '\0';
    const char meant = text[i] != '\\' ? '\0'
                       : next == 'n'   ? '\n'
                       : next == 't'   ? '\t'
                       : next == 'r'   ? '\r'
                       : next == '\\'  ? '\\'
                                       : '\0';
    made += meant ? meant : text[i];
    i += meant ? 1 : 0;
  }
  return made;
}

// For std::wregex, to which a character is one wchar_t: one code point where
// that is wide enough, and UTF-16 on Windows.
std::wstring wide(std::string_view text) {
  std::wstring made;
  for (const char32_t point : phCodePoints(text))
    if (sizeof(wchar_t) == 2 && point > 0xFFFF) {
      made += static_cast<wchar_t>(0xD800 + ((point - 0x10000) >> 10));
      made += static_cast<wchar_t>(0xDC00 + ((point - 0x10000) & 0x3FF));
    } else {
      made += static_cast<wchar_t>(point);
    }
  return made;
}

std::u32string pointsOf(std::wstring_view text) {
  std::u32string points;
  for (size_t i = 0; i < text.size(); ++i) {
    const auto unit = static_cast<char32_t>(text[i]);
    if (sizeof(wchar_t) == 2 && unit >= 0xD800 && unit < 0xDC00 &&
        i + 1 < text.size())
      points += 0x10000 + ((unit - 0xD800) << 10) +
                (static_cast<char32_t>(text[++i]) - 0xDC00);
    else
      points += unit;
  }
  return points;
}

std::string narrow(std::wstring_view text) {
  return phFromCodePoints(pointsOf(text));
}

// ⚠️ A standard library may search with one call of a function inside another
// for each character: a text longer than this could take the whole stack.
constexpr size_t kLongestSearched = 20000;

} // namespace

struct PhTextPattern {
  std::wregex expression;
};

// --- Change Text -------------------------------------------------------------

struct PhChangeTextNode::Impl {
  PhTextChange operation = PhTextChange::Uppercase;
};

PhChangeTextNode::PhChangeTextNode() : _impl(std::make_unique<Impl>()) {
  setName("Change Text");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("text", "string");
  addOutput("text", "string");
}

PhChangeTextNode::~PhChangeTextNode() = default;

PhTextChange PhChangeTextNode::operation() const { return _impl->operation; }
void PhChangeTextNode::setOperation(PhTextChange operation) {
  if (_impl->operation == operation)
    return;
  _impl->operation = operation;
  notifyPropertyChanged("operation");
}

void PhChangeTextNode::process() {
  std::u32string text = phCodePoints(textOf(*this, "text"));
  switch (_impl->operation) {
  case PhTextChange::Uppercase:
    std::ranges::transform(text, text.begin(), phUpperCase);
    break;
  case PhTextChange::Lowercase:
    std::ranges::transform(text, text.begin(), phLowerCase);
    break;
  case PhTextChange::Capitalize: {
    bool inWord = false;
    for (char32_t &point : text) {
      if (!inWord)
        point = phUpperCase(point);
      inWord = !phIsSpace(point);
    }
    break;
  }
  case PhTextChange::Trim:
    text = std::u32string(trimmed(text));
    break;
  case PhTextChange::Reverse:
    std::ranges::reverse(text);
    break;
  }
  give(*this, "text", PhVariant(phFromCodePoints(text)));
}

// --- Part of Text ------------------------------------------------------------

PhTextPartNode::PhTextPartNode() {
  setName("Text Part");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("text", "string");
  addInput("start", "number")->setValue(0.0);
  addInput("count", "number");
  addOutput("text", "string");
  addOutput("length", "number");
}

void PhTextPartNode::process() {
  const std::u32string text = phCodePoints(textOf(*this, "text"));
  const double length = static_cast<double>(text.size());
  const auto number = [this](const char *input, double otherwise) {
    const PhVariant &value = findInput(input)->value();
    const double given = value.isNumeric() ? value.toReal() : otherwise;
    return std::isnan(given) ? otherwise : std::floor(given);
  };
  double start = number("start", 0.0);
  if (start < 0.0)
    start += length;
  const double end =
      std::clamp(start + std::max(0.0, number("count", length)), 0.0, length);
  start = std::clamp(start, 0.0, end);
  give(*this, "text",
       PhVariant(phFromCodePoints(std::u32string_view(text).substr(
           static_cast<size_t>(start), static_cast<size_t>(end - start)))));
  give(*this, "length", PhVariant(static_cast<int64_t>(text.size())));
}

// --- Split Text --------------------------------------------------------------

struct PhSplitTextNode::Impl {
  std::string separator = ",";
  bool trim = true;
  bool keepEmpty = true;
};

PhSplitTextNode::PhSplitTextNode() : _impl(std::make_unique<Impl>()) {
  setName("Split Text");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("text", "string");
  addOutput("list", "json");
}

PhSplitTextNode::~PhSplitTextNode() = default;

const std::string &PhSplitTextNode::separator() const {
  return _impl->separator;
}
void PhSplitTextNode::setSeparator(const std::string &separator) {
  if (_impl->separator == separator)
    return;
  _impl->separator = separator;
  notifyPropertyChanged("separator");
}

bool PhSplitTextNode::trim() const { return _impl->trim; }
void PhSplitTextNode::setTrim(bool trim) {
  if (_impl->trim == trim)
    return;
  _impl->trim = trim;
  notifyPropertyChanged("trim");
}

bool PhSplitTextNode::keepEmpty() const { return _impl->keepEmpty; }
void PhSplitTextNode::setKeepEmpty(bool keep) {
  if (_impl->keepEmpty == keep)
    return;
  _impl->keepEmpty = keep;
  notifyPropertyChanged("keepEmpty");
}

void PhSplitTextNode::process() {
  const std::u32string text = phCodePoints(textOf(*this, "text"));
  const std::u32string separator = phCodePoints(unescaped(_impl->separator));
  PhValueList list;
  const auto add = [&](std::u32string_view part) {
    if (_impl->trim)
      part = trimmed(part);
    if (!part.empty() || _impl->keepEmpty)
      list.emplace_back(phFromCodePoints(part));
  };
  if (separator.empty()) {
    for (const char32_t point : text)
      list.emplace_back(phFromCodePoints({&point, 1}));
  } else if (!text.empty()) {
    const std::u32string_view all = text;
    size_t begin = 0;
    for (size_t at; (at = all.find(separator, begin)) != all.npos;
         begin = at + separator.size())
      add(all.substr(begin, at - begin));
    add(all.substr(begin));
  }
  give(*this, "list", phListValue(std::move(list)));
}

// --- Join Text ---------------------------------------------------------------

struct PhJoinTextNode::Impl {
  std::string separator = ", ";
};

PhJoinTextNode::PhJoinTextNode() : _impl(std::make_unique<Impl>()) {
  setName("Join Text");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("list", "any");
  addOutput("text", "string");
}

PhJoinTextNode::~PhJoinTextNode() = default;

const std::string &PhJoinTextNode::separator() const {
  return _impl->separator;
}
void PhJoinTextNode::setSeparator(const std::string &separator) {
  if (_impl->separator == separator)
    return;
  _impl->separator = separator;
  notifyPropertyChanged("separator");
}

void PhJoinTextNode::process() {
  const std::string separator = unescaped(_impl->separator);
  std::string text;
  bool first = true;
  for (const PhVariant &item : phItemsOf(findInput("list")->value())) {
    if (!std::exchange(first, false))
      text += separator;
    text += phValueText(item);
  }
  give(*this, "text", PhVariant(std::move(text)));
}

// --- What searches -----------------------------------------------------------

struct PhTextSearchNode::Impl {
  explicit Impl(PhTextSearchNode *node) : status(node) {}

  std::string find;
  bool regularExpression = false;
  bool ignoreCase = false;
  // Read once for as long as nothing about it changes.
  std::optional<PhTextPattern> pattern;
  std::string error;
  bool read = false;
  PhStatus status;
};

PhTextSearchNode::PhTextSearchNode(const std::string &name)
    : _impl(std::make_unique<Impl>(this)) {
  setName(name);
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("text", "string");
}

PhTextSearchNode::~PhTextSearchNode() = default;

const std::string &PhTextSearchNode::find() const { return _impl->find; }
void PhTextSearchNode::setFind(const std::string &text) {
  if (_impl->find == text)
    return;
  _impl->find = text;
  _impl->read = false;
  notifyPropertyChanged("find");
}

bool PhTextSearchNode::regularExpression() const {
  return _impl->regularExpression;
}
void PhTextSearchNode::setRegularExpression(bool is) {
  if (_impl->regularExpression == is)
    return;
  _impl->regularExpression = is;
  _impl->read = false;
  notifyPropertyChanged("regularExpression");
}

bool PhTextSearchNode::ignoreCase() const { return _impl->ignoreCase; }
void PhTextSearchNode::setIgnoreCase(bool ignore) {
  if (_impl->ignoreCase == ignore)
    return;
  _impl->ignoreCase = ignore;
  _impl->read = false;
  notifyPropertyChanged("ignoreCase");
}

PhDiagnostic PhTextSearchNode::status() const { return _impl->status.get(); }

void PhTextSearchNode::reportSearch(const std::string &problem) {
  if (problem.empty())
    _impl->status.ok("Ready");
  else
    _impl->status.error(problem);
}

const PhTextPattern *PhTextSearchNode::pattern(const std::string &text) {
  if (!std::exchange(_impl->read, true)) {
    _impl->pattern.reset();
    _impl->error.clear();
    std::wstring wanted = wide(_impl->find);
    if (!_impl->regularExpression) {
      // These very characters: what means something in an expression does not.
      std::wstring plain;
      for (const wchar_t c : wanted) {
        if (std::wstring_view(L"^$\\.*+?()[]{}|/").find(c) !=
            std::wstring_view::npos)
          plain += L'\\';
        plain += c;
      }
      wanted = std::move(plain);
    }
    auto flags = std::regex_constants::ECMAScript;
    if (_impl->ignoreCase)
      flags |= std::regex_constants::icase;
    try {
      if (!wanted.empty())
        _impl->pattern = PhTextPattern{std::wregex(wanted, flags)};
      else
        _impl->error = "Nothing to find: write what to look for";
    } catch (const std::regex_error &e) {
      _impl->error =
          std::format("{} is no regular expression: {}", _impl->find, e.what());
    }
  }
  if (_impl->pattern && text.size() > kLongestSearched) {
    reportSearch(std::format("The text is too long to search: {} bytes, and "
                             "{} is the most",
                             text.size(), kLongestSearched));
    return nullptr;
  }
  reportSearch(_impl->error);
  return _impl->pattern ? &*_impl->pattern : nullptr;
}

// --- Find Text ---------------------------------------------------------------

PhFindTextNode::PhFindTextNode() : PhTextSearchNode("Find Text") {
  addOutput("found", "bool");
  addOutput("match", "string");
  addOutput("index", "number");
  addOutput("groups", "json");
  addOutput("all", "json");
}

void PhFindTextNode::process() {
  const std::string text = textOf(*this, "text");
  PhValueList groups;
  PhValueList all;
  int64_t index = -1;
  if (const PhTextPattern *wanted = pattern(text)) {
    const std::wstring searched = wide(text);
    try {
      for (std::wsregex_iterator
               it(searched.begin(), searched.end(), wanted->expression),
           end;
           it != end; ++it) {
        if (index < 0) {
          index = static_cast<int64_t>(
              pointsOf(std::wstring_view(searched).substr(
                           0, static_cast<size_t>(it->position())))
                  .size());
          for (size_t i = 1; i < it->size(); ++i)
            groups.push_back((*it)[i].matched
                                 ? PhVariant(narrow((*it)[i].str()))
                                 : PhVariant(nullptr));
        }
        all.emplace_back(narrow(it->str()));
      }
    } catch (const std::regex_error &) {
      reportSearch("This expression takes too long on this text");
    }
  }
  give(*this, "found", PhVariant(index >= 0));
  give(*this, "match", all.empty() ? PhVariant(std::string()) : all.front());
  give(*this, "index", PhVariant(index));
  give(*this, "groups", phListValue(std::move(groups)));
  give(*this, "all", phListValue(std::move(all)));
}

// --- Replace Text ------------------------------------------------------------

PhReplaceTextNode::PhReplaceTextNode() : PhTextSearchNode("Replace Text") {
  addOutput("text", "string");
  addOutput("count", "number");
}

const std::string &PhReplaceTextNode::replacement() const {
  return _replacement;
}
void PhReplaceTextNode::setReplacement(const std::string &text) {
  if (_replacement == text)
    return;
  _replacement = text;
  notifyPropertyChanged("replacement");
}

void PhReplaceTextNode::process() {
  const std::string text = textOf(*this, "text");
  std::string made = text;
  int64_t count = 0;
  if (const PhTextPattern *wanted = pattern(text)) {
    const std::wstring searched = wide(text);
    const std::wstring replacement = wide(_replacement);
    try {
      std::wstring result;
      size_t after = 0;
      for (std::wsregex_iterator
               it(searched.begin(), searched.end(), wanted->expression),
           end;
           it != end; ++it, ++count) {
        const auto at = static_cast<size_t>(it->position());
        result.append(searched, after, at - after);
        result += regularExpression() ? it->format(replacement) : replacement;
        after = at + static_cast<size_t>(it->length());
      }
      result.append(searched, after);
      made = narrow(result);
    } catch (const std::regex_error &) {
      reportSearch("This expression takes too long on this text");
      made = text;
      count = 0;
    }
  }
  give(*this, "text", PhVariant(std::move(made)));
  give(*this, "count", PhVariant(count));
}

// --- Text as numbers ---------------------------------------------------------

void PhTextCodeNode::setCode(PhTextCode code) {
  if (_code == code)
    return;
  _code = code;
  notifyPropertyChanged("code");
}

PhTextToCodesNode::PhTextToCodesNode() {
  setName("Text to Codes");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("text", "string");
  addOutput("codes", "json");
}

void PhTextToCodesNode::process() {
  const std::string text = textOf(*this, "text");
  PhValueList codes;
  if (code() == PhTextCode::Bytes)
    for (const char byte : text)
      codes.emplace_back(int64_t{static_cast<unsigned char>(byte)});
  else
    for (const char32_t point : phCodePoints(text))
      codes.emplace_back(static_cast<int64_t>(point));
  give(*this, "codes", phListValue(std::move(codes)));
}

PhCodesToTextNode::PhCodesToTextNode() {
  setName("Codes to Text");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("codes", "json");
  addOutput("text", "string");
}

void PhCodesToTextNode::process() {
  std::string bytes;
  std::u32string points;
  for (const PhVariant &item : phItemsOf(findInput("codes")->value())) {
    const double number = item.isNumeric() ? std::floor(item.toReal()) : -1.0;
    if (code() == PhTextCode::Bytes)
      // 0xFF is never in UTF-8.
      bytes += static_cast<char>(static_cast<unsigned char>(
          number >= 0.0 && number <= 255.0 ? number : 255.0));
    else
      points += number >= 0.0 && number <= 0x10FFFF
                    ? static_cast<char32_t>(number)
                    : U'\uFFFD';
  }
  give(*this, "text",
       PhVariant(code() == PhTextCode::Bytes ? phValidUtf8(bytes)
                                             : phFromCodePoints(points)));
}

PH_REGISTRATION {
  PhEnum<PhTextCode>("TextCode")
      .module("Graph")
      .value("Characters", PhTextCode::Characters)
      .value("Bytes", PhTextCode::Bytes);

  PhEnum<PhTextChange>("TextChange")
      .module("Graph")
      .value("Uppercase", PhTextChange::Uppercase)
      .value("Lowercase", PhTextChange::Lowercase)
      .value("Capitalize", PhTextChange::Capitalize)
      .value("Trim", PhTextChange::Trim)
      .value("Reverse", PhTextChange::Reverse);
  PhType<PhChangeTextNode>("ChangeTextNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Text")
      .typeMeta(PhMeta::Label, "Change Text")
      .typeMeta(PhMeta::Description,
                "A text in upper or lower case, with each word capitalized, "
                "without the space around it, or back to front.")
      .property("operation", &PhChangeTextNode::operation,
                &PhChangeTextNode::setOperation);

  PhType<PhTextPartNode>("TextPartNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Text")
      .typeMeta(PhMeta::Label, "Text Part")
      .typeMeta(PhMeta::Description,
                "count characters of a text from start on: 0 is the first, "
                "and one below 0 counts from the end. Without a count, all "
                "that follow. length is that of the whole text.");

  PhType<PhSplitTextNode>("SplitTextNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Text")
      .typeMeta(PhMeta::Label, "Split Text")
      .typeMeta(PhMeta::Description,
                "A text cut into a list of texts at each separator.")
      .property("separator", &PhSplitTextNode::separator,
                &PhSplitTextNode::setSeparator)
      .meta(PhMeta::Description,
            "Where it is cut. \\n is a new line and \\t a tab. Empty, it is "
            "cut into its characters.")
      .property("trim", &PhSplitTextNode::trim, &PhSplitTextNode::setTrim)
      .meta(PhMeta::Description, "Leave out the space around each part.")
      .property("keepEmpty", &PhSplitTextNode::keepEmpty,
                &PhSplitTextNode::setKeepEmpty)
      .meta(PhMeta::Description,
            "Keep the parts with nothing in them, so that each stays in its "
            "place.");

  PhType<PhJoinTextNode>("JoinTextNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Text")
      .typeMeta(PhMeta::Label, "Join Text")
      .typeMeta(PhMeta::Description,
                "The items of a list as one text, a separator between them.")
      .property("separator", &PhJoinTextNode::separator,
                &PhJoinTextNode::setSeparator)
      .meta(PhMeta::Description, "\\n is a new line and \\t a tab.");

  PhType<PhTextSearchNode>("TextSearchNode")
      .module("Graph")
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Text")
      .property("find", &PhTextSearchNode::find, &PhTextSearchNode::setFind)
      .meta(PhMeta::Description, "What to look for.")
      .property("regularExpression", &PhTextSearchNode::regularExpression,
                &PhTextSearchNode::setRegularExpression)
      .meta(PhMeta::Description,
            "Read it as a regular expression, such as (\\d+)-(\\w+), rather "
            "than as these very characters.")
      .property("ignoreCase", &PhTextSearchNode::ignoreCase,
                &PhTextSearchNode::setIgnoreCase)
      .readOnlyProperty("status", &PhTextSearchNode::status)
      .meta(PhMeta::Description, "Whether what is looked for can be read.");

  PhType<PhFindTextNode>("FindTextNode")
      .module("Graph")
      .constructor<>()
      .base<PhTextSearchNode>()
      .typeMeta(PhMeta::Category, "Text")
      .typeMeta(PhMeta::Label, "Find Text")
      .typeMeta(PhMeta::Description,
                "Whether a text has another in it: the first match and its "
                "index (-1 for none), a list of what the brackets of a "
                "regular expression matched in it, and a list of all matches.");

  PhType<PhReplaceTextNode>("ReplaceTextNode")
      .module("Graph")
      .constructor<>()
      .base<PhTextSearchNode>()
      .typeMeta(PhMeta::Category, "Text")
      .typeMeta(PhMeta::Label, "Replace Text")
      .typeMeta(PhMeta::Description,
                "A text with another put in place of each match, and how many "
                "there were.")
      .property("replacement", &PhReplaceTextNode::replacement,
                &PhReplaceTextNode::setReplacement)
      .meta(PhMeta::Description,
            "What to put there. Of a regular expression, $1 is what its first "
            "brackets matched and $& the whole match.");

  PhType<PhTextCodeNode>("TextCodeNode")
      .module("Graph")
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Text")
      .property("code", &PhTextCodeNode::code, &PhTextCodeNode::setCode)
      .meta(PhMeta::Description,
            "Characters is the number each has in Unicode, 65 for A. Bytes is "
            "the text as UTF-8, up to four for each character, as files and "
            "devices have it.");

  PhType<PhTextToCodesNode>("TextToCodesNode")
      .module("Graph")
      .constructor<>()
      .base<PhTextCodeNode>()
      .typeMeta(PhMeta::Category, "Text")
      .typeMeta(PhMeta::Label, "Text to Codes")
      .typeMeta(PhMeta::Description, "A text as a list of numbers.");

  PhType<PhCodesToTextNode>("CodesToTextNode")
      .module("Graph")
      .constructor<>()
      .base<PhTextCodeNode>()
      .typeMeta(PhMeta::Category, "Text")
      .typeMeta(PhMeta::Label, "Codes to Text")
      .typeMeta(PhMeta::Description,
                "The text a list of numbers is. One that is no character "
                "becomes a question mark in a diamond.");
}
