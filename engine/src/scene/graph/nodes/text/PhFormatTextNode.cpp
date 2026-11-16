#include "scene/graph/nodes/text/PhFormatTextNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cmath>
#include <cstdio>
#include <format>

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

} // namespace

std::string phFormatText(
    const std::string &pattern,
    const std::function<bool(const std::string &, std::string &)> &values) {
  std::string out;
  for (size_t i = 0; i < pattern.size(); ++i) {
    const char c = pattern[i];
    if ((c == '{' || c == '}') && i + 1 < pattern.size() &&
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
  bool urlEncode = false;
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
bool PhFormatTextNode::getUrlEncode() const { return _impl->urlEncode; }
void PhFormatTextNode::setUrlEncode(bool encode) {
  if (_impl->urlEncode == encode)
    return;
  _impl->urlEncode = encode;
  notifyPropertyChanged("urlEncode");
}

void PhFormatTextNode::process() {
  const std::string text = phFormatText(
      _impl->format, [&](const std::string &name, std::string &value) {
        for (const char *input : kInputs)
          if (name == input) {
            value = textOf(findInput(input)->value());
            if (_impl->urlEncode)
              value = phUrlEncode(value);
            return true;
          }
        return false;
      });
  findOutput("text")->setValue(text);
}

PH_REGISTRATION {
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
            "and }} are braces.")
      .property("urlEncode", &PhFormatTextNode::getUrlEncode,
                &PhFormatTextNode::setUrlEncode)
      .meta(PhMeta::Description,
            "Percent-encode each value first: for values put into a URL.");
}
