#include "scene/graph/nodes/text/PhFormatTextNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cmath>
#include <cstdio>
#include <format>

#include <nlohmann/json.hpp>

namespace {

constexpr const char *kInputs[] = {"a", "b", "c", "d"};

// A value as text: a whole number without its decimal point.
std::string textOf(const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return {};
  if (value.isNumeric() && !value.isBool()) {
    const double d = value.toReal();
    if (std::isfinite(d) && d == std::floor(d) && std::abs(d) < 1e15)
      return std::to_string(static_cast<long long>(d));
    return std::format("{}", d);
  }
  return value.toString();
}

std::string jsonOf(const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return "null";
  if (value.isBool())
    return value.toBool() ? "true" : "false";
  if (value.isNumeric())
    return std::isfinite(value.toReal()) ? textOf(value) : "null";
  return nlohmann::json(value.toString())
      .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::string encoded(const PhVariant &value, PhTextEncoding encode) {
  switch (encode) {
  case PhTextEncoding::Url:
    return phUrlEncode(textOf(value));
  case PhTextEncoding::Json:
    return jsonOf(value);
  case PhTextEncoding::Html:
    return phHtmlEscape(textOf(value));
  default:
    return textOf(value);
  }
}

} // namespace

std::string phHtmlEscape(const std::string &text) {
  std::string out;
  out.reserve(text.size() + text.size() / 8);
  for (size_t i = 0; i < text.size(); ++i) {
    switch (const char c = text[i]) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    case '\'':
      out += "&#39;";
      break;
    case '\r':
      if (i + 1 < text.size() && text[i + 1] == '\n')
        ++i;
      [[fallthrough]];
    case '\n':
      out += "<br>\n";
      break;
    default:
      out += c;
    }
  }
  return out;
}

std::string phFormatText(
    const std::string &pattern,
    const std::function<bool(const std::string &, std::string &)> &values,
    bool escapes) {
  std::string out;
  for (size_t i = 0; i < pattern.size(); ++i) {
    const char c = pattern[i];
    if (escapes && (c == '{' || c == '}') && i + 1 < pattern.size() &&
        pattern[i + 1] == c) {
      out += c;
      ++i;
      continue;
    }
    if (c == '{') {
      const size_t close = pattern.find('}', i + 1);
      std::string value;
      if (close != std::string::npos &&
          values(pattern.substr(i + 1, close - i - 1), value)) {
        out += value;
        i = close;
        continue;
      }
    }
    out += c;
  }
  return out;
}

std::string phUrlEncode(const std::string &text) {
  std::string out;
  for (const char ch : text) {
    const auto c = static_cast<unsigned char>(ch);
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
        c == '~') {
      out += static_cast<char>(c);
    } else {
      char hex[4];
      std::snprintf(hex, sizeof hex, "%%%02X", c);
      out += hex;
    }
  }
  return out;
}

struct PhFormatTextNode::Impl {
  std::string format;
  PhTextEncoding encode = PhTextEncoding::None;
};

PhFormatTextNode::PhFormatTextNode() : _impl(std::make_unique<Impl>()) {
  setName("Format Text");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  for (const char *name : kInputs)
    addInput(name, "any");
  addOutput("text", "string");
}

PhFormatTextNode::~PhFormatTextNode() = default;

const std::string &PhFormatTextNode::getFormat() const { return _impl->format; }
void PhFormatTextNode::setFormat(const std::string &format) {
  if (_impl->format == format)
    return;
  _impl->format = format;
  notifyPropertyChanged("format");
}
PhTextEncoding PhFormatTextNode::getEncode() const { return _impl->encode; }
void PhFormatTextNode::setEncode(PhTextEncoding encode) {
  if (_impl->encode == encode)
    return;
  _impl->encode = encode;
  notifyPropertyChanged("encode");
}

void PhFormatTextNode::process() {
  const std::string text = phFormatText(
      _impl->format,
      [&](const std::string &name, std::string &value) {
        for (const char *input : kInputs)
          if (name == input) {
            value = encoded(findInput(input)->value(), _impl->encode);
            return true;
          }
        return false;
      },
      _impl->encode != PhTextEncoding::Json);
  findOutput("text")->setValue(text);
}

PH_REGISTRATION {
  PhEnum<PhTextEncoding>("TextEncoding")
      .module("SceneGraph")
      .value("None", PhTextEncoding::None)
      .value("Url", PhTextEncoding::Url)
      .value("Json", PhTextEncoding::Json)
      .value("Html", PhTextEncoding::Html);

  PhType<PhFormatTextNode>("FormatTextNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Text")
      .type_meta("label", std::string("Format Text"))
      .property("format", &PhFormatTextNode::getFormat,
                &PhFormatTextNode::setFormat)
      .meta(PhMeta::Description,
            "The text, with {a} {b} {c} {d} where the inputs' values go; {{ "
            "and }} are braces, except in Json, whose braces are its own.")
      .property("encode", &PhFormatTextNode::getEncode,
                &PhFormatTextNode::setEncode)
      .meta(PhMeta::Description,
            "How each value is written: Url percent-encodes it, for a URL; "
            "Json writes it as a JSON value (a text quoted, a number as it "
            "is), for a body to send; Html escapes it and makes its line "
            "breaks <br>, for a mail's HTML.");
}
