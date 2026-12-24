#include "PhGlslShader.hpp"

#include <core/PhString.hpp>
#include <serialization/PhArchive.hpp>

#include <algorithm>
#include <cstdlib>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace {

using Pass = PhGlslShader::Pass;
using Image = PhGlslShader::Image;
using Value = PhGlslShader::Value;

struct Error {
  std::string message;
};

bool isWordStart(char c) { return PhString::isAsciiAlpha(c) || c == '_'; }
bool isWord(char c) { return isWordStart(c) || PhString::isAsciiDigit(c); }

// Words that mean something else, or nothing, in the GLSL it is compiled as:
// that is later than what these shaders are written in, and pictures are
// numbers in it (PhGlslWriter).
const std::map<std::string_view, std::string_view> &renamed() {
  static const std::map<std::string_view, std::string_view> names = {
      {"main", "phMain"},
      {"gl_FragColor", "phFragColor"},
      {"gl_FragData", "phFragData"},
      {"gl_FragCoord", "phFragCoord"},
      {"gl_Position", "phPosition"},
      {"sampler2D", "int"},
      {"sampler2DRect", "int"},
      {"sampler3D", "int"},
      {"samplerCube", "int"},
      {"texture", "phTexture"},
      {"texture2D", "phTexture"},
      {"textureCube", "phTexture"},
      {"textureLod", "phTextureLod"},
      {"texture2DLod", "phTextureLod"},
      {"texture2DLodEXT", "phTextureLod"},
      {"textureCubeLodEXT", "phTextureLod"},
      {"textureGrad", "phTextureGrad"},
      {"texture2DGradEXT", "phTextureGrad"},
      {"texture2DRect", "phTextureRect"},
      {"textureProj", "phTextureProj"},
      {"texture2DProj", "phTextureProj"},
      {"textureOffset", "phTextureOffset"},
      {"texelFetch", "phTexelFetch"},
      {"textureSize", "phTextureSize"},
      {"dFdy", "phDfdy"},
      // Free to use there, and words of the language here.
      {"sample", "ph_sample"},
      {"sampler", "ph_sampler"},
      {"buffer", "ph_buffer"},
      {"shared", "ph_shared"},
      {"patch", "ph_patch"},
      {"precise", "ph_precise"},
      {"subroutine", "ph_subroutine"},
      {"resource", "ph_resource"},
      {"coherent", "ph_coherent"},
      {"volatile", "ph_volatile"},
      {"restrict", "ph_restrict"},
      {"readonly", "ph_readonly"},
      {"writeonly", "ph_writeonly"},
      {"texture1D", "ph_texture1D"},
      {"texture3D", "ph_texture3D"},
      {"noise1", "ph_noise1"},
      {"noise2", "ph_noise2"},
      {"noise3", "ph_noise3"},
      {"noise4", "ph_noise4"},
  };
  return names;
}

std::string nameInCode(const std::string &name) {
  const auto found = renamed().find(name);
  return found == renamed().end() ? name : std::string(found->second);
}

// Code cut into words, signs and what is between them (spaces and comments), so
// that parts can be changed and every line stays where it was.
struct Token {
  enum class Kind { Word, Number, Sign, Between, Directive };
  Kind kind;
  std::string text;
};

std::vector<Token> tokensOf(std::string_view code) {
  std::vector<Token> tokens;
  size_t at = 0;
  bool lineStart = true;
  const auto take = [&](Token::Kind kind, size_t end) {
    tokens.push_back({kind, std::string(code.substr(at, end - at))});
    at = end;
  };
  while (at < code.size()) {
    const char c = code[at];
    const std::string_view rest = code.substr(at);
    if (PhString::isAsciiSpace(c)) {
      if (c == '\n')
        lineStart = true;
      take(Token::Kind::Between, at + 1);
      continue;
    }
    if (rest.starts_with("//")) {
      take(Token::Kind::Between, std::min(code.find('\n', at), code.size()));
      continue;
    }
    if (rest.starts_with("/*")) {
      const size_t end = code.find("*/", at + 2);
      take(Token::Kind::Between,
           end == std::string_view::npos ? code.size() : end + 2);
      continue;
    }
    if (c == '#' && lineStart) {
      size_t end = at + 1;
      while (end < code.size() && (code[end] == ' ' || code[end] == '\t'))
        ++end;
      while (end < code.size() && isWord(code[end]))
        ++end;
      lineStart = false;
      take(Token::Kind::Directive, end);
      continue;
    }
    lineStart = false;
    size_t end = at + 1;
    if (isWordStart(c)) {
      while (end < code.size() && isWord(code[end]))
        ++end;
      take(Token::Kind::Word, end);
    } else if (PhString::isAsciiDigit(c) ||
               (c == '.' && end < code.size() &&
                PhString::isAsciiDigit(code[end]))) {
      // 1.5e-3 too.
      while (end < code.size() &&
             (isWord(code[end]) || code[end] == '.' ||
              ((code[end] == '-' || code[end] == '+') &&
               (code[end - 1] == 'e' || code[end - 1] == 'E') &&
               !rest.starts_with("0x"))))
        ++end;
      take(Token::Kind::Number, end);
    } else {
      take(Token::Kind::Sign, end);
    }
  }
  return tokens;
}

// Gone, but for its lines.
void blank(std::vector<Token> &tokens, size_t from, size_t to) {
  for (size_t i = from; i < to && i < tokens.size(); ++i) {
    std::string lines(
        static_cast<size_t>(std::ranges::count(tokens[i].text, '\n')), '\n');
    tokens[i] = {Token::Kind::Between, std::move(lines)};
  }
}

size_t nextOf(const std::vector<Token> &tokens, size_t at) {
  while (at < tokens.size() && tokens[at].kind == Token::Kind::Between)
    ++at;
  return at;
}

size_t signFrom(const std::vector<Token> &tokens, size_t at,
                std::string_view sign) {
  while (at < tokens.size() && tokens[at].text != sign)
    ++at;
  return at;
}

std::string directiveOf(const Token &token) {
  size_t at = 1;
  while (at < token.text.size() && !isWordStart(token.text[at]))
    ++at;
  return token.text.substr(at);
}

int widthOf(const std::string &type) {
  return type == "vec2" ? 2 : type == "vec3" ? 3 : type == "vec4" ? 4 : 1;
}

std::string parameterTypeOf(const std::string &type) {
  return type == "bool"   ? "bool"
         : type == "vec2" ? "float2"
         : type == "vec3" ? "float3"
         : type == "vec4" ? "float4"
                          : "float";
}

// Code on its way to what it is compiled as.
class Rewriter {
public:
  explicit Rewriter(std::string_view code) : _tokens(tokensOf(code)) {
    dropDirectives();
    dropPrecisions();
    endFunctions();
  }

  // Declarations of these at the top of the code, for what stands there anyway.
  // The names and the text of a uniform go to `each`; whether it is dropped is
  // what that says.
  void takeUniforms(
      const std::function<bool(const std::string &type, const std::string &name,
                               const std::vector<float> &value)> &each) {
    atTop([&](size_t at) {
      if (_tokens[at].text != "uniform")
        return at + 1;
      const size_t end = signFrom(_tokens, at, ";");
      std::vector<std::string> words;
      std::vector<float> numbers;
      bool given = false;
      float sign = 1.0f;
      for (size_t i = at + 1; i < end; ++i) {
        const Token &token = _tokens[i];
        if (token.text == "=")
          given = true;
        else if (token.text == "-")
          sign = -1.0f;
        else if (given && token.kind == Token::Kind::Number)
          numbers.push_back(std::exchange(sign, 1.0f) *
                            std::strtof(token.text.c_str(), nullptr));
        else if (given && (token.text == "true" || token.text == "false"))
          numbers.push_back(token.text == "true" ? 1.0f : 0.0f);
        else if (!given && token.kind == Token::Kind::Word)
          words.push_back(token.text);
      }
      if (words.size() >= 2) {
        bool all = true;
        for (size_t i = 1; i < words.size(); ++i)
          all = each(words[0], words[i], numbers) && all;
        if (all)
          blank(_tokens, at, end + 1);
      }
      return end + 1;
    });
  }

  // What the vertex shader hands on is plain variables here: it declares them,
  // and the code after it does not again.
  void dropVaryings(bool isVertex) {
    atTop([&](size_t at) {
      const std::string &word = _tokens[at].text;
      const bool handedOn =
          word == "varying" || word == (isVertex ? "out" : "in");
      const bool comesIn = isVertex && (word == "attribute" || word == "in");
      if (!handedOn && !comesIn)
        return at + 1;
      const size_t end = signFrom(_tokens, at, ";");
      if (isVertex && handedOn)
        blank(_tokens, at, at + 1);
      else
        blank(_tokens, at, end + 1);
      return end + 1;
    });
  }

  // The functions it has, each with the type of its first argument.
  std::set<std::pair<std::string, std::string>> functions() {
    std::set<std::pair<std::string, std::string>> found;
    size_t before = _tokens.size();
    atTop([&](size_t at) {
      const size_t next = nextOf(_tokens, at + 1);
      if (_tokens[at].kind == Token::Kind::Word && before < _tokens.size() &&
          _tokens[before].kind == Token::Kind::Word && next < _tokens.size() &&
          _tokens[next].text == "(") {
        size_t type = nextOf(_tokens, next + 1);
        while (type < _tokens.size() &&
               (_tokens[type].text == "in" || _tokens[type].text == "const" ||
                _tokens[type].text == "out" || _tokens[type].text == "inout"))
          type = nextOf(_tokens, type + 1);
        found.emplace(_tokens[at].text,
                      type < _tokens.size() ? _tokens[type].text : "");
      }
      before = at;
      return at + 1;
    });
    return found;
  }

  // Those that are functions of the language, too, for the very same: older
  // versions had fewer, or let one be replaced.
  std::set<std::string> replaced() {
    static const std::set<std::string_view> kBuiltIn = {
        "radians",      "degrees",     "sin",
        "cos",          "tan",         "asin",
        "acos",         "atan",        "sinh",
        "cosh",         "tanh",        "asinh",
        "acosh",        "atanh",       "pow",
        "exp",          "log",         "exp2",
        "log2",         "sqrt",        "abs",
        "inversesqrt",  "sign",        "floor",
        "trunc",        "round",       "roundEven",
        "ceil",         "fract",       "mod",
        "modf",         "min",         "max",
        "clamp",        "mix",         "step",
        "isnan",        "smoothstep",  "isinf",
        "length",       "distance",    "dot",
        "cross",        "normalize",   "reflect",
        "faceforward",  "refract",     "transpose",
        "inverse",      "determinant", "fma",
        "outerProduct", "ldexp",       "matrixCompMult",
        "frexp",        "fwidth",
    };
    std::set<std::string> names;
    for (const auto &[name, type] : functions())
      if (kBuiltIn.contains(name) &&
          (type == "float" || type.starts_with("vec") ||
           type.starts_with("mat")))
        names.insert(name);
    return names;
  }

  void rename(const std::set<std::string> &names, const std::string &prefix) {
    for (Token &token : _tokens)
      if (token.kind == Token::Kind::Word && names.contains(token.text))
        token.text = prefix + token.text;
  }

  // Another name for each of its functions, so that the code after it can have
  // one of the same name.
  void renameFunctions(const std::string &prefix) {
    std::set<std::string> names;
    for (const auto &[name, type] : functions())
      names.insert(name);
    rename(names, prefix);
  }

  // Its macros end with it.
  std::string undefined() const {
    std::string code;
    for (size_t i = 0; i < _tokens.size(); ++i)
      if (_tokens[i].kind == Token::Kind::Directive &&
          directiveOf(_tokens[i]) == "define")
        if (const size_t name = nextOf(_tokens, i + 1); name < _tokens.size())
          code += std::format("#undef {}\n", _tokens[name].text);
    return code;
  }

  bool mentions(std::string_view name) const {
    return std::ranges::any_of(_tokens, [&](const Token &token) {
      return token.kind == Token::Kind::Word && token.text == name;
    });
  }

  std::string code() const {
    std::string code;
    for (const Token &token : _tokens) {
      const auto found = token.kind == Token::Kind::Word
                             ? renamed().find(token.text)
                             : renamed().end();
      code += found != renamed().end() ? found->second
                                       : std::string_view(token.text);
    }
    return code + "\n";
  }

private:
  // Of a version and what it has not, which is not that of these shaders here.
  void dropDirectives() {
    for (size_t i = 0; i < _tokens.size(); ++i) {
      if (_tokens[i].kind != Token::Kind::Directive)
        continue;
      const std::string kind = directiveOf(_tokens[i]);
      if (kind == "include")
        throw Error{"#include has no files to take from here"};
      if (kind != "version" && kind != "extension" && kind != "line" &&
          !kind.starts_with("iChannel"))
        continue;
      size_t end = i;
      while (end < _tokens.size() && !_tokens[end].text.starts_with('\n'))
        ++end;
      blank(_tokens, i, end);
    }
  }

  // All is as precise as it gets here. Of some functions one form says it is
  // and another does not, which only the older language takes.
  void dropPrecisions() {
    for (size_t i = 0; i < _tokens.size(); ++i) {
      if (_tokens[i].kind != Token::Kind::Word)
        continue;
      const std::string &word = _tokens[i].text;
      if (word == "precision")
        blank(_tokens, i, signFrom(_tokens, i, ";") + 1);
      else if (word == "highp" || word == "mediump" || word == "lowp")
        blank(_tokens, i, i + 1);
    }
  }

  // A function that may end without giving anything back gives nothing, 0:
  // GLSL leaves that open, and Windows' compiler refuses it.
  void endFunctions() {
    static const std::set<std::string_view> kTypes = {
        "float", "int",   "uint",  "bool",  "vec2",  "vec3",  "vec4",
        "ivec2", "ivec3", "ivec4", "uvec2", "uvec3", "uvec4", "bvec2",
        "bvec3", "bvec4", "mat2",  "mat3",  "mat4"};
    std::vector<std::pair<size_t, std::string>> ends;
    atTop([&](size_t at) {
      const size_t name = nextOf(_tokens, at + 1);
      const size_t open = nextOf(_tokens, name + 1);
      if (!kTypes.contains(_tokens[at].text) || open >= _tokens.size() ||
          _tokens[name].kind != Token::Kind::Word || _tokens[open].text != "(")
        return at + 1;
      const size_t body = nextOf(_tokens, signFrom(_tokens, open, ")") + 1);
      if (body >= _tokens.size() || _tokens[body].text != "{")
        return at + 1;
      int depth = 0;
      bool starts = true;   // the next word is a statement's first
      bool returns = false; // whether the last statement gives something
      for (size_t i = body; i < _tokens.size(); ++i) {
        const Token &token = _tokens[i];
        // Of braces in only one of two versions of it there is no telling.
        if (token.kind == Token::Kind::Directive &&
            directiveOf(token).starts_with("el"))
          break;
        if (token.kind == Token::Kind::Between)
          continue;
        if (token.text == "}" && --depth == 0) {
          if (!returns)
            ends.emplace_back(i, _tokens[at].text);
          break;
        }
        if (token.text == "{")
          ++depth;
        else if (depth == 1 && starts)
          returns = token.text == "return";
        starts = token.text == ";" || token.text == "{" || token.text == "}";
      }
      return at + 1;
    });
    for (const auto &[end, type] : ends)
      _tokens[end].text = std::format(" return {}(0); }}", type);
  }

  // Calls `each` with the words and signs that are in no function; it gives
  // back where to go on.
  template <typename Each> void atTop(const Each &each) {
    int depth = 0;
    for (size_t at = 0; at < _tokens.size();) {
      const Token &token = _tokens[at];
      if (token.kind == Token::Kind::Directive) {
        // What a macro stands for is no declaration.
        const bool define = directiveOf(token) == "define";
        while (define && at < _tokens.size() &&
               !(_tokens[at].text == "\n" && _tokens[at - 1].text != "\\"))
          ++at;
        ++at;
        continue;
      }
      if (token.text == "{" || token.text == "(")
        ++depth;
      else if (token.text == "}" || token.text == ")")
        --depth;
      at = depth == 0 && token.kind != Token::Kind::Between ? each(at) : at + 1;
    }
  }

  std::vector<Token> _tokens;
};

std::string joined(const std::string &a, const std::string &b) {
  return a.empty() ? b : b.empty() ? a : a + ". " + b;
}

float numberOf(const PhArchive &value, float otherwise = 0.0f) {
  if (value.isBool())
    return value.asBool() ? 1.0f : 0.0f;
  return value.isNumber() ? static_cast<float>(value.asDouble()) : otherwise;
}

std::string textOf(const PhArchive &value) {
  if (value.isString())
    return value.asString();
  if (value.isInt())
    return std::to_string(value.asInt());
  return value.isNumber() ? std::format("{}", value.asDouble()) : "";
}

// ── ISF ──────────────────────────────────────────────────────────────────────

class IsfReader {
public:
  IsfReader(const std::string &text, const std::string &vertex)
      : _text(text), _vertex(vertex) {}

  PhGlslShader run() {
    _shader.kind = PhGlslShader::Kind::Isf;
    const size_t begin = _text.find("/*");
    const size_t end = _text.find("*/", begin);
    const size_t open = _text.find('{', begin);
    const size_t close = _text.rfind('}', end);
    bool ok = false;
    PhArchive header;
    if (end != std::string::npos && open < close)
      header = PhArchive::fromJson(
          std::string_view(_text).substr(open, close - open + 1), &ok);
    if (!ok || !header.isObject())
      throw Error{"The JSON in the first comment could not be read"};

    Rewriter code(_text);
    if (header["INPUTS"].isArray())
      for (const PhArchive &input : header["INPUTS"].elements())
        readInput(input);
    if (header["IMPORTED"].isObject())
      for (const auto &[name, file] : header["IMPORTED"].members())
        addImage(name,
                 std::format("The shader has {} here", textOf(file["PATH"])));
    else if (header["IMPORTED"].isArray())
      for (const PhArchive &file : header["IMPORTED"].elements())
        addImage(textOf(file["NAME"]),
                 std::format("The shader has {} here", textOf(file["PATH"])));
    readPasses(header);

    // The names that are there without being declared: some declare them.
    const auto known = [&](const std::string &, const std::string &name,
                           const std::vector<float> &) {
      static const std::set<std::string_view> kBuiltIn = {
          "RENDERSIZE", "TIME",      "TIMEDELTA",         "DATE",
          "FRAMEINDEX", "PASSINDEX", "isf_FragNormCoord", "vv_FragNormCoord",
      };
      return kBuiltIn.contains(name) ||
             std::ranges::find(_shader.values, name, &Value::name) !=
                 _shader.values.end() ||
             std::ranges::find(_images, name, &Image::name) != _images.end();
    };
    std::optional<Rewriter> vertex;
    if (!_vertex.empty()) {
      vertex.emplace(_vertex);
      vertex->takeUniforms(known);
      vertex->dropVaryings(true);
      vertex->renameFunctions("phVertex_");
      _shader.vertex = vertex->code();
      // What it is called by, whatever main has become.
      _shader.vertex +=
          "void phVertexMain() { phVertex_main(); }\n" + vertex->undefined();
    }
    code.takeUniforms(known);
    code.dropVaryings(false);
    code.rename(code.replaced(), "ph_");
    const std::string body = code.code();

    const auto mentions = [&](const std::string &name) {
      return code.mentions(name) || (vertex && vertex->mentions(name));
    };
    for (const char *moves : {"TIME", "TIMEDELTA", "DATE", "FRAMEINDEX"})
      _shader.usesTime = _shader.usesTime || mentions(moves);
    for (size_t i = 0; i < _shader.passes.size(); ++i) {
      Pass &pass = _shader.passes[i];
      pass.code = body;
      for (const Image &image : _images)
        if (mentions(image.name))
          pass.images.push_back(resolved(image, i));
    }
    return std::move(_shader);
  }

private:
  void addImage(const std::string &name, const std::string &description) {
    if (name.empty())
      return;
    _images.push_back({.name = nameInCode(name),
                       .of = Image::Of::Texture,
                       .index = _shader.textures.size(),
                       .orPicture = name == "inputImage"});
    _shader.textures.push_back({name, "texture2d", description, {}});
  }

  void readInput(const PhArchive &input) {
    const std::string name = textOf(input["NAME"]);
    const std::string type = textOf(input["TYPE"]);
    if (name.empty())
      return;
    std::string description = textOf(input["LABEL"]);
    if (description == name)
      description.clear();
    if (type == "image")
      return addImage(name, name == "inputImage"
                                ? joined(description,
                                         "The layer's own picture when there "
                                         "is none here")
                                : description);
    if (type == "audio" || type == "audioFFT")
      return addImage(
          name,
          joined(description, type == "audio"
                                  ? "A picture of a sound, its samples from "
                                    "left to right"
                                  : "A picture of a sound's spectrum, low "
                                    "notes on the left"));
    Value value{.name = nameInCode(name), .type = {}, .parameter = {}};
    PhShaderGraphParameter &parameter = value.parameter;
    parameter.name = name;
    parameter.description = std::move(description);
    const PhArchive &otherwise = input["DEFAULT"];
    if (type == "float") {
      value.type = "float";
      // One that says nothing is 0 to 1.
      parameter.min = numberOf(input["MIN"]);
      parameter.max =
          numberOf(input["MAX"], input["MIN"].isNull() ? 1.0f : parameter.min);
      parameter.value[0] = numberOf(otherwise, parameter.min);
    } else if (type == "bool" || type == "event") {
      value.type = "bool";
      parameter.value[0] = numberOf(otherwise) != 0.0f ? 1.0f : 0.0f;
    } else if (type == "long") {
      value.type = "int";
      parameter.value[0] = numberOf(otherwise, numberOf(input["MIN"]));
      const PhArchive &numbers = input["VALUES"];
      const PhArchive &labels = input["LABELS"];
      for (size_t i = 0; numbers.isArray() && i < numbers.size(); ++i) {
        const std::string label = labels.isArray() ? textOf(labels[i]) : "";
        parameter.choices.push_back(
            {label.empty() ? textOf(numbers[i]) : label, numberOf(numbers[i])});
      }
      if (parameter.choices.empty()) {
        parameter.min = numberOf(input["MIN"]);
        parameter.max = numberOf(input["MAX"], parameter.min);
      } else if (otherwise.isNull()) {
        parameter.value[0] = parameter.choices.front().value;
      }
    } else if (type == "color" || type == "point2D") {
      const bool color = type == "color";
      value.type = color ? "vec4" : "vec2";
      if (color)
        parameter.value = {1.0f, 1.0f, 1.0f, 1.0f};
      for (size_t i = 0; otherwise.isArray() && i < (color ? 4u : 2u); ++i)
        parameter.value[i] = numberOf(otherwise[i], parameter.value[i]);
    } else {
      throw Error{std::format("The input {} is of a type there is not: {}",
                              name, type)};
    }
    parameter.type =
        type == "color" ? std::string("color") : parameterTypeOf(value.type);
    _shader.values.push_back(std::move(value));
  }

  // "$WIDTH / 2" as PhExpression has it. The layer's own size said in another
  // way is that.
  static std::string lengthOf(const PhArchive &value, const char *whole) {
    std::string text = textOf(value);
    std::erase(text, '$');
    return text == whole ? "" : text;
  }

  void readPasses(const PhArchive &header) {
    if (header["PASSES"].isArray())
      for (const PhArchive &entry : header["PASSES"].elements()) {
        const std::string target = textOf(entry["TARGET"]);
        _shader.passes.push_back(
            {.name = {},
             .code = {},
             .images = {},
             .data = numberOf(entry["FLOAT"]) != 0.0f,
             .kept = !target.empty() && numberOf(entry["PERSISTENT"]) != 0.0f,
             .width = lengthOf(entry["WIDTH"], "WIDTH"),
             .height = lengthOf(entry["HEIGHT"], "HEIGHT"),
             .isTarget = !target.empty()});
        _targets.push_back(target);
      }
    if (_shader.passes.empty()) {
      _shader.passes.emplace_back();
      _targets.emplace_back();
    }
    // The first version of ISF named those that stay apart from the passes: a
    // list of names, or each with what it is like.
    const PhArchive &persistent = header["PERSISTENT_BUFFERS"];
    const auto keep = [&](const std::string &name, const PhArchive &like) {
      for (size_t i = 0; i < _targets.size(); ++i)
        if (!name.empty() && _targets[i] == name) {
          Pass &pass = _shader.passes[i];
          pass.kept = true;
          if (!like.isObject())
            continue;
          pass.data = pass.data || numberOf(like["FLOAT"]) != 0.0f;
          if (pass.width.empty())
            pass.width = lengthOf(like["WIDTH"], "WIDTH");
          if (pass.height.empty())
            pass.height = lengthOf(like["HEIGHT"], "HEIGHT");
        }
    };
    if (persistent.isArray())
      for (const PhArchive &name : persistent.elements())
        keep(textOf(name), {});
    else if (persistent.isObject())
      for (const auto &[name, like] : persistent.members())
        keep(name, like);

    for (const std::string &target : _targets)
      if (!target.empty() && std::ranges::find(_images, nameInCode(target),
                                               &Image::name) == _images.end())
        _images.push_back(
            {.name = nameInCode(target), .of = Image::Of::Pass, .index = 0});
  }

  // A target is what was last drawn into it: earlier in this frame, or, of one
  // that stays, in the frame before.
  Image resolved(Image image, size_t reader) {
    if (image.of != Image::Of::Pass)
      return image;
    image.of = Image::Of::Nothing;
    for (size_t i = 0; i < _targets.size(); ++i) {
      if (nameInCode(_targets[i]) != image.name)
        continue;
      if (i < reader) {
        image.of = Image::Of::Pass;
        image.index = i;
      } else if (image.of != Image::Of::Pass && _shader.passes[i].kept) {
        image.of = Image::Of::Previous;
        image.index = i;
        _shader.usesTime = true;
      }
    }
    return image;
  }

  const std::string &_text;
  const std::string &_vertex;
  PhGlslShader _shader;
  std::vector<Image> _images;
  std::vector<std::string> _targets; // by pass
};

// ── Shadertoy ────────────────────────────────────────────────────────────────

struct Channel {
  // A tab's name, "self", or empty: a texture.
  std::string source;
  bool isThere = true;
  std::string file; // what the site has there
  bool upward = true;
  bool repeats = false;
  bool nearest = false;
  bool mipmaps = false;
};

struct Tab {
  std::string name;
  std::string code;
  std::map<int, Channel> channels;
};

constexpr const char *kImage = "Image";
constexpr const char *kCommon = "Common";
constexpr const char *kBuffers[] = {"Buffer A", "Buffer B", "Buffer C",
                                    "Buffer D"};

std::string trimmed(std::string_view text) {
  const auto isOut = [](char c) {
    return PhString::isAsciiSpace(c) || c == '"';
  };
  while (!text.empty() && isOut(text.front()))
    text.remove_prefix(1);
  while (!text.empty() && isOut(text.back()))
    text.remove_suffix(1);
  return std::string(text);
}

// The name of a tab however it is written: "buffer a", "BufferA", "A".
std::string tabNamed(const std::string &text) {
  std::string plain;
  for (const char c : PhString::toLower(text))
    if (isWord(c) && c != '_')
      plain += c;
  if (plain == "image")
    return kImage;
  if (plain == "common")
    return kCommon;
  for (const char *buffer : kBuffers) {
    const char letter = static_cast<char>(buffer[7] - 'A' + 'a');
    if (plain == std::string("buffer") + letter ||
        plain == std::string("buf") + letter || plain == std::string(1, letter))
      return buffer;
  }
  return {};
}

// Text with #tab lines, or without any: then it is all the Image tab.
std::vector<Tab> tabsIn(const std::string &text) {
  std::vector<Tab> tabs;
  std::string before;
  size_t line = 0;
  for (size_t at = 0; at < text.size(); ++line) {
    const size_t end = std::min(text.find('\n', at), text.size());
    std::string_view here(text.data() + at, end - at);
    at = end + 1;
    std::string_view told = here;
    while (!told.empty() && PhString::isAsciiSpace(told.front()))
      told.remove_prefix(1);
    std::string &code = tabs.empty() ? before : tabs.back().code;
    if (told.starts_with("#tab") && (told.size() == 4 || !isWord(told[4]))) {
      const std::string name = tabNamed(trimmed(told.substr(4)));
      if (name.empty())
        throw Error{std::format("Line {}: a tab is Common, Buffer A to Buffer "
                                "D or Image",
                                line + 1)};
      // As many lines before it as in the file.
      tabs.push_back({name, std::string(line + 1, '\n'), {}});
      continue;
    }
    if (told.starts_with("#iChannel") && told.size() > 9 && told[9] >= '0' &&
        told[9] <= '3') {
      if (tabs.empty())
        tabs.push_back({kImage, std::exchange(before, {}), {}});
      Channel &channel = tabs.back().channels[told[9] - '0'];
      std::string_view rest = told.substr(10);
      if (rest.starts_with("::")) {
        const std::string option = PhString::toLower(std::string(rest));
        if (option.starts_with("::filter")) {
          channel.nearest = option.find("nearest") != std::string::npos;
          channel.mipmaps = option.find("mipmap") != std::string::npos;
        } else if (option.starts_with("::wrapmode")) {
          channel.repeats = option.find("repeat") != std::string::npos;
        }
      } else {
        const std::string source = trimmed(rest);
        channel.source = source == "self" ? source : tabNamed(source);
        if (channel.source.empty())
          throw Error{std::format(
              "Line {}: a channel is \"self\" or a buffer's name; a picture is "
              "set where the shader is used",
              line + 1)};
      }
      tabs.back().code += '\n';
      continue;
    }
    code.append(here).append("\n");
  }
  if (tabs.empty()) {
    tabs.push_back({kImage, std::move(before), {}});
  } else if (!trimmed(before).empty() &&
             std::ranges::find(tabs, kCommon, &Tab::name) == tabs.end()) {
    tabs.push_back({kCommon, std::move(before), {}});
  }
  return tabs;
}

// What the site exports: a shader, a list of them (the first is taken), or
// either in what its API answers with.
std::vector<Tab> tabsInJson(const std::string &text) {
  bool ok = false;
  const PhArchive read = PhArchive::fromJson(text, &ok);
  if (!ok)
    throw Error{"The JSON could not be read"};
  const auto unwrapped = [](const PhArchive &file) -> const PhArchive & {
    const PhArchive &list = file["shaders"].isArray() ? file["shaders"] : file;
    const PhArchive &first = list.isArray() ? list[size_t(0)] : list;
    return first["Shader"].isObject() ? first["Shader"] : first;
  };
  const PhArchive &shader = unwrapped(read);
  if (!shader["renderpass"].isArray())
    throw Error{"This JSON is no shader of Shadertoy's"};

  std::vector<Tab> tabs;
  std::map<std::string, std::string> tabOf; // by what it puts out
  const auto kindOf = [](const PhArchive &entry) {
    const std::string kind = textOf(entry["type"]);
    return kind.empty() ? textOf(entry["ctype"]) : kind;
  };
  size_t buffers = 0;
  for (const PhArchive &pass : shader["renderpass"].elements()) {
    const std::string kind = kindOf(pass);
    if (kind != "buffer")
      continue;
    std::string name = tabNamed(textOf(pass["name"]));
    if (name.empty() && buffers < std::size(kBuffers))
      name = kBuffers[buffers];
    ++buffers;
    if (pass["outputs"].isArray())
      for (const PhArchive &output : pass["outputs"].elements())
        tabOf[textOf(output["id"])] = name;
  }
  buffers = 0;
  for (const PhArchive &pass : shader["renderpass"].elements()) {
    const std::string kind = kindOf(pass);
    Tab tab;
    if (kind == "image") {
      tab.name = kImage;
    } else if (kind == "common") {
      tab.name = kCommon;
    } else if (kind == "buffer") {
      tab.name = tabNamed(textOf(pass["name"]));
      if (tab.name.empty() && buffers < std::size(kBuffers))
        tab.name = kBuffers[buffers];
      ++buffers;
    } else {
      continue; // a sound, or a cube map
    }
    tab.code = textOf(pass["code"]);
    if (pass["inputs"].isArray())
      for (const PhArchive &input : pass["inputs"].elements()) {
        Channel channel;
        const std::string of = kindOf(input);
        const PhArchive &sampler = input["sampler"];
        const std::string filter = textOf(sampler["filter"]);
        channel.nearest = filter == "nearest";
        channel.mipmaps = filter == "mipmap";
        channel.repeats = textOf(sampler["wrap"]) == "repeat";
        channel.upward = textOf(sampler["vflip"]) != "false";
        if (of == "buffer") {
          const auto found = tabOf.find(textOf(input["id"]));
          channel.isThere = found != tabOf.end();
          if (channel.isThere)
            channel.source = found->second;
        } else if (of == "keyboard" || of == "volume") {
          channel.isThere = false;
        } else {
          for (const char *key : {"src", "filepath"})
            if (channel.file.empty())
              channel.file = textOf(input[key]);
        }
        tab.channels[static_cast<int>(numberOf(input["channel"]))] =
            std::move(channel);
      }
    tabs.push_back(std::move(tab));
  }
  return tabs;
}

class ShadertoyReader {
public:
  explicit ShadertoyReader(std::vector<Tab> tabs) : _tabs(std::move(tabs)) {}

  PhGlslShader run() {
    _shader.kind = PhGlslShader::Kind::Shadertoy;
    // In the order they are drawn in, whatever that of the text.
    std::vector<const Tab *> drawn;
    std::vector<std::string> names(std::begin(kBuffers), std::end(kBuffers));
    names.emplace_back(kImage);
    for (const std::string &name : names) {
      const Tab *found = tab(name);
      if (found)
        drawn.push_back(found);
      else if (name == kImage)
        throw Error{"There is no Image tab"};
    }
    std::vector<Rewriter> codes;
    if (const Tab *common = tab(kCommon))
      codes.push_back(rewritten(common->code));
    const size_t shared = codes.size();
    for (const Tab *each : drawn)
      codes.push_back(rewritten(each->code));

    std::set<std::string> replaced;
    for (Rewriter &code : codes)
      replaced.merge(code.replaced());
    for (Rewriter &code : codes)
      code.rename(replaced, "ph_");

    const auto mentions = [&](size_t pass, const std::string &name) {
      return codes[shared + pass].mentions(name) ||
             (shared > 0 && codes[0].mentions(name));
    };
    if (shared > 0)
      _shader.common = codes[0].code();
    for (const Tab *each : drawn) {
      Pass &pass = _shader.passes.emplace_back();
      pass.name = drawn.size() + shared > 1 ? each->name : std::string();
      // A buffer has any numbers in it, below 0 and above 1 too.
      pass.data = pass.isTarget = each->name != kImage;
    }
    for (size_t i = 0; i < drawn.size(); ++i) {
      if (!codes[shared + i].mentions("mainImage"))
        throw Error{std::format("{} has no mainImage", drawn[i]->name)};
      _shader.passes[i].code = codes[shared + i].code();
      for (const char *moves : {"iTime", "iGlobalTime", "iTimeDelta", "iFrame",
                                "iFrameRate", "iDate", "iChannelTime"})
        _shader.usesTime = _shader.usesTime || mentions(i, moves);
      _shader.mentionsMouse = _shader.mentionsMouse || mentions(i, "iMouse");
      for (int number = 0; number < 4; ++number) {
        const std::string name = std::format("iChannel{}", number);
        if (mentions(i, name))
          _shader.passes[i].images.push_back(
              imageOf(*drawn[i], i, number, name, drawn));
      }
    }
    if (_shader.mentionsMouse)
      _shader.values.push_back(
          {"phMouse",
           "vec2",
           {"iMouse",
            "float2",
            "Where the mouse is held, 0 to 1 across the layer, from its lower "
            "left. 0, 0: it never was",
            {}}});
    return std::move(_shader);
  }

private:
  const Tab *tab(const std::string &name) const {
    const auto found = std::ranges::find(_tabs, name, &Tab::name);
    return found == _tabs.end() ? nullptr : &*found;
  }

  // A uniform someone added is a value to set.
  Rewriter rewritten(const std::string &code) {
    Rewriter rewriter(code);
    rewriter.takeUniforms([&](const std::string &type, const std::string &name,
                              const std::vector<float> &numbers) {
      if (name.starts_with("iChannel") || name == "iResolution" ||
          name == "iTime" || name == "iTimeDelta" || name == "iFrame" ||
          name == "iFrameRate" || name == "iMouse" || name == "iDate" ||
          name == "iSampleRate" || name == "iGlobalTime")
        return true;
      static const std::set<std::string_view> kTypes = {
          "float", "int", "bool", "vec2", "vec3", "vec4"};
      if (!kTypes.contains(type))
        throw Error{std::format("A uniform cannot be a {}: {}", type, name)};
      const std::string inCode = nameInCode(name);
      if (std::ranges::find(_shader.values, inCode, &Value::name) !=
          _shader.values.end())
        return true;
      Value value{.name = inCode, .type = type, .parameter = {}};
      value.parameter.name = name;
      value.parameter.type = parameterTypeOf(type);
      const size_t width = static_cast<size_t>(widthOf(type));
      for (size_t i = 0; i < width && !numbers.empty(); ++i)
        // vec3(0.5) is three of them.
        value.parameter.value[i] = numbers[std::min(i, numbers.size() - 1)];
      _shader.values.push_back(std::move(value));
      return true;
    });
    return rewriter;
  }

  Image imageOf(const Tab &of, size_t reader, int number,
                const std::string &name,
                const std::vector<const Tab *> &drawn) {
    Image image{.name = name};
    const auto said = of.channels.find(number);
    const Channel channel =
        said == of.channels.end() ? Channel() : said->second;
    image.upward = channel.upward;
    image.repeats = channel.repeats;
    image.nearest = channel.nearest;
    if (!channel.isThere)
      return image;
    if (!channel.source.empty()) {
      const std::string source =
          channel.source == "self" ? of.name : channel.source;
      const auto found = std::ranges::find(drawn, source, &Tab::name);
      if (found == drawn.end())
        throw Error{
            std::format("{} reads {}, which is not there", of.name, source)};
      image.index = static_cast<size_t>(found - drawn.begin());
      Pass &read = _shader.passes[image.index];
      read.mipmaps = read.mipmaps || channel.mipmaps;
      // Drawn already in this frame, or in the one before.
      image.of = image.index < reader ? Image::Of::Pass : Image::Of::Previous;
      if (image.of == Image::Of::Previous) {
        read.kept = true;
        _shader.usesTime = true;
      }
      image.upward = true;
      return image;
    }
    image.of = Image::Of::Texture;
    // The same file in two tabs is one picture to set.
    if (!channel.file.empty())
      if (const auto same = _files.find(channel.file); same != _files.end()) {
        image.index = same->second;
        image.orPicture = image.index == _first;
        return image;
      }
    const bool isImage = of.name == kImage;
    const std::string parameter = isImage ? name : of.name + " " + name;
    const auto there = std::ranges::find(_shader.textures, parameter,
                                         &PhShaderGraphParameter::name);
    image.index = static_cast<size_t>(there - _shader.textures.begin());
    // The first of a shader is what it works on, when it works on any.
    image.orPicture = number == 0 && (isImage || _shader.textures.empty());
    if (there == _shader.textures.end()) {
      std::string description;
      if (!channel.file.empty()) {
        description = std::format("The shader has {} here", channel.file);
        _files[channel.file] = image.index;
      }
      if (image.orPicture) {
        _first = image.index;
        description = joined(description,
                             "The layer's own picture when there is none here");
      }
      _shader.textures.push_back(
          {parameter, "texture2d", std::move(description), {}});
    }
    return image;
  }

  std::vector<Tab> _tabs;
  PhGlslShader _shader;
  std::map<std::string, size_t> _files; // of the textures, by what is there
  std::optional<size_t> _first;         // the one the picture stands in for
};

} // namespace

bool PhGlslShader::readsPicture() const {
  return std::ranges::any_of(passes, [](const Pass &pass) {
    return std::ranges::any_of(pass.images, [](const Image &image) {
      return image.of == Image::Of::Texture && image.orPicture;
    });
  });
}

PhGlslShader PhGlslShader::read(const std::string &text,
                                const std::string &vertex) {
  try {
    size_t first = 0;
    // A mark some editors begin a file with.
    if (text.starts_with("\xEF\xBB\xBF"))
      first = 3;
    while (first < text.size() && PhString::isAsciiSpace(text[first]))
      ++first;
    const std::string_view start = std::string_view(text).substr(first);
    if (start.starts_with("{") || start.starts_with("["))
      return ShadertoyReader(tabsInJson(text)).run();
    // ISF has its JSON in the first comment; a comment that is none may come
    // first in anything else.
    const size_t comment = text.find("/*");
    if (comment != std::string::npos) {
      size_t inside = comment + 2;
      while (inside < text.size() &&
             (PhString::isAsciiSpace(text[inside]) || text[inside] == '*'))
        ++inside;
      if (inside < text.size() && text[inside] == '{' &&
          text.find("mainImage") == std::string::npos)
        return IsfReader(text, vertex).run();
    }
    if (text.find("mainImage") != std::string::npos)
      return ShadertoyReader(tabsIn(text)).run();
    throw Error{"Neither ISF, which has JSON in its first comment, nor "
                "Shadertoy, which has a mainImage"};
  } catch (const Error &error) {
    PhGlslShader none;
    none.error = error.message;
    return none;
  }
}
