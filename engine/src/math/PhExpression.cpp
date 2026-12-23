#include "math/PhExpression.hpp"

#include "core/PhColor.hpp"
#include "core/PhString.hpp"
#include "math/PhBits.hpp"
#include "math/PhNoise.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhNumberText.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace {

using Value = PhExpressionValue;

// How deep it may go: reading what is in a bracket is a call inside a call, and
// counts three.
constexpr int kDeepest = 300;

// --- Functions --------------------------------------------------------------

double divide(double a, double b) { return b != 0.0 ? a / b : 0.0; }

double wrap(double a, double b) {
  if (b == 0.0)
    return 0.0;
  const double rest = std::fmod(a, b);
  return rest != 0.0 && (rest < 0.0) != (b < 0.0) ? rest + b : rest;
}

double smoothstep(double from, double to, double x) {
  if (from == to)
    return x < from ? 0.0 : 1.0;
  const double t = std::clamp((x - from) / (to - from), 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
}

enum class Shape {
  Each,  // of each component by itself, a single number going with any width
  Many,  // Each, of the first two, then of that and the next
  Build, // a vector of what it is given
  Whole, // of vectors as they are
};

struct Function {
  std::string_view name;
  std::string_view takes;
  int least;
  int most;
  Shape shape;
  double (*each)(const double *a) = nullptr;
};

constexpr int kAnyNumber = 16;

#define PH_EACH(expression) [](const double *a) -> double { return expression; }
constexpr Function kFunctions[] = {
    {"sin", "x", 1, 1, Shape::Each, PH_EACH(std::sin(a[0]))},
    {"cos", "x", 1, 1, Shape::Each, PH_EACH(std::cos(a[0]))},
    {"tan", "x", 1, 1, Shape::Each, PH_EACH(std::tan(a[0]))},
    {"asin", "x", 1, 1, Shape::Each, PH_EACH(std::asin(a[0]))},
    {"acos", "x", 1, 1, Shape::Each, PH_EACH(std::acos(a[0]))},
    {"atan", "x", 1, 1, Shape::Each, PH_EACH(std::atan(a[0]))},
    {"atan2", "y, x", 2, 2, Shape::Each, PH_EACH(std::atan2(a[0], a[1]))},
    {"sinh", "x", 1, 1, Shape::Each, PH_EACH(std::sinh(a[0]))},
    {"cosh", "x", 1, 1, Shape::Each, PH_EACH(std::cosh(a[0]))},
    {"tanh", "x", 1, 1, Shape::Each, PH_EACH(std::tanh(a[0]))},
    {"asinh", "x", 1, 1, Shape::Each, PH_EACH(std::asinh(a[0]))},
    {"acosh", "x", 1, 1, Shape::Each, PH_EACH(std::acosh(a[0]))},
    {"atanh", "x", 1, 1, Shape::Each, PH_EACH(std::atanh(a[0]))},
    {"radians", "degrees", 1, 1, Shape::Each,
     PH_EACH(a[0] * std::numbers::pi / 180.0)},
    {"degrees", "radians", 1, 1, Shape::Each,
     PH_EACH(a[0] * 180.0 / std::numbers::pi)},
    {"abs", "x", 1, 1, Shape::Each, PH_EACH(std::abs(a[0]))},
    {"sign", "x", 1, 1, Shape::Each,
     PH_EACH(static_cast<double>((a[0] > 0.0) - (a[0] < 0.0)))},
    {"floor", "x", 1, 1, Shape::Each, PH_EACH(std::floor(a[0]))},
    {"ceil", "x", 1, 1, Shape::Each, PH_EACH(std::ceil(a[0]))},
    {"round", "x", 1, 1, Shape::Each, PH_EACH(std::round(a[0]))},
    {"trunc", "x", 1, 1, Shape::Each, PH_EACH(std::trunc(a[0]))},
    {"fract", "x", 1, 1, Shape::Each, PH_EACH(a[0] - std::floor(a[0]))},
    {"sqrt", "x", 1, 1, Shape::Each, PH_EACH(std::sqrt(a[0]))},
    {"exp", "x", 1, 1, Shape::Each, PH_EACH(std::exp(a[0]))},
    {"log", "x", 1, 1, Shape::Each, PH_EACH(std::log(a[0]))},
    {"log2", "x", 1, 1, Shape::Each, PH_EACH(std::log2(a[0]))},
    {"log10", "x", 1, 1, Shape::Each, PH_EACH(std::log10(a[0]))},
    {"pow", "x, power", 2, 2, Shape::Each, PH_EACH(std::pow(a[0], a[1]))},
    {"min", "a, b, ...", 2, kAnyNumber, Shape::Many,
     PH_EACH(std::fmin(a[0], a[1]))},
    {"max", "a, b, ...", 2, kAnyNumber, Shape::Many,
     PH_EACH(std::fmax(a[0], a[1]))},
    {"clamp", "x, min, max", 3, 3, Shape::Each,
     PH_EACH(std::fmin(std::fmax(a[0], a[1]), a[2]))},
    {"saturate", "x", 1, 1, Shape::Each,
     PH_EACH(std::fmin(std::fmax(a[0], 0.0), 1.0))},
    {"lerp", "a, b, t", 3, 3, Shape::Each,
     PH_EACH(a[0] + (a[1] - a[0]) * a[2])},
    {"mix", "a, b, t", 3, 3, Shape::Each, PH_EACH(a[0] + (a[1] - a[0]) * a[2])},
    {"step", "edge, x", 2, 2, Shape::Each, PH_EACH(a[1] < a[0] ? 0.0 : 1.0)},
    {"smoothstep", "from, to, x", 3, 3, Shape::Each,
     PH_EACH(smoothstep(a[0], a[1], a[2]))},
    {"map", "x, inMin, inMax, outMin, outMax", 5, 5, Shape::Each,
     PH_EACH(a[3] + divide(a[0] - a[1], a[2] - a[1]) * (a[4] - a[3]))},
    {"bitand", "a, b, ...", 2, kAnyNumber, Shape::Many,
     PH_EACH(phBitAnd(a[0], a[1]))},
    {"bitor", "a, b, ...", 2, kAnyNumber, Shape::Many,
     PH_EACH(phBitOr(a[0], a[1]))},
    {"bitxor", "a, b, ...", 2, kAnyNumber, Shape::Many,
     PH_EACH(phBitXor(a[0], a[1]))},
    {"bitnot", "x", 1, 1, Shape::Each, PH_EACH(phBitNot(a[0]))},
    {"bitshift", "x, places", 2, 2, Shape::Each,
     PH_EACH(phBitShift(a[0], a[1]))},
    {"xor", "a, b, ...", 2, kAnyNumber, Shape::Many,
     PH_EACH((a[0] != 0.0) != (a[1] != 0.0) ? 1.0 : 0.0)},
    {"random", "seed", 1, 1, Shape::Each, PH_EACH(PhNoise::random(a[0]))},
    {"noise", "x", 1, 1, Shape::Each, PH_EACH(PhNoise::smooth(a[0]))},
    {"vec2", "x, y", 1, 2, Shape::Build},
    {"vec3", "x, y, z", 1, 3, Shape::Build},
    {"vec4", "x, y, z, w", 1, 4, Shape::Build},
    {"length", "v", 1, 1, Shape::Whole},
    {"distance", "a, b", 2, 2, Shape::Whole},
    {"dot", "a, b", 2, 2, Shape::Whole},
    {"cross", "a, b", 2, 2, Shape::Whole},
    {"normalize", "v", 1, 1, Shape::Whole},
};
#undef PH_EACH

const Function *functionNamed(std::string_view name) {
  const auto *found =
      std::ranges::find(kFunctions, name, [](const auto &f) { return f.name; });
  return found == std::end(kFunctions) ? nullptr : found;
}

std::string usageOf(const Function &function) {
  return std::format("{}({})", function.name, function.takes);
}

std::optional<double> constantNamed(std::string_view name) {
  if (name == "pi")
    return std::numbers::pi;
  if (name == "tau")
    return 2.0 * std::numbers::pi;
  return std::nullopt;
}

// --- The program ------------------------------------------------------------

// ⚠️ What it does is kept in the order it is done, on a stack, rather than as
// a tree: a sum of a thousand terms is then a thousand steps, not a call a
// thousand deep.
enum class Do : uint8_t {
  Push, // number
  Give, // given[index]
  Read, // given[names + index]
  Negate,
  Not,
  Add,
  Subtract,
  Multiply,
  Divide,
  Wrap,
  Power,
  Less,
  LessEqual,
  Greater,
  GreaterEqual,
  Equal,
  NotEqual,
  And,
  Or,
  Choose, // condition, then, else
  Pick,   // components `index`, two bits each, `count` of them
  Call,   // kFunctions[index] of `count` values

  // Of an expression with functions of its own, whose calls are not made in
  // vain: `index` is the step to go on at.
  Ask,     // function `index` of whoever evaluates it, of `count` values
  Drop,    // the last value
  Unless,  // drops the last value, and goes there when it was 0
  Skip,    // drops nothing, and goes there
  AndThen, // goes there with a 0 when the last value is one
  OrElse,  // and with a 1 when it is not
};

struct Step {
  Do what = Do::Push;
  int index = 0;
  int count = 0;
  Value number;
};

// --- Reading ----------------------------------------------------------------

struct Unreadable {
  std::string why;
};

// A letter of any script, so a pin can have a name in the person's own.
bool startsName(char c) {
  return PhString::isAsciiAlpha(c) || c == '_' ||
         static_cast<unsigned char>(c) >= 0x80;
}
bool inName(char c) { return startsName(c) || PhString::isAsciiDigit(c); }

// The full-width sign or space an input method leaves behind, which looks like
// the plain one and would be taken for a letter; 0 when there is none here.
size_t fullWidthAt(std::string_view text) {
  if (text.size() < 3)
    return 0;
  const auto at = [&](size_t i) { return static_cast<unsigned char>(text[i]); };
  const bool space = at(0) == 0xe3 && at(1) == 0x80 && at(2) == 0x80;
  const bool sign = at(0) == 0xef && ((at(1) == 0xbc && at(2) >= 0x81) ||
                                      (at(1) == 0xbd && at(2) <= 0x9e));
  return space || sign ? 3 : 0;
}

class Reader {
public:
  Reader(std::string_view text, std::vector<Step> &steps,
         std::vector<std::string> &names,
         std::vector<PhExpressionReference> &references,
         std::span<const PhExpressionFunction> own)
      : _text(text), _steps(steps), _names(names), _references(references),
        _own(own) {}

  void read() {
    next();
    if (_token.empty())
      throw Unreadable{"There is nothing here yet: write a formula, such as "
                       "sin(time) * 0.5"};
    choice();
    while (_token == ";") {
      if (_own.empty())
        throw Unreadable{notMeant(_token)};
      next();
      if (_token.empty()) // the last may have one too
        break;
      emit(Do::Drop);
      choice();
    }
    if (_token == ")")
      throw Unreadable{"There is a ) with no ( before it"};
    if (_token == ",")
      throw Unreadable{"Only a function takes several values: for a vector, "
                       "write vec2(a, b)"};
    if (!_token.empty())
      throw Unreadable{std::format("An operator is missing before {}", _token)};
  }

private:
  std::string_view _text;
  size_t _at = 0;
  std::string_view _token; // empty at the end
  std::vector<Step> &_steps;
  std::vector<std::string> &_names;
  std::vector<PhExpressionReference> &_references;
  std::span<const PhExpressionFunction> _own;
  int _depth = 0;

  struct Deeper {
    int &depth;
    explicit Deeper(int &d) : depth(d) {
      if (++depth > kDeepest)
        throw Unreadable{"There are too many brackets inside one another"};
    }
    ~Deeper() { --depth; }
  };

  void next() {
    while (_at < _text.size() && PhString::isAsciiSpace(_text[_at]))
      ++_at;
    const std::string_view rest = _text.substr(_at);
    size_t length = 0;
    if (!rest.empty())
      length = lengthOf(rest);
    _token = rest.substr(0, length);
    _at += length;
  }

  static size_t lengthOf(std::string_view rest) {
    if (const size_t wide = fullWidthAt(rest))
      throw Unreadable{std::format("\"{}\" is a full-width character: write it "
                                   "in half width",
                                   rest.substr(0, wide))};
    const char c = rest[0];
    const auto digit = [&](size_t i) {
      return i < rest.size() && PhString::isAsciiDigit(rest[i]);
    };
    if (digit(0) || (c == '.' && digit(1))) {
      size_t end = 0;
      while (digit(end))
        ++end;
      if (end < rest.size() && rest[end] == '.')
        for (++end; digit(end);)
          ++end;
      if (end < rest.size() && (rest[end] == 'e' || rest[end] == 'E')) {
        const bool sign = end + 1 < rest.size() &&
                          (rest[end + 1] == '-' || rest[end + 1] == '+');
        if (digit(end + 1 + (sign ? 1 : 0)))
          for (end += sign ? 2 : 1; digit(end);)
            ++end;
      }
      return end;
    }
    if (startsName(c))
      return nameLength(rest);
    // Which object, all of it one token: "Front Light" is not two names there.
    if (c == '@')
      return objectLength(rest);
    if (rest.starts_with("<<") || rest.starts_with(">>"))
      throw Unreadable{"Write bitshift(x, places), which goes down when places "
                       "is below 0"};
    for (const std::string_view two :
         {"**", "<=", ">=", "==", "!=", "&&", "||"})
      if (rest.starts_with(two))
        return 2;
    if (std::string_view("+-*/%<>!?:(),.;").find(c) != std::string_view::npos)
      return 1;
    if (c == '^')
      throw Unreadable{"Write a power as x ** 2, or pow(x, 2), and of the "
                       "bits, bitxor(a, b)"};
    if (c == '=')
      throw Unreadable{"Write == to compare: an expression sets nothing"};
    if (c == '&' || c == '|')
      throw Unreadable{std::format("Write {}{}, or of the bits, {}(a, b)", c, c,
                                   c == '&' ? "bitand" : "bitor")};
    if (c == '~')
      throw Unreadable{"Write bitnot(x)"};
    throw Unreadable{notMeant(rest.substr(0, 1))};
  }

  static std::string notMeant(std::string_view sign) {
    return std::format("\"{}\" means nothing in an expression", sign);
  }

  static size_t nameLength(std::string_view rest) {
    size_t end = 0;
    while (end < rest.size() && inName(rest[end]) &&
           !fullWidthAt(rest.substr(end)))
      ++end;
    return end;
  }

  // Of a name in quotes or without, with what is around it; 0 for none.
  static size_t quotedLength(std::string_view rest) {
    if (!rest.starts_with('"'))
      return nameLength(rest);
    const size_t end = rest.find('"', 1);
    if (end == std::string_view::npos)
      throw Unreadable{"A \" is not closed"};
    return end + 1;
  }

  static size_t objectLength(std::string_view rest) {
    constexpr std::string_view kNoName =
        "After @ comes the name of an object: @Slider.value, or "
        "@\"Front Light\".intensity";
    size_t end = 1;
    if (rest.substr(end).starts_with('[')) {
      const size_t close = rest.find(']');
      if (close == std::string_view::npos || close == end + 1)
        throw Unreadable{std::string(kNoName)};
      return close + 1;
    }
    for (;;) {
      const size_t name = quotedLength(rest.substr(end));
      if (name == 0)
        throw Unreadable{std::string(kNoName)};
      end += name;
      if (!rest.substr(end).starts_with('/'))
        break;
      ++end;
    }
    if (rest.substr(end).starts_with('#')) {
      const size_t type = nameLength(rest.substr(end + 1));
      if (type == 0)
        throw Unreadable{"After # comes the type of a component: "
                         "@Lamp#LightComponent3d.intensity"};
      end += 1 + type;
    }
    return end;
  }

  bool take(std::string_view token) {
    if (_token != token)
      return false;
    next();
    return true;
  }

  void expect(std::string_view token, std::string_view why) {
    if (!take(token))
      throw Unreadable{std::string(why)};
  }

  void emit(Do what, int index = 0, int count = 0) {
    _steps.push_back({.what = what, .index = index, .count = count});
  }

  // A step to somewhere further on, and where that is once it is known.
  size_t leave(Do what) {
    emit(what);
    return _steps.size() - 1;
  }
  void arrive(size_t step) {
    _steps[step].index = static_cast<int>(_steps.size());
  }

  void choice() {
    const Deeper deeper(_depth);
    either();
    if (!take("?"))
      return;
    constexpr std::string_view kHalf = "A ? needs a : after it: a ? b : c";
    if (_own.empty()) {
      choice();
      expect(":", kHalf);
      choice();
      emit(Do::Choose);
      return;
    }
    const size_t unless = leave(Do::Unless);
    choice();
    expect(":", kHalf);
    const size_t skip = leave(Do::Skip);
    arrive(unless);
    choice();
    arrive(skip);
  }

  void either() {
    both();
    while (_token == "||" || _token == "or") {
      next();
      const auto otherwise =
          _own.empty() ? std::nullopt : std::optional(leave(Do::OrElse));
      both();
      emit(Do::Or);
      if (otherwise)
        arrive(*otherwise);
    }
  }

  void both() {
    negated();
    while (_token == "&&" || _token == "and") {
      next();
      const auto then =
          _own.empty() ? std::nullopt : std::optional(leave(Do::AndThen));
      negated();
      emit(Do::And);
      if (then)
        arrive(*then);
    }
  }

  // The word binds looser than a comparison, and the sign tighter: "not a < b"
  // is of the whole of it.
  void negated() {
    const Deeper deeper(_depth);
    if (take("not")) {
      negated();
      emit(Do::Not);
      return;
    }
    comparison();
  }

  static std::optional<Do> comparing(std::string_view token) {
    if (token == "<")
      return Do::Less;
    if (token == "<=")
      return Do::LessEqual;
    if (token == ">")
      return Do::Greater;
    if (token == ">=")
      return Do::GreaterEqual;
    if (token == "==")
      return Do::Equal;
    if (token == "!=")
      return Do::NotEqual;
    return std::nullopt;
  }

  void comparison() {
    sum();
    const auto what = comparing(_token);
    if (!what)
      return;
    next();
    sum();
    emit(*what);
    if (comparing(_token))
      throw Unreadable{"Compare two at a time: a < b && b < c"};
  }

  void sum() {
    product();
    while (_token == "+" || _token == "-") {
      const Do what = _token == "+" ? Do::Add : Do::Subtract;
      next();
      product();
      emit(what);
    }
  }

  void product() {
    signedValue();
    while (_token == "*" || _token == "/" || _token == "%") {
      const Do what = _token == "*"   ? Do::Multiply
                      : _token == "/" ? Do::Divide
                                      : Do::Wrap;
      next();
      signedValue();
      emit(what);
    }
  }

  // -x ** 2 is -(x ** 2).
  void signedValue() {
    const Deeper deeper(_depth);
    if (take("-")) {
      signedValue();
      emit(Do::Negate);
    } else if (take("+")) {
      signedValue();
    } else if (take("!")) {
      signedValue();
      emit(Do::Not);
    } else {
      picked();
      if (take("**")) {
        signedValue();
        emit(Do::Power);
      }
    }
  }

  void picked() {
    single();
    parts();
  }

  void parts() {
    while (take(".")) {
      const std::string_view wanted = _token;
      int components = 0;
      if (wanted.empty() || wanted.size() > 4)
        throw Unreadable{notPart(wanted)};
      for (size_t i = 0; i < wanted.size(); ++i) {
        size_t component = std::string_view("xyzw").find(wanted[i]);
        if (component == std::string_view::npos)
          component = std::string_view("rgba").find(wanted[i]);
        if (component == std::string_view::npos)
          throw Unreadable{notPart(wanted)};
        components |= static_cast<int>(component) << (2 * i);
      }
      const int count = static_cast<int>(wanted.size());
      next();
      emit(Do::Pick, components, count);
    }
  }

  static std::string notPart(std::string_view wanted) {
    return wanted.empty()
               ? std::string("After a . comes the part of a vector: .x .y .z "
                             ".w, or .r .g .b .a")
               : std::format(".{} is no part of a vector: those are .x .y .z "
                             ".w, or .r .g .b .a",
                             wanted);
  }

  void single() {
    const std::string_view token = _token;
    if (token.empty())
      throw Unreadable{"The end is missing: something has to follow"};
    if (take("(")) {
      choice();
      expect(")", "A ( is not closed");
      return;
    }
    if (PhString::isAsciiDigit(token[0]) ||
        (token[0] == '.' && token.size() > 1)) {
      double number = 0.0;
      if (!PhNumberText::parseReal(token, number) || !std::isfinite(number))
        throw Unreadable{std::format("{} is not a number it can hold", token)};
      next();
      _steps.push_back({.number = number});
      return;
    }
    if (token[0] == '@') {
      reference();
      return;
    }
    if (!startsName(token[0]) || token == "and" || token == "or" ||
        token == "not")
      throw Unreadable{std::format("A value is missing before {}", token)};
    next();
    if (_token == "(")
      call(token);
    else
      name(token);
  }

  // @Name.property; what follows that is parts of the property's value.
  void reference() {
    const std::string_view token = _token;
    PhExpressionReference reference;
    reference.at = static_cast<size_t>(token.data() - _text.data());
    reference.length = token.size();
    std::string_view object = token.substr(1);
    if (object.starts_with('[')) {
      reference.byId = true;
      reference.object = object.substr(1, object.size() - 2);
    } else {
      bool quoted = false;
      size_t end = 0;
      for (; end < object.size() && (quoted || object[end] != '#'); ++end)
        if (object[end] == '"')
          quoted = !quoted;
        else
          reference.object += object[end];
      if (end < object.size())
        reference.component = object.substr(end + 1);
    }
    next();
    if (!take(".") || _token.empty() || !startsName(_token[0]))
      throw Unreadable{std::format("After {} comes a dot and one of its "
                                   "properties, such as {}.value",
                                   token, token)};
    reference.property = _token;
    next();
    emit(Do::Read, static_cast<int>(_references.size()));
    _references.push_back(std::move(reference));
    const size_t mine = _references.size() - 1;
    const size_t before = _steps.size();
    if (_token == ".")
      parts();
    // The first parts taken of it are what is used of it.
    if (_steps.size() > before) {
      const Step &first = _steps[before];
      _references[mine].parts = 0;
      for (int i = 0; i < first.count; ++i)
        _references[mine].parts |= 1u << ((first.index >> (2 * i)) & 3);
    }
  }

  void call(std::string_view called) {
    const Function *function = functionNamed(called);
    const auto own =
        std::ranges::find(_own, called, &PhExpressionFunction::name);
    if (!function && own == _own.end())
      throw Unreadable{std::format("There is no function {}", called)};
    next();
    int count = 0;
    if (_token != ")")
      do {
        choice();
        ++count;
      } while (take(","));
    expect(")", std::format("{}( is not closed", called));
    if (!function) {
      if (count < own->least || count > own->most)
        throw Unreadable{std::format("{0} takes {0}({1}), and here it is given "
                                     "{2}",
                                     called, own->takes, count)};
      emit(Do::Ask, static_cast<int>(own - _own.begin()), count);
      return;
    }
    if (count < function->least || count > function->most)
      throw Unreadable{std::format("{} takes {}, and here it is given {}",
                                   called, usageOf(*function), count)};
    emit(Do::Call, static_cast<int>(function - std::begin(kFunctions)), count);
  }

  void name(std::string_view called) {
    if (const Function *function = functionNamed(called))
      throw Unreadable{std::format("{} is a function: write {}", called,
                                   usageOf(*function))};
    if (called == "true" || called == "false") {
      Value truth = called == "true" ? 1.0 : 0.0;
      truth.truth = true;
      _steps.push_back({.number = truth});
      return;
    }
    if (const auto constant = constantNamed(called)) {
      _steps.push_back({.number = *constant});
      return;
    }
    auto known = std::ranges::find(_names, called);
    if (known == _names.end())
      known = _names.insert(_names.end(), std::string(called));
    emit(Do::Give, static_cast<int>(known - _names.begin()));
  }
};

// --- Evaluating -------------------------------------------------------------

struct Unfit {
  std::string why;
};

std::string sizeText(int width) {
  return width == 1 ? std::string("a single number")
                    : std::format("a vector of {}", width);
}

int commonWidth(std::span<const Value> values, std::string_view of) {
  int width = 1;
  for (const Value &value : values) {
    if (value.width == 1 || value.width == width)
      continue;
    if (width != 1)
      throw Unfit{std::format("{} is given {} and {}, which do not go together",
                              of, sizeText(width), sizeText(value.width))};
    width = value.width;
  }
  return width;
}

template <typename Of>
Value eachOf(std::span<const Value> values, std::string_view of,
             const Of &work) {
  Value result;
  result.width = commonWidth(values, of);
  std::array<double, 5> a{};
  for (int i = 0; i < result.width; ++i) {
    for (size_t k = 0; k < values.size(); ++k)
      a[k] = values[k].v[values[k].width == 1 ? 0 : static_cast<size_t>(i)];
    result.v[static_cast<size_t>(i)] = work(a.data());
  }
  return result;
}

double one(const Value &value, std::string_view of) {
  if (value.width != 1)
    throw Unfit{std::format("{} takes single numbers, not {}: use one part of "
                            "it, such as .x",
                            of, sizeText(value.width))};
  return value.v[0];
}

Value truthOf(bool is) {
  Value value = is ? 1.0 : 0.0;
  value.truth = true;
  return value;
}

double dotOf(const Value &a, const Value &b, int width) {
  double sum = 0.0;
  for (size_t i = 0; i < static_cast<size_t>(width); ++i)
    sum += a.v[a.width == 1 ? 0 : i] * b.v[b.width == 1 ? 0 : i];
  return sum;
}

double lengthOf(const Value &value) {
  return std::sqrt(dotOf(value, value, value.width));
}

Value callOf(const Function &function, std::span<const Value> given) {
  switch (function.shape) {
  case Shape::Each:
    return eachOf(given, function.name, function.each);
  case Shape::Many: {
    Value result = given[0];
    for (size_t i = 1; i < given.size(); ++i)
      result =
          eachOf(std::array{result, given[i]}, function.name, function.each);
    return result;
  }
  case Shape::Build: {
    Value result;
    result.width = function.most;
    if (given.size() == 1 && given[0].width == 1) {
      std::fill_n(result.v.begin(), result.width, given[0].v[0]);
      return result;
    }
    int filled = 0;
    for (const Value &part : given)
      for (int i = 0; i < part.width; ++i, ++filled)
        if (filled < result.width)
          result.v[static_cast<size_t>(filled)] =
              part.v[static_cast<size_t>(i)];
    if (filled != result.width)
      throw Unfit{std::format("{} is made of {} numbers, and is given {}",
                              function.name, result.width, filled)};
    return result;
  }
  case Shape::Whole:
    break;
  }
  if (function.name == "length")
    return lengthOf(given[0]);
  if (function.name == "normalize") {
    const double length = lengthOf(given[0]);
    return eachOf(given, function.name,
                  [&](const double *a) { return divide(a[0], length); });
  }
  if (function.name == "cross") {
    if (given[0].width != 3 || given[1].width != 3)
      throw Unfit{"cross takes two vectors of 3"};
    const auto &a = given[0].v;
    const auto &b = given[1].v;
    Value result;
    result.width = 3;
    result.v = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                a[0] * b[1] - a[1] * b[0], 0.0};
    return result;
  }
  const int width = commonWidth(given, function.name);
  if (function.name == "dot")
    return dotOf(given[0], given[1], width);
  return lengthOf(eachOf(given, function.name,
                         [](const double *a) { return a[0] - a[1]; }));
}

Value twoOf(Do what, const Value &a, const Value &b) {
  const std::array both{a, b};
  switch (what) {
  case Do::Add:
    return eachOf(both, "+", [](const double *v) { return v[0] + v[1]; });
  case Do::Subtract:
    return eachOf(both, "-", [](const double *v) { return v[0] - v[1]; });
  case Do::Multiply:
    return eachOf(both, "*", [](const double *v) { return v[0] * v[1]; });
  case Do::Divide:
    return eachOf(both, "/",
                  [](const double *v) { return divide(v[0], v[1]); });
  case Do::Wrap:
    return eachOf(both, "%", [](const double *v) { return wrap(v[0], v[1]); });
  case Do::Power:
    return eachOf(both, "**",
                  [](const double *v) { return std::pow(v[0], v[1]); });
  case Do::Less:
    return truthOf(one(a, "<") < one(b, "<"));
  case Do::LessEqual:
    return truthOf(one(a, "<=") <= one(b, "<="));
  case Do::Greater:
    return truthOf(one(a, ">") > one(b, ">"));
  case Do::GreaterEqual:
    return truthOf(one(a, ">=") >= one(b, ">="));
  case Do::Equal:
    return truthOf(one(a, "==") == one(b, "=="));
  case Do::NotEqual:
    return truthOf(one(a, "!=") != one(b, "!="));
  case Do::And: {
    const bool first = one(a, "&&") != 0.0;
    return truthOf(one(b, "&&") != 0.0 && first);
  }
  default: {
    const bool first = one(a, "||") != 0.0;
    return truthOf(one(b, "||") != 0.0 || first);
  }
  }
}

Value pickOf(const Value &from, int components, int count) {
  Value result;
  result.width = count;
  for (int i = 0; i < count; ++i) {
    const int component = (components >> (2 * i)) & 3;
    if (component >= from.width)
      throw Unfit{std::format(".{} is asked of {}", "xyzw"[component],
                              sizeText(from.width))};
    result.v[static_cast<size_t>(i)] = from.v[static_cast<size_t>(component)];
  }
  return result;
}

} // namespace

struct PhExpression::Program {
  std::vector<Step> steps;
  std::vector<std::string> names;
  std::vector<PhExpressionReference> references;
  std::string error;
  bool hasOwn = false; // functions of whoever evaluates it
};

PhExpression::PhExpression() : PhExpression(std::string_view{}) {}

PhExpression::PhExpression(std::string_view text)
    : PhExpression(text, std::span<const PhExpressionFunction>()) {}

PhExpression::PhExpression(std::string_view text,
                           std::span<const PhExpressionFunction> functions) {
  auto program = std::make_shared<Program>();
  program->hasOwn = !functions.empty();
  try {
    Reader(text, program->steps, program->names, program->references, functions)
        .read();
  } catch (const Unreadable &unreadable) {
    program->steps.clear();
    program->names.clear();
    program->references.clear();
    program->error = unreadable.why;
  }
  _program = std::move(program);
}

const std::string &PhExpression::error() const { return _program->error; }

const std::vector<std::string> &PhExpression::names() const {
  return _program->names;
}

const std::vector<PhExpressionReference> &PhExpression::references() const {
  return _program->references;
}

const PhExpressionReference *PhExpression::onlyReference() const {
  const std::vector<Step> &steps = _program->steps;
  if (steps.empty() || steps[0].what != Do::Read || steps.size() > 2)
    return nullptr;
  if (steps.size() == 2 && (steps[1].what != Do::Pick || steps[1].count != 1))
    return nullptr;
  return &_program->references[0];
}

std::optional<PhExpressionValue>
PhExpression::evaluate(std::span<const PhExpressionValue> given,
                       std::string *error) const {
  const auto fail = [&](std::string why) -> std::optional<PhExpressionValue> {
    if (error)
      *error = std::move(why);
    return std::nullopt;
  };
  if (!_program->error.empty())
    return fail(_program->error);
  if (_program->hasOwn)
    return fail("This one is of single numbers only");
  if (given.size() < _program->names.size())
    return fail(
        std::format("There is no value for {}", _program->names[given.size()]));
  if (given.size() < _program->names.size() + _program->references.size())
    return fail("There is no value for the properties it reads");

  std::vector<Value> stack;
  const auto pop = [&] {
    const Value value = stack.back();
    stack.pop_back();
    return value;
  };
  try {
    for (const Step &step : _program->steps) {
      switch (step.what) {
      case Do::Push:
        stack.push_back(step.number);
        break;
      case Do::Give:
        stack.push_back(given[static_cast<size_t>(step.index)]);
        break;
      case Do::Read:
        stack.push_back(
            given[_program->names.size() + static_cast<size_t>(step.index)]);
        break;
      case Do::Negate: {
        const Value value = pop();
        stack.push_back(eachOf(std::span(&value, 1), "-",
                               [](const double *v) { return -v[0]; }));
        break;
      }
      case Do::Not:
        stack.push_back(truthOf(one(pop(), "!") == 0.0));
        break;
      case Do::Choose: {
        const Value otherwise = pop();
        const Value then = pop();
        stack.push_back(one(pop(), "?") != 0.0 ? then : otherwise);
        break;
      }
      case Do::Pick:
        stack.push_back(pickOf(pop(), step.index, step.count));
        break;
      case Do::Call: {
        const size_t first = stack.size() - static_cast<size_t>(step.count);
        const Value result =
            callOf(kFunctions[step.index], std::span(stack).subspan(first));
        stack.resize(first);
        stack.push_back(result);
        break;
      }
      default: {
        const Value b = pop();
        const Value a = pop();
        stack.push_back(twoOf(step.what, a, b));
        break;
      }
      }
    }
  } catch (const Unfit &unfit) {
    return fail(unfit.why);
  }
  if (!stack.back().isFinite())
    return fail("The result is not a number: a root or a logarithm of "
                "something negative, or too large");
  return stack.back();
}

std::optional<size_t> PhExpression::numbersNeeded(std::string *error) const {
  const auto fail = [&](std::string why) -> std::optional<size_t> {
    if (error)
      *error = std::move(why);
    return std::nullopt;
  };
  if (!_program->error.empty())
    return fail(_program->error);
  size_t depth = 0;
  size_t most = 0;
  for (const Step &step : _program->steps) {
    switch (step.what) {
    case Do::Push:
    case Do::Give:
      most = std::max(most, ++depth);
      break;
    case Do::Negate:
    case Do::Not:
    case Do::AndThen:
    case Do::OrElse:
      break;
    case Do::Choose:
      depth -= 2;
      break;
    case Do::Ask:
      depth = depth + 1 - static_cast<size_t>(step.count);
      most = std::max(most, depth);
      break;
    case Do::Read:
      return fail("@ is for the expression of a property: here, write a name "
                  "and wire the value to its pin");
    case Do::Pick:
      return fail("There are only single numbers here, which have no parts");
    case Do::Call: {
      const Function &function = kFunctions[step.index];
      if (function.shape != Shape::Each && function.shape != Shape::Many)
        return fail(std::format("{} is of vectors, and there are only single "
                                "numbers here",
                                function.name));
      depth -= static_cast<size_t>(step.count) - 1;
      break;
    }
    default: // of Skip too: what follows is in place of what it has
      --depth;
      break;
    }
  }
  return most;
}

bool PhExpression::calls(size_t function) const {
  return std::ranges::any_of(_program->steps, [&](const Step &step) {
    return step.what == Do::Ask && step.index == static_cast<int>(function);
  });
}

double PhExpression::evaluateNumbers(const double *given, double *room,
                                     PhExpressionCaller *caller) const {
  double *top = room; // one past the last
  const std::vector<Step> &steps = _program->steps;
  for (size_t at = 0; at < steps.size(); ++at) {
    const Step &step = steps[at];
    // One before it, for the loop's own step.
    const size_t there = static_cast<size_t>(step.index) - 1;
    switch (step.what) {
    case Do::Push:
      *top++ = step.number.v[0];
      continue;
    case Do::Give:
      *top++ = given[step.index];
      continue;
    case Do::Negate:
      top[-1] = -top[-1];
      continue;
    case Do::Not:
      top[-1] = top[-1] == 0.0 ? 1.0 : 0.0;
      continue;
    case Do::Choose:
      top -= 2;
      top[-1] = top[-1] != 0.0 ? top[0] : top[1];
      continue;
    case Do::Ask:
      top -= step.count;
      *top = caller ? caller->call(static_cast<size_t>(step.index), top,
                                   step.count)
                    : 0.0;
      ++top;
      continue;
    case Do::Drop:
      --top;
      continue;
    case Do::Unless:
      if (*--top == 0.0)
        at = there;
      continue;
    case Do::Skip:
      at = there;
      continue;
    case Do::AndThen:
      if (top[-1] == 0.0)
        at = there;
      continue;
    case Do::OrElse:
      if (top[-1] != 0.0) {
        top[-1] = 1.0;
        at = there;
      }
      continue;
    case Do::Read: // numbersNeeded() refuses these two
    case Do::Pick:
      continue;
    case Do::Call: {
      const Function &function = kFunctions[step.index];
      top -= step.count;
      if (function.shape == Shape::Many) {
        for (int i = 1; i < step.count; ++i) {
          const double both[2] = {top[0], top[i]};
          top[0] = function.each(both);
        }
      } else {
        top[0] = function.each(top);
      }
      ++top;
      continue;
    }
    default:
      break;
    }
    --top;
    const double a = top[-1];
    const double b = top[0];
    double &result = top[-1];
    switch (step.what) {
    case Do::Add:
      result = a + b;
      break;
    case Do::Subtract:
      result = a - b;
      break;
    case Do::Multiply:
      result = a * b;
      break;
    case Do::Divide:
      result = divide(a, b);
      break;
    case Do::Wrap:
      result = wrap(a, b);
      break;
    case Do::Power:
      result = std::pow(a, b);
      break;
    case Do::Less:
      result = a < b;
      break;
    case Do::LessEqual:
      result = a <= b;
      break;
    case Do::Greater:
      result = a > b;
      break;
    case Do::GreaterEqual:
      result = a >= b;
      break;
    case Do::Equal:
      result = a == b;
      break;
    case Do::NotEqual:
      result = a != b;
      break;
    case Do::And:
      result = a != 0.0 && b != 0.0;
      break;
    default:
      result = a != 0.0 || b != 0.0;
      break;
    }
  }
  return top > room ? top[-1] : 0.0;
}

std::vector<std::string> PhExpression::functions() {
  std::vector<std::string> usages;
  for (const Function &function : kFunctions)
    usages.push_back(usageOf(function));
  return usages;
}

// --- Values -----------------------------------------------------------------

namespace {
template <typename Vector>
std::optional<Value> fromVector(const PhVariant &value, int width) {
  const auto vector = value.getAs<Vector>();
  if (!vector)
    return std::nullopt;
  Value result;
  result.width = width;
  for (int i = 0; i < width; ++i)
    result.v[static_cast<size_t>(i)] = static_cast<double>((*vector)[i]);
  return result;
}
} // namespace

std::optional<PhExpressionValue>
PhExpressionValue::from(const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return Value(0.0);
  if (value.isBool())
    return truthOf(value.toBool());
  if (value.isNumeric())
    return Value(value.toReal());
  if (value.isString()) {
    // The whole of it, not what it begins with: "3 apples" is no number.
    const std::string text = value.toString();
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
      return std::nullopt;
    const auto last = text.find_last_not_of(" \t\r\n");
    const std::string_view number =
        std::string_view(text).substr(first, last - first + 1);
    double read = 0.0;
    if (PhNumberText::parseReal(number, read) != number.size())
      return std::nullopt;
    return Value(read);
  }
  if (const auto v = fromVector<PhVector2f>(value, 2))
    return v;
  if (const auto v = fromVector<PhVector3f>(value, 3))
    return v;
  if (const auto v = fromVector<PhVector4f>(value, 4))
    return v;
  if (const auto color = value.getAs<PhColor>()) {
    Value result;
    result.width = 4;
    result.v = {color->r, color->g, color->b, color->a};
    return result;
  }
  if (const auto list = value.getAs<std::vector<PhVariant>>()) {
    if (list->empty() || list->size() > 4)
      return std::nullopt;
    Value result;
    result.width = static_cast<int>(list->size());
    for (size_t i = 0; i < list->size(); ++i) {
      if (!(*list)[i].isNumeric())
        return std::nullopt;
      result.v[i] = (*list)[i].toReal();
    }
    return result;
  }
  return std::nullopt;
}

PhVariant PhExpressionValue::toVariant() const {
  const auto f = [this](size_t i) { return static_cast<float>(v[i]); };
  switch (width) {
  case 2:
    return PhVariant(std::make_shared<PhVector2f>(f(0), f(1)));
  case 3:
    return PhVariant(std::make_shared<PhVector3f>(f(0), f(1), f(2)));
  case 4:
    return PhVariant(std::make_shared<PhVector4f>(f(0), f(1), f(2), f(3)));
  default:
    return truth ? PhVariant(v[0] != 0.0) : PhVariant(v[0]);
  }
}

bool PhExpressionValue::isFinite() const {
  return std::all_of(v.begin(), v.begin() + width,
                     [](double x) { return std::isfinite(x); });
}
