#include "scene/graph/PhTextTemplate.hpp"

#include "network/PhUrl.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphValue.hpp"

#include <algorithm>

namespace {

using Hole = PhTextTemplate::Hole;

bool isNameByte(char c) {
  const auto u = static_cast<unsigned char>(c);
  // Any byte of a non-ASCII letter: a name may be in any language.
  return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') ||
         (u >= '0' && u <= '9') || u == '_' || u == '-' || u >= 0x80;
}

std::string_view trimmed(std::string_view text) {
  while (!text.empty() && text.front() == ' ')
    text.remove_prefix(1);
  while (!text.empty() && text.back() == ' ')
    text.remove_suffix(1);
  return text;
}

// The first hole at or after `from`.
std::optional<Hole> nextHole(std::string_view text, size_t from) {
  for (size_t at = text.find("{{", from); at != std::string_view::npos;
       at = text.find("{{", at + 1)) {
    const size_t close = text.find("}}", at + 2);
    if (close == std::string_view::npos)
      return std::nullopt;
    const std::string_view inside =
        trimmed(text.substr(at + 2, close - at - 2));
    size_t length = 0;
    while (length < inside.size() && isNameByte(inside[length]))
      ++length;
    const std::string_view path = inside.substr(length);
    if (length > 0 && (path.empty() || path[0] == '.' || path[0] == '[') &&
        path.find_first_of("{}\n") == std::string_view::npos)
      return Hole{at, close + 2, std::string(inside.substr(0, length)),
                  std::string(path)};
  }
  return std::nullopt;
}

// Whether a JSON document is inside a string after `text`, given whether it
// was before.
bool insideQuotes(std::string_view text, bool inside) {
  for (size_t i = 0; i < text.size(); ++i) {
    if (inside && text[i] == '\\')
      ++i;
    else if (text[i] == '"')
      inside = !inside;
  }
  return inside;
}

std::string written(const PhVariant &value, PhTextEncoding encoding,
                    bool atStart, bool quoted) {
  switch (encoding) {
  case PhTextEncoding::Url:
    return atStart ? phValueText(value) : phUrlEncode(phValueText(value));
  case PhTextEncoding::Json: {
    if (!quoted)
      return phValueJson(value);
    const std::string text = PhArchive(phValueText(value)).toJson();
    return text.substr(1, text.size() - 2);
  }
  case PhTextEncoding::Html:
    return phHtmlEscape(phValueText(value));
  case PhTextEncoding::None:
    break;
  }
  return phValueText(value);
}

} // namespace

std::vector<Hole> PhTextTemplate::holes(std::string_view text) {
  std::vector<Hole> holes;
  for (auto hole = nextHole(text, 0); hole; hole = nextHole(text, hole->end))
    holes.push_back(*hole);
  return holes;
}

std::vector<std::string> PhTextTemplate::names(std::string_view text) {
  std::vector<std::string> names;
  for (auto hole = nextHole(text, 0); hole; hole = nextHole(text, hole->end))
    if (std::find(names.begin(), names.end(), hole->name) == names.end())
      names.push_back(hole->name);
  return names;
}

std::string PhTextTemplate::fill(std::string_view text, const Values &values,
                                 PhTextEncoding encoding,
                                 std::vector<std::string> *missing) {
  std::string out;
  size_t from = 0;
  bool quoted = false;
  for (auto hole = nextHole(text, 0); hole; hole = nextHole(text, hole->end)) {
    const std::string_view before = text.substr(from, hole->begin - from);
    out += before;
    quoted = insideQuotes(before, quoted);
    const auto value = phValueAt(values(hole->name), hole->path);
    if (!value && missing)
      missing->push_back(hole->name + hole->path);
    out += written(value.value_or(PhVariant()), encoding, hole->begin == 0,
                   quoted);
    from = hole->end;
  }
  out += text.substr(from);
  return out;
}

std::optional<PhVariant> PhTextTemplate::value(std::string_view text,
                                               const Values &values) {
  text = trimmed(text);
  const auto hole = nextHole(text, 0);
  if (!hole || hole->begin != 0 || hole->end != text.size())
    return std::nullopt;
  return phValueAt(values(hole->name), hole->path);
}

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

PH_REGISTRATION {
  PhEnum<PhTextEncoding>("TextEncoding")
      .module("SceneGraph")
      .value("None", PhTextEncoding::None)
      .value("Url", PhTextEncoding::Url)
      .value("Json", PhTextEncoding::Json)
      .value("Html", PhTextEncoding::Html);
}
