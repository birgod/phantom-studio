#include "network/PhOsc.hpp"

#include <bit>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>

namespace {

constexpr std::string_view kBundle{"#bundle\0", 8};
constexpr int kMaxDepth = 16;

class Reader {
public:
  Reader(std::span<const std::byte> data) : _data(data) {}

  size_t left() const { return _data.size() - _at; }
  bool done() const { return _at >= _data.size(); }

  bool string(std::string &out) {
    const size_t start = _at;
    while (_at < _data.size() && _data[_at] != std::byte{0})
      ++_at;
    if (_at >= _data.size())
      return false;
    out.assign(reinterpret_cast<const char *>(_data.data()) + start,
               _at - start);
    // The terminator and the padding to a multiple of four.
    _at = (_at + 4) & ~size_t(3);
    return _at <= _data.size();
  }
  template <typename T> bool number(T &out) {
    if (left() < sizeof(T))
      return false;
    using U = std::conditional_t<sizeof(T) == 4, uint32_t, uint64_t>;
    U raw = 0;
    for (size_t i = 0; i < sizeof(T); ++i)
      raw = (raw << 8) | std::to_integer<U>(_data[_at + i]);
    _at += sizeof(T);
    out = std::bit_cast<T>(raw);
    return true;
  }
  bool blob(std::string &out) {
    int32_t size = 0;
    if (!number(size) || size < 0 || static_cast<size_t>(size) > left())
      return false;
    out.assign(reinterpret_cast<const char *>(_data.data()) + _at,
               static_cast<size_t>(size));
    _at = (_at + static_cast<size_t>(size) + 3) & ~size_t(3);
    return _at <= _data.size();
  }
  std::span<const std::byte> take(size_t size) {
    const auto part = _data.subspan(_at, size);
    _at += size;
    return part;
  }

private:
  std::span<const std::byte> _data;
  size_t _at = 0;
};

class Writer {
public:
  std::string out;

  void string(std::string_view text) {
    out.append(text);
    out.append(4 - text.size() % 4, '\0');
  }
  template <typename T> void number(T value) {
    using U = std::conditional_t<sizeof(T) == 4, uint32_t, uint64_t>;
    const U raw = std::bit_cast<U>(value);
    for (int i = static_cast<int>(sizeof(T)) - 1; i >= 0; --i)
      out.push_back(static_cast<char>((raw >> (8 * i)) & 0xff));
  }
};

bool decodeMessage(std::span<const std::byte> data, uint64_t timetag,
                   std::vector<PhOscMessage> &out, std::string &why) {
  Reader in(data);
  PhOscMessage message;
  message.timetag = timetag;
  if (!in.string(message.address) || message.address.empty() ||
      message.address.front() != '/') {
    why = "a message that does not begin with an address";
    return false;
  }
  if (in.done()) {
    // OSC before type tags: a message with no arguments.
    out.push_back(std::move(message));
    return true;
  }
  std::string tags;
  if (!in.string(tags) || tags.empty() || tags.front() != ',') {
    why = std::format("'{}' has no type tags", message.address);
    return false;
  }
  for (size_t t = 1; t < tags.size(); ++t) {
    bool ok = true;
    switch (tags[t]) {
    case 'i': {
      int32_t v = 0;
      ok = in.number(v);
      message.arguments.emplace_back(v);
      break;
    }
    case 'h': {
      int64_t v = 0;
      ok = in.number(v);
      message.arguments.emplace_back(v);
      break;
    }
    case 'f': {
      float v = 0.0f;
      ok = in.number(v);
      message.arguments.emplace_back(v);
      break;
    }
    case 'd': {
      double v = 0.0;
      ok = in.number(v);
      message.arguments.emplace_back(v);
      break;
    }
    case 's':
    case 'S': {
      std::string v;
      ok = in.string(v);
      message.arguments.emplace_back(std::move(v));
      break;
    }
    case 'b': {
      std::string v;
      ok = in.blob(v);
      message.arguments.emplace_back(std::move(v));
      break;
    }
    case 'c': {
      int32_t v = 0;
      ok = in.number(v);
      message.arguments.emplace_back(std::string(1, static_cast<char>(v)));
      break;
    }
    case 't': {
      uint64_t v = 0;
      ok = in.number(v);
      message.arguments.emplace_back(v);
      break;
    }
    case 'r':
    case 'm': {
      uint32_t v = 0;
      ok = in.number(v);
      message.arguments.emplace_back(v);
      break;
    }
    case 'T':
      message.arguments.emplace_back(true);
      break;
    case 'F':
      message.arguments.emplace_back(false);
      break;
    case 'N':
    case 'I':
      message.arguments.emplace_back();
      break;
    case '[':
    case ']':
      break;
    default:
      why = std::format("'{}' has an argument of type '{}', which OSC 1.0 "
                        "does not have",
                        message.address, tags[t]);
      return false;
    }
    if (!ok) {
      why = std::format("'{}' is cut short", message.address);
      return false;
    }
  }
  out.push_back(std::move(message));
  return true;
}

bool decodePacket(std::span<const std::byte> data, uint64_t timetag,
                  std::vector<PhOscMessage> &out, std::string &why, int depth) {
  if (data.size() >= kBundle.size() &&
      std::memcmp(data.data(), kBundle.data(), kBundle.size()) == 0) {
    if (depth >= kMaxDepth) {
      why = "bundles nested too deep";
      return false;
    }
    Reader in(data.subspan(kBundle.size()));
    uint64_t inner = 0;
    if (!in.number(inner)) {
      why = "a bundle without its timetag";
      return false;
    }
    while (!in.done()) {
      int32_t size = 0;
      if (!in.number(size) || size < 0 ||
          static_cast<size_t>(size) > in.left()) {
        why = "a bundle element that runs past the bundle";
        return false;
      }
      if (!decodePacket(in.take(static_cast<size_t>(size)), inner, out, why,
                        depth + 1))
        return false;
    }
    return true;
  }
  if (data.size() % 4 != 0) {
    why = "a packet whose size is not a multiple of four";
    return false;
  }
  return decodeMessage(data, timetag, out, why);
}

void encodeMessage(Writer &w, const PhOscMessage &message, bool doubles) {
  std::string tags = ",";
  Writer args;
  for (const PhVariant &a : message.arguments) {
    if (!a.isValid() || a.isNull()) {
      tags += 'N';
    } else if (a.isBool()) {
      tags += a.toBool() ? 'T' : 'F';
    } else if (a.isInteger()) {
      const int64_t v = a.toInteger();
      if (v >= std::numeric_limits<int32_t>::min() &&
          v <= std::numeric_limits<int32_t>::max()) {
        tags += 'i';
        args.number(static_cast<int32_t>(v));
      } else {
        tags += 'h';
        args.number(v);
      }
    } else if (a.isReal()) {
      if (doubles) {
        tags += 'd';
        args.number(a.toReal());
      } else {
        tags += 'f';
        args.number(static_cast<float>(a.toReal()));
      }
    } else {
      tags += 's';
      args.string(a.toString());
    }
  }
  w.string(message.address);
  w.string(tags);
  w.out += args.out;
}

// One element of a {foo,bar} or [a-z] at `p`, against `a`; false when the
// pattern there is malformed.
bool matchSet(std::string_view &pattern, char c, bool &matched) {
  // pattern starts after '['
  bool negate = false;
  if (!pattern.empty() && pattern.front() == '!') {
    negate = true;
    pattern.remove_prefix(1);
  }
  bool hit = false;
  while (!pattern.empty() && pattern.front() != ']') {
    const char low = pattern.front();
    pattern.remove_prefix(1);
    if (pattern.size() >= 2 && pattern.front() == '-' && pattern[1] != ']') {
      const char high = pattern[1];
      pattern.remove_prefix(2);
      hit = hit || (c >= low && c <= high);
    } else {
      hit = hit || c == low;
    }
  }
  if (pattern.empty())
    return false;
  pattern.remove_prefix(1); // ']'
  matched = hit != negate;
  return true;
}

bool matchFrom(std::string_view pattern, std::string_view address) {
  while (!pattern.empty()) {
    const char p = pattern.front();
    if (p == '*') {
      pattern.remove_prefix(1);
      // Any run of characters short of the next /.
      for (size_t n = 0;; ++n) {
        if (matchFrom(pattern, address.substr(n)))
          return true;
        if (n >= address.size() || address[n] == '/')
          return false;
      }
    }
    if (address.empty())
      return false;
    if (p == '?') {
      if (address.front() == '/')
        return false;
    } else if (p == '[') {
      pattern.remove_prefix(1);
      bool matched = false;
      if (!matchSet(pattern, address.front(), matched) || !matched)
        return false;
      address.remove_prefix(1);
      continue;
    } else if (p == '{') {
      const size_t close = pattern.find('}');
      if (close == std::string_view::npos)
        return false;
      const std::string_view words = pattern.substr(1, close - 1);
      const std::string_view rest = pattern.substr(close + 1);
      size_t start = 0;
      while (start <= words.size()) {
        size_t comma = words.find(',', start);
        if (comma == std::string_view::npos)
          comma = words.size();
        const std::string_view word = words.substr(start, comma - start);
        if (address.substr(0, word.size()) == word &&
            matchFrom(rest, address.substr(word.size())))
          return true;
        start = comma + 1;
      }
      return false;
    } else if (p != address.front()) {
      return false;
    }
    pattern.remove_prefix(1);
    address.remove_prefix(1);
  }
  return address.empty();
}

} // namespace

bool phOscDecode(std::span<const std::byte> packet,
                 std::vector<PhOscMessage> &out, std::string *error) {
  std::string why;
  if (packet.empty()) {
    why = "an empty packet";
  } else if (decodePacket(packet, 1, out, why, 0)) {
    return true;
  }
  if (error)
    *error = why;
  return false;
}

std::string phOscEncode(const PhOscMessage &message, bool doubles) {
  Writer w;
  encodeMessage(w, message, doubles);
  return std::move(w.out);
}

std::string phOscEncodeBundle(std::span<const PhOscMessage> messages,
                              uint64_t timetag, bool doubles) {
  Writer w;
  w.out.append(kBundle);
  w.number(timetag);
  for (const PhOscMessage &message : messages) {
    const std::string element = phOscEncode(message, doubles);
    w.number(static_cast<int32_t>(element.size()));
    w.out += element;
  }
  return std::move(w.out);
}

bool phOscMatch(std::string_view pattern, std::string_view address) {
  return pattern.empty() || matchFrom(pattern, address);
}

std::vector<PhVariant> phOscParseArguments(std::string_view text) {
  std::vector<PhVariant> out;
  size_t at = 0;
  while (at < text.size()) {
    while (at < text.size() &&
           std::isspace(static_cast<unsigned char>(text[at])))
      ++at;
    if (at >= text.size())
      break;
    if (text[at] == '"') {
      const size_t close = text.find('"', at + 1);
      const size_t end = close == std::string_view::npos ? text.size() : close;
      out.emplace_back(std::string(text.substr(at + 1, end - at - 1)));
      at = end + 1;
      continue;
    }
    size_t end = at;
    while (end < text.size() &&
           !std::isspace(static_cast<unsigned char>(text[end])))
      ++end;
    const std::string_view word = text.substr(at, end - at);
    at = end;
    const char *first = word.data();
    const char *last = word.data() + word.size();
    int64_t whole = 0;
    if (auto r = std::from_chars(first, last, whole);
        r.ec == std::errc() && r.ptr == last) {
      if (whole >= std::numeric_limits<int32_t>::min() &&
          whole <= std::numeric_limits<int32_t>::max())
        out.emplace_back(static_cast<int32_t>(whole));
      else
        out.emplace_back(whole);
      continue;
    }
    float real = 0.0f;
    if (auto r = std::from_chars(first, last, real);
        r.ec == std::errc() && r.ptr == last) {
      out.emplace_back(real);
      continue;
    }
    if (word == "true" || word == "false") {
      out.emplace_back(word == "true");
      continue;
    }
    out.emplace_back(std::string(word));
  }
  return out;
}

std::string phOscFormatArguments(std::span<const PhVariant> arguments) {
  std::string out;
  for (const PhVariant &a : arguments) {
    if (!out.empty())
      out += ' ';
    if (!a.isValid() || a.isNull()) {
      out += "nil";
    } else if (a.isBool()) {
      out += a.toBool() ? "true" : "false";
    } else if (a.isInteger()) {
      out += std::to_string(a.toInteger());
    } else if (a.isReal()) {
      // Shortest round-trip, so 0.5 is "0.5" and not "0.500000".
      char buffer[32];
      const auto r = std::to_chars(buffer, buffer + sizeof(buffer),
                                   static_cast<float>(a.toReal()));
      out.append(buffer, r.ptr);
    } else {
      const std::string text = a.toString();
      const bool quote = text.empty() || text.find(' ') != std::string::npos;
      out += quote ? "\"" + text + "\"" : text;
    }
  }
  return out;
}
