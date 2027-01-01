#include "PhShaderCode.hpp"

#include "core/PhString.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

namespace {

struct Token {
  std::string_view text;
  size_t start = 0;
  int line = 1;
  size_t end() const { return start + text.size(); }
};

struct Error {
  int line;
  std::string message;
};

bool isWordStart(char c) { return PhString::isAsciiAlpha(c) || c == '_'; }
bool isWord(char c) { return isWordStart(c) || PhString::isAsciiDigit(c); }
bool isName(const Token &token) { return isWordStart(token.text.front()); }

// Words and signs, without comments; what the preprocessor is told apart.
class Reader {
public:
  explicit Reader(std::string_view code) : _code(code) {}

  std::vector<Token> tokens;
  std::vector<std::string> macros;

  // Whether the code has the word, a macro of it too.
  bool mentions(std::string_view word) const {
    return std::ranges::find(tokens, word, &Token::text) != tokens.end() ||
           std::ranges::find(_told, word) != _told.end();
  }

  void run() {
    bool lineStart = true;
    while (_at < _code.size()) {
      const char c = _code[_at];
      if (c == '\n') {
        lineStart = true;
        step();
      } else if (PhString::isAsciiSpace(c)) {
        step();
      } else if (_code.substr(_at).starts_with("//")) {
        while (_at < _code.size() && _code[_at] != '\n')
          step();
      } else if (_code.substr(_at).starts_with("/*")) {
        skipComment();
      } else if (c == '#' && lineStart) {
        directive();
      } else {
        lineStart = false;
        const size_t start = _at;
        const int line = _line;
        if (c == '"')
          skipText();
        else if (isWord(c))
          while (_at < _code.size() && isWord(_code[_at]))
            step();
        else
          step();
        tokens.push_back({_code.substr(start, _at - start), start, line});
      }
    }
  }

private:
  void step() {
    if (_code[_at++] == '\n')
      ++_line;
  }
  void skipComment() {
    const int line = _line;
    const size_t end = _code.find("*/", _at + 2);
    if (end == std::string_view::npos)
      throw Error{line, "This comment has no end"};
    while (_at < end + 2)
      step();
  }
  void skipText() {
    const int line = _line;
    step();
    while (_at < _code.size() && _code[_at] != '"' && _code[_at] != '\n')
      step();
    if (_at == _code.size() || _code[_at] != '"')
      throw Error{line, "This text has no end"};
    step();
  }
  void directive() {
    const int line = _line;
    const size_t start = _at;
    // On through each line that ends in a backslash.
    while (_at < _code.size() &&
           (_code[_at] != '\n' || _code[_at - 1] == '\\' ||
            (_code[_at - 1] == '\r' && _code[_at - 2] == '\\')))
      step();
    std::string_view told = _code.substr(start + 1, _at - start - 1);
    const auto word = [&told] {
      while (!told.empty() && (told.front() == ' ' || told.front() == '\t'))
        told.remove_prefix(1);
      size_t size = 0;
      while (size < told.size() && isWord(told[size]))
        ++size;
      const std::string found(told.substr(0, size));
      told.remove_prefix(size);
      return found;
    };
    const std::string kind = word();
    // Another file could change with nothing here to show for it, and would not
    // be there on another machine.
    if (kind == "include")
      throw Error{line, "#include has no files to take from here"};
    if (kind == "line")
      throw Error{line, "#line would have the errors in the wrong places"};
    if (kind == "define")
      if (std::string name = word();
          !name.empty() && std::ranges::find(macros, name) == macros.end())
        macros.push_back(std::move(name));
    while (!told.empty())
      if (std::string name = word(); !name.empty())
        _told.push_back(std::move(name));
      else
        told.remove_prefix(1);
  }

  std::string_view _code;
  std::vector<std::string> _told; // the words of what is for the preprocessor
  size_t _at = 0;
  int _line = 1;
};

char closing(const Token &token) {
  switch (token.text.front()) {
  case '(':
    return ')';
  case '[':
    return ']';
  case '{':
    return '}';
  }
  return 0;
}

// The place of what closes the bracket at `open`.
size_t closeOf(const std::vector<Token> &tokens, size_t open) {
  std::vector<size_t> within;
  for (size_t i = open; i < tokens.size(); ++i) {
    const char c = tokens[i].text.front();
    if (closing(tokens[i])) {
      within.push_back(i);
    } else if (c == ')' || c == ']' || c == '}') {
      const Token &opened = tokens[within.back()];
      if (closing(opened) != c)
        throw Error{tokens[i].line,
                    std::format("This {} is for the {} of line {}", c,
                                opened.text, opened.line)};
      within.pop_back();
      if (within.empty())
        return i;
    }
  }
  const Token &opened = tokens[within.back()];
  throw Error{opened.line, std::format("This {} is not closed", opened.text)};
}

constexpr std::array<std::string_view, 8> kTypes = {
    "float", "float2", "float3", "float4", "int", "bool", "Picture", "Texture"};

// What others call it.
std::string_view hlslFor(std::string_view type) {
  constexpr std::pair<std::string_view, std::string_view> kOthers[] = {
      {"vec2", "float2"},  {"vec3", "float3"},       {"vec4", "float4"},
      {"half", "float"},   {"half2", "float2"},      {"half3", "float3"},
      {"half4", "float4"}, {"float1", "float"},      {"double", "float"},
      {"uint", "int"},     {"sampler2D", "Picture"}, {"Texture2D", "Picture"}};
  for (const auto &[other, type_] : kOthers)
    if (other == type)
      return type_;
  return {};
}

void checkType(const Token &type, PhShaderCode::Of of) {
  const bool pictures = of == PhShaderCode::Of::Pixel;
  if (std::ranges::find(kTypes, type.text) != kTypes.end() &&
      (pictures || (type.text != "Picture" && type.text != "Texture")))
    return;
  if (const auto hlsl = hlslFor(type.text);
      !hlsl.empty() && (pictures || hlsl != "Picture"))
    throw Error{type.line,
                std::format("Write {} for {} here", hlsl, type.text)};
  throw Error{
      type.line,
      std::format("A pin cannot be a {}: float, float2, float3, "
                  "float4, int{}",
                  type.text,
                  pictures ? ", bool, Picture or Texture" : " or bool")};
}

// Of the tokens from `begin` up to `end`, which are one argument's.
PhShaderCode::Argument argumentFrom(const std::string &code,
                                    const std::vector<Token> &tokens,
                                    size_t begin, size_t end,
                                    PhShaderCode::Of of) {
  const bool point = of == PhShaderCode::Of::Point;
  PhShaderCode::Argument argument;
  size_t at = begin;
  for (; at < end; ++at) {
    const std::string_view word = tokens[at].text;
    if (point && (word == "out" || word == "inout"))
      throw Error{tokens[at].line, "Only the point goes back out: what is to "
                                   "go on with it can be in its custom"};
    if (word == "out")
      argument.output = true;
    else if (word == "inout")
      throw Error{tokens[at].line, "Take it in as one argument, and give it "
                                   "back as another with out"};
    else if (word != "in" && word != "const")
      break;
  }
  const int line = tokens[std::min(at, tokens.size() - 1)].line;
  if (at + 1 >= end || !isName(tokens[at]) || !isName(tokens[at + 1]))
    throw Error{line, "An argument is a type and a name: float amount"};
  checkType(tokens[at], of);
  argument.type = tokens[at].text;
  argument.name = tokens[at + 1].text;
  argument.line = line;
  if (argument.output && argument.isPicture())
    throw Error{line, "A Picture only goes in: give a float4 back, and wire it "
                      "into a Pass"};
  if (argument.output && argument.isTexture())
    throw Error{line, "A Texture only goes in: give a float4 back"};
  // The node's own properties and pins, which the pin would be taken for.
  constexpr std::string_view kOfPoints[] = {"points", "reset", "count",
                                            "stepRate", "nearbyReach"};
  if (argument.name == "code" ||
      (point && std::ranges::find(kOfPoints, argument.name) !=
                    std::ranges::end(kOfPoints)))
    throw Error{line,
                std::format("An argument cannot be called {}", argument.name)};
  at += 2;
  if (at == end)
    return argument;
  if (tokens[at].text != "=" || argument.output || argument.isPicture() ||
      argument.isTexture() || at + 1 == end)
    throw Error{tokens[at].line,
                std::format("After {} there can be a value (= 0.5) for when "
                            "nothing is wired in, and nothing else",
                            argument.name)};
  const size_t start = tokens[at + 1].start;
  argument.otherwise = code.substr(start, tokens[end - 1].end() - start);
  argument.line = tokens[at + 1].line;
  return argument;
}

// Outside every function there is what holds still: anything else HLSL takes
// for a value the program is to set, and gives it a place of its own in the
// shader, which nothing knows of and which would be nought.
void checkOutside(const std::vector<Token> &tokens, size_t begin, size_t end,
                  char ended) {
  if (begin == end)
    return;
  const std::string_view first = tokens[begin].text;
  if (ended == '{') {
    if (first == "cbuffer" || first == "tbuffer")
      throw Error{tokens[begin].line,
                  "Values come in as arguments of main, not in a cbuffer"};
    return;
  }
  // Of a struct, no value with it: struct { ... } name;
  if (first == "static" || first == "typedef" || first == "using" ||
      ((first == "struct" || first == "enum") && tokens[end - 1].text == "}"))
    return;
  for (size_t i = begin; i < end; ++i) {
    // A function that is written further down.
    if (tokens[i].text == "(")
      return;
    if (tokens[i].text == "=" || tokens[i].text == ":" || tokens[i].text == "[")
      break;
  }
  throw Error{tokens[begin].line,
              "Outside a function a value has to be static const, and what "
              "changes comes in as an argument of main"};
}

// SampleLevel(uv, 0.0) is only the way to sample in a loop.
bool usesLevels(const std::vector<Token> &tokens) {
  for (size_t i = 0; i + 1 < tokens.size(); ++i) {
    if (tokens[i].text != "SampleLevel" || tokens[i + 1].text != "(")
      continue;
    const size_t close = closeOf(tokens, i + 1);
    size_t last = close;
    while (tokens[last].text != "," && last > i + 1)
      --last;
    for (size_t at = last + 1; at < close; ++at)
      if (tokens[at].text.find_first_not_of("0.f") != std::string_view::npos)
        return true;
  }
  return false;
}

constexpr const char *kPointMain = "void main(inout Point p) { ... }";

// The first argument of a point's main, up to `end`.
void checkPoint(const std::vector<Token> &tokens, size_t begin, size_t end) {
  if (end - begin != 3 || tokens[begin].text != "inout" ||
      tokens[begin + 1].text != "Point" || !isName(tokens[begin + 2]))
    throw Error{tokens[begin].line,
                std::format("The first argument is the point: {}", kPointMain)};
}

PhShaderCode understood(const std::string &code, PhShaderCode::Of of) {
  const bool point = of == PhShaderCode::Of::Point;
  Reader reader(code);
  reader.run();
  const std::vector<Token> &tokens = reader.tokens;

  PhShaderCode result;
  result.text = code;
  result.macros = std::move(reader.macros);
  std::optional<std::pair<size_t, size_t>> arguments; // the brackets of main's
  size_t begin = 0; // of what is being said outside the functions
  for (size_t i = 0; i < tokens.size(); ++i) {
    const char c = tokens[i].text.front();
    if (c == ';') {
      checkOutside(tokens, begin, i, c);
      begin = i + 1;
    } else if (c == ')' || c == ']' || c == '}') {
      throw Error{tokens[i].line, std::format("This {} closes nothing", c)};
    } else if (closing(tokens[i])) {
      const size_t close = closeOf(tokens, i);
      if (c == '(' && i > begin + 1 && tokens[i - 1].text == "main" &&
          close + 1 < tokens.size() && tokens[close + 1].text != ";") {
        if (arguments)
          throw Error{tokens[i].line, "There is another main"};
        if (tokens[close + 1].text != "{")
          throw Error{tokens[close + 1].line,
                      "After the arguments of main comes a {"};
        arguments = {i, close};
        const Token &type = tokens[i - 2];
        if (point && type.text != "void")
          throw Error{type.line,
                      std::format("The point goes back by being written to: {}",
                                  kPointMain)};
        if (type.text != "void")
          checkType(type, of);
        if (type.text == "Picture")
          throw Error{type.line, "Give a float4 back, and wire it into a Pass"};
        if (type.text == "Texture")
          throw Error{type.line, "Give a float4 back"};
        result.returns = type.text;
      }
      // Of a function the end; of a struct, or of a list of values, there is
      // still a ; to come.
      if (c == '{') {
        checkOutside(tokens, begin, i, c);
        if (i > begin &&
            (tokens[i - 1].text == ")" || tokens[begin].text == "namespace"))
          begin = close + 1;
      }
      i = close;
    }
  }
  if (begin < tokens.size())
    throw Error{tokens.back().line, "Something is missing at the end: a ;"};
  if (!arguments)
    throw Error{
        1, std::format("Write a main: {}",
                       point ? kPointMain : "float4 main(float2 uv) { ... }")};

  const auto [open, close] = *arguments;
  begin = open + 1;
  bool first = point;
  for (size_t i = begin; i <= close; ++i) {
    if (closing(tokens[i])) {
      i = closeOf(tokens, i);
      continue;
    }
    if (i < close && tokens[i].text != ",")
      continue;
    if (std::exchange(first, false)) {
      checkPoint(tokens, begin, i);
      begin = i + 1;
      if (i == close)
        break;
      continue;
    }
    // main() has none.
    if (!point && i == close && begin == close && result.arguments.empty())
      break;
    // main(void) has none either.
    if (!point && i == close && begin + 1 == close &&
        tokens[begin].text == "void")
      break;
    if (begin == i)
      throw Error{tokens[i].line, "There is an argument missing here"};
    auto argument = argumentFrom(code, tokens, begin, i, of);
    if (std::ranges::find(result.arguments, argument.name,
                          &PhShaderCode::Argument::name) !=
        result.arguments.end())
      throw Error{argument.line,
                  std::format("There is another argument {}", argument.name)};
    if (!argument.otherwise.empty())
      for (size_t at =
               std::ranges::find_if(
                   tokens.begin() + static_cast<ptrdiff_t>(begin), tokens.end(),
                   [](const Token &t) { return t.text == "="; })
                   ->start;
           at < tokens[i - 1].end(); ++at)
        if (result.text[at] != '\n' && result.text[at] != '\r')
          result.text[at] = ' ';
    result.arguments.push_back(std::move(argument));
    begin = i + 1;
  }
  if (!point && result.returns == "void" &&
      std::ranges::none_of(result.arguments, &PhShaderCode::Argument::output))
    throw Error{tokens[open].line,
                "main gives nothing back: return a value, or have an argument "
                "with out"};
  result.usesLevels = usesLevels(tokens);
  result.usesPrevious = reader.mentions("previous");
  result.usesNearby =
      reader.mentions("nearby") || reader.mentions("nearbyReach");
  result.usesClock = reader.mentions("time") || reader.mentions("deltaTime") ||
                     reader.mentions("frame");
  return result;
}

} // namespace

int PhShaderCode::Argument::width() const {
  return type.size() == 6 && type.starts_with("float") ? type.back() - '0' : 1;
}

std::string PhShaderCode::at(int line, const std::string &message) {
  return std::format("Line {}: {}", line, message);
}

PhShaderCode PhShaderCode::read(const std::string &code, Of of) {
  try {
    return understood(code, of);
  } catch (const Error &error) {
    PhShaderCode result;
    result.error = at(error.line, error.message);
    return result;
  }
}
