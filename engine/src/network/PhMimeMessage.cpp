#include "network/PhMimeMessage.hpp"

#include "core/PhBase64.hpp"
#include "core/PhCharset.hpp"
#include "core/PhString.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <map>
#include <optional>
#include <random>

#include <nlohmann/json.hpp>

namespace {

constexpr size_t kLineLength = 76;
// A message nested deeper than this is read as an attachment.
constexpr int kMaxDepth = 20;

bool isAsciiText(std::string_view s) {
  for (const char c : s) {
    const auto u = static_cast<unsigned char>(c);
    if (u >= 0x80 || (u < 0x20 && c != '\t'))
      return false;
  }
  return true;
}

// A header's value on one line: CR and LF would start a header of the
// writer's choosing.
std::string oneLine(std::string_view value) {
  std::string out;
  out.reserve(value.size());
  for (const char c : value)
    out.push_back(c == '\r' || c == '\n' ? ' ' : c);
  return out;
}

std::string randomHex(size_t bytes) {
  static thread_local std::mt19937_64 generator{
      std::random_device{}() ^
      static_cast<uint64_t>(
          std::chrono::steady_clock::now().time_since_epoch().count())};
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  for (size_t i = 0; i < bytes; ++i) {
    const auto b = static_cast<uint8_t>(generator());
    out.push_back(kHex[b >> 4]);
    out.push_back(kHex[b & 15]);
  }
  return out;
}

int hexValue(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return -1;
}

// ---------------------------------------------------------------- encoding

std::string base64Lines(std::string_view data) {
  const std::string flat = phBase64Encode(
      reinterpret_cast<const uint8_t *>(data.data()), data.size());
  std::string out;
  out.reserve(flat.size() + flat.size() / kLineLength * 2 + 2);
  for (size_t i = 0; i < flat.size(); i += kLineLength) {
    out.append(flat, i, kLineLength);
    out += "\r\n";
  }
  return out;
}

std::string normalizedLines(std::string_view text) {
  std::string out;
  out.reserve(text.size() + text.size() / 32);
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '\r') {
      out += "\r\n";
      if (i + 1 < text.size() && text[i + 1] == '\n')
        ++i;
    } else if (c == '\n')
      out += "\r\n";
    else
      out.push_back(c);
  }
  return out;
}

// Quoted-printable (RFC 2045 6.7) of CRLF text.
std::string quotedPrintable(std::string_view text) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  size_t column = 0;
  const auto put = [&](std::string_view piece) {
    if (column + piece.size() > kLineLength - 1) { // room for a soft '='
      out += "=\r\n";
      column = 0;
    }
    out.append(piece);
    column += piece.size();
  };
  for (size_t i = 0; i < text.size(); ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') {
      out += "\r\n";
      column = 0;
      ++i;
      continue;
    }
    const bool lineEnds = i + 1 == text.size() || text[i + 1] == '\r';
    // Spaces at a line's end are lost on the way; so is a '.' alone at the
    // start of one to some relays, and "From " to mbox.
    const bool literal =
        (c >= 33 && c <= 126 && c != '=' && !(c == '.' && column == 0)) ||
        ((c == ' ' || c == '\t') && !lineEnds);
    if (literal) {
      const char ch = static_cast<char>(c);
      put(std::string_view(&ch, 1));
    } else {
      const char escaped[3] = {'=', kHex[c >> 4], kHex[c & 15]};
      put(std::string_view(escaped, 3));
    }
  }
  return out;
}

// RFC 2047 encoded words for `value`, each at most 75 characters and cut
// between characters, joined by folding whitespace.
std::string encodedWords(std::string_view value) {
  constexpr size_t kMaxBytes = 45; // 60 Base64 characters
  std::string out;
  size_t start = 0;
  while (start < value.size()) {
    size_t end = start;
    while (end < value.size()) {
      size_t next = end + 1;
      while (next < value.size() &&
             (static_cast<unsigned char>(value[next]) & 0xC0) == 0x80)
        ++next;
      if (next - start > kMaxBytes && end > start)
        break;
      end = next;
    }
    if (!out.empty())
      out += "\r\n ";
    out += "=?UTF-8?B?";
    out += phBase64Encode(
        reinterpret_cast<const uint8_t *>(value.data()) + start, end - start);
    out += "?=";
    start = end;
  }
  return out;
}

// Plain words folded at spaces so lines stay near 78 characters.
std::string foldedWords(std::string_view value, size_t used) {
  std::string out;
  size_t column = used;
  size_t start = 0;
  while (start < value.size()) {
    size_t space = value.find(' ', start + 1);
    if (space == std::string_view::npos)
      space = value.size();
    const std::string_view word = value.substr(start, space - start);
    if (column + word.size() > 78 && !out.empty() && word.front() == ' ') {
      out += "\r\n";
      column = 0;
    }
    out.append(word);
    column += word.size();
    start = space;
  }
  return out;
}

bool needsEncoding(std::string_view value) {
  return !isAsciiText(value) || value.find("=?") != std::string_view::npos;
}

std::string quotedName(std::string_view name) {
  static constexpr std::string_view kSpecials = "()<>[]:;@\\,.\"";
  if (name.find_first_of(kSpecials) == std::string_view::npos)
    return std::string(name);
  std::string out = "\"";
  for (const char c : name) {
    if (c == '"' || c == '\\')
      out.push_back('\\');
    out.push_back(c);
  }
  out.push_back('"');
  return out;
}

std::string cleanAddress(std::string_view address) {
  std::string out;
  for (const char c : address)
    if (c != '\r' && c != '\n' && c != '<' && c != '>' && c != ' ' &&
        c != '\t' && c != ',')
      out.push_back(c);
  return out;
}

std::string writtenAddress(const PhMailAddress &address) {
  const std::string name = oneLine(address.name);
  const std::string mailbox = cleanAddress(address.address);
  if (PhString::trim(name).empty())
    return mailbox;
  const std::string shown =
      needsEncoding(name) ? encodedWords(name) : quotedName(name);
  return shown + " <" + mailbox + ">";
}

std::string writtenAddresses(const std::vector<PhMailAddress> &addresses) {
  std::string out;
  for (const auto &address : addresses) {
    if (address.address.empty())
      continue;
    if (!out.empty())
      out += ",\r\n ";
    out += writtenAddress(address);
  }
  return out;
}

std::string percentEncoded(std::string_view value) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  for (const char c : value) {
    const auto u = static_cast<unsigned char>(c);
    if ((u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') ||
        (u >= 'a' && u <= 'z') || c == '.' || c == '-' || c == '_')
      out.push_back(c);
    else {
      out.push_back('%');
      out.push_back(kHex[u >> 4]);
      out.push_back(kHex[u & 15]);
    }
  }
  return out;
}

// `name="..."`, and for a name not in ASCII also RFC 2231's `name*=` (which
// newer readers prefer) and an encoded word in the old one (which Outlook
// reads).
std::string nameParameter(std::string_view key, std::string_view name) {
  const std::string clean = oneLine(name);
  if (!needsEncoding(clean)) {
    std::string quoted;
    for (const char c : clean) {
      if (c == '"' || c == '\\')
        quoted.push_back('\\');
      quoted.push_back(c);
    }
    return std::string(key) + "=\"" + quoted + "\"";
  }
  std::string words = encodedWords(clean);
  // One parameter value cannot be folded across lines.
  std::erase(words, '\r');
  std::erase(words, '\n');
  return std::string(key) + "*=UTF-8''" + percentEncoded(clean) + ";\r\n " +
         std::string(key) + "=\"" + words + "\"";
}

struct Part {
  std::string headers; // CRLF lines
  std::string body;
};

std::string written(const Part &part) {
  return part.headers + "\r\n" + part.body;
}

Part textPart(std::string_view text, std::string_view subtype) {
  const std::string lines = normalizedLines(text);
  // 7-bit lines of at most 998 characters go as they are.
  bool plain = true;
  size_t column = 0;
  for (const char c : lines) {
    const auto u = static_cast<unsigned char>(c);
    if (c == '\n') {
      column = 0;
      continue;
    }
    if (u >= 0x80 || (u < 0x20 && c != '\t' && c != '\r') || ++column > 998) {
      plain = false;
      break;
    }
  }
  Part part;
  part.headers = "Content-Type: text/" + std::string(subtype) +
                 "; charset=UTF-8\r\nContent-Transfer-Encoding: " +
                 (plain ? "7bit" : "quoted-printable") + "\r\n";
  part.body = plain ? lines : quotedPrintable(lines);
  return part;
}

Part attachmentPart(const PhMailAttachment &attachment) {
  std::string type = oneLine(attachment.contentType);
  if (type.find('/') == std::string::npos)
    type = "application/octet-stream";
  const bool inlined = !attachment.contentId.empty();
  Part part;
  part.headers = "Content-Type: " + type;
  if (!attachment.name.empty())
    part.headers += ";\r\n " + nameParameter("name", attachment.name);
  part.headers += "\r\nContent-Transfer-Encoding: base64\r\n";
  part.headers += inlined ? "Content-Disposition: inline"
                          : "Content-Disposition: attachment";
  if (!attachment.name.empty())
    part.headers += ";\r\n " + nameParameter("filename", attachment.name);
  part.headers += "\r\n";
  if (inlined)
    part.headers +=
        "Content-ID: <" + cleanAddress(attachment.contentId) + ">\r\n";
  part.body = base64Lines(attachment.data);
  return part;
}

Part multipart(std::string_view subtype, const std::vector<Part> &parts) {
  // "=_" cannot start a line of Base64 or quoted-printable.
  const std::string boundary = "=_ph_" + randomHex(12);
  Part out;
  out.headers = "Content-Type: multipart/" + std::string(subtype) +
                ";\r\n boundary=\"" + boundary + "\"\r\n";
  for (const auto &part : parts)
    out.body += "--" + boundary + "\r\n" + written(part) + "\r\n";
  out.body += "--" + boundary + "--\r\n";
  return out;
}

std::string domainOf(std::string_view address) {
  const size_t at = address.rfind('@');
  const std::string domain =
      at == std::string_view::npos ? "" : cleanAddress(address.substr(at + 1));
  return domain.empty() ? "localhost" : domain;
}

// ---------------------------------------------------------------- decoding

struct Header {
  std::string name;
  std::string value; // unfolded, as on the wire
};

// The headers and where the body starts. Takes CRLF or bare LF lines.
std::vector<Header> readHeaders(std::string_view raw, size_t &bodyStart) {
  std::vector<Header> headers;
  size_t at = 0;
  bodyStart = raw.size();
  while (at < raw.size()) {
    size_t end = raw.find('\n', at);
    if (end == std::string_view::npos)
      end = raw.size();
    std::string_view line = raw.substr(at, end - at);
    if (line.ends_with('\r'))
      line.remove_suffix(1);
    const size_t next = std::min(end + 1, raw.size());
    if (line.empty()) {
      bodyStart = next;
      break;
    }
    if ((line.front() == ' ' || line.front() == '\t') && !headers.empty()) {
      headers.back().value += line;
    } else if (const size_t colon = line.find(':');
               colon != std::string_view::npos && colon > 0) {
      headers.push_back({std::string(PhString::trim(line.substr(0, colon))),
                         std::string(line.substr(colon + 1))});
    } else if (headers.empty()) {
      // Not a header at all: there are none, and this is the body.
      bodyStart = 0;
      break;
    }
    at = next;
  }
  for (auto &header : headers)
    header.value = std::string(PhString::trim(header.value));
  return headers;
}

std::string_view headerValue(const std::vector<Header> &headers,
                             std::string_view name) {
  for (const auto &header : headers)
    if (PhString::equalsIgnoreCase(header.name, name))
      return header.value;
  return {};
}

std::string decodeQuotedPrintable(std::string_view text, bool inHeader) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '_' && inHeader) {
      out.push_back(' ');
    } else if (c == '=') {
      if (i + 2 < text.size() && hexValue(text[i + 1]) >= 0 &&
          hexValue(text[i + 2]) >= 0) {
        out.push_back(static_cast<char>(hexValue(text[i + 1]) * 16 +
                                        hexValue(text[i + 2])));
        i += 2;
        continue;
      }
      // A soft break: '=' then (spaces and) the line's end.
      size_t j = i + 1;
      while (j < text.size() && (text[j] == ' ' || text[j] == '\t'))
        ++j;
      if (j < text.size() && text[j] == '\r')
        ++j;
      if (j < text.size() && text[j] == '\n') {
        i = j;
        continue;
      }
      if (j >= text.size()) {
        i = j;
        continue;
      }
      out.push_back(c); // not an escape: kept as it was
    } else {
      out.push_back(c);
    }
  }
  return out;
}

// Base64 that tolerates what mail does to it: line breaks, stray characters,
// a missing pad.
std::string decodeBase64Loosely(std::string_view text) {
  std::string clean;
  clean.reserve(text.size());
  for (const char c : text) {
    if (c == '=')
      break;
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '+' || c == '/')
      clean.push_back(c);
  }
  if (clean.size() % 4 == 1) // a lone character is not a byte
    clean.pop_back();
  while (clean.size() % 4 != 0)
    clean.push_back('=');
  return phBase64Decode(clean).value_or(std::string());
}

std::string toUtf8(std::string_view bytes, std::string_view charset) {
  if (auto text = phToUtf8(bytes, charset))
    return std::move(*text);
  return phValidUtf8(bytes);
}

struct Word {
  std::string charset;
  std::string bytes;
};

// One encoded word at `at` ("=?charset?enc?text?="), or nullopt.
std::optional<Word> encodedWordAt(std::string_view s, size_t at, size_t &end) {
  if (s.substr(at, 2) != "=?")
    return std::nullopt;
  const size_t q1 = s.find('?', at + 2);
  if (q1 == std::string_view::npos || q1 + 2 >= s.size() || s[q1 + 2] != '?')
    return std::nullopt;
  const char encoding =
      static_cast<char>(std::toupper(static_cast<unsigned char>(s[q1 + 1])));
  if (encoding != 'B' && encoding != 'Q')
    return std::nullopt;
  const size_t close = s.find("?=", q1 + 3);
  if (close == std::string_view::npos)
    return std::nullopt;
  std::string charset(s.substr(at + 2, q1 - at - 2));
  // RFC 2231 lets a language follow: "UTF-8*ja".
  if (const size_t star = charset.find('*'); star != std::string::npos)
    charset.resize(star);
  const std::string_view text = s.substr(q1 + 3, close - q1 - 3);
  end = close + 2;
  return Word{PhString::toLower(charset),
              encoding == 'B' ? decodeBase64Loosely(text)
                              : decodeQuotedPrintable(text, true)};
}

std::string decodeWords(std::string_view value) {
  std::string out;
  std::string pendingBytes;
  std::string pendingCharset;
  const auto flush = [&] {
    if (!pendingBytes.empty() || !pendingCharset.empty())
      out += toUtf8(pendingBytes, pendingCharset);
    pendingBytes.clear();
    pendingCharset.clear();
  };
  bool lastWasWord = false;
  size_t i = 0;
  while (i < value.size()) {
    size_t end = 0;
    if (auto word = encodedWordAt(value, i, end)) {
      // A writer may cut a character between two words: words in one
      // charset are read together.
      if (word->charset != pendingCharset)
        flush();
      pendingCharset = word->charset;
      pendingBytes += word->bytes;
      lastWasWord = true;
      i = end;
      continue;
    }
    if (lastWasWord) {
      // Whitespace between two encoded words is not part of the text.
      size_t j = i;
      while (j < value.size() && (value[j] == ' ' || value[j] == '\t'))
        ++j;
      size_t probe = 0;
      if (j > i && encodedWordAt(value, j, probe)) {
        i = j;
        continue;
      }
    }
    flush();
    lastWasWord = false;
    // Plain text runs to the next "=?".
    size_t next = value.find("=?", i + 1);
    if (next == std::string_view::npos)
      next = value.size();
    out += phValidUtf8(value.substr(i, next - i));
    i = next;
  }
  flush();
  return out;
}

struct ContentType {
  std::string type = "text/plain";
  std::map<std::string, std::string> parameters; // names in lower case
};

std::string unquoted(std::string_view value) {
  value = PhString::trim(value);
  if (value.size() < 2 || value.front() != '"')
    return std::string(value);
  std::string out;
  for (size_t i = 1; i < value.size(); ++i) {
    if (value[i] == '\\' && i + 1 < value.size())
      out.push_back(value[++i]);
    else if (value[i] == '"')
      break;
    else
      out.push_back(value[i]);
  }
  return out;
}

std::string percentDecoded(std::string_view value) {
  std::string out;
  for (size_t i = 0; i < value.size(); ++i) {
    if (value[i] == '%' && i + 2 < value.size() &&
        hexValue(value[i + 1]) >= 0 && hexValue(value[i + 2]) >= 0) {
      out.push_back(static_cast<char>(hexValue(value[i + 1]) * 16 +
                                      hexValue(value[i + 2])));
      i += 2;
    } else
      out.push_back(value[i]);
  }
  return out;
}

// "type/sub; a=1; b*=UTF-8''%E3%81%82; c*0=x; c*1=y" with RFC 2231's
// continuations and character sets put together.
ContentType parseContentType(std::string_view value, std::string fallback) {
  ContentType result;
  // Split at ';' outside quotes.
  std::vector<std::string_view> pieces;
  bool quoted = false;
  size_t start = 0;
  for (size_t i = 0; i <= value.size(); ++i) {
    if (i < value.size() && value[i] == '"' && (i == 0 || value[i - 1] != '\\'))
      quoted = !quoted;
    if (i == value.size() || (value[i] == ';' && !quoted)) {
      pieces.push_back(value.substr(start, i - start));
      start = i + 1;
    }
  }
  const std::string type = PhString::toLower(PhString::trim(pieces.front()));
  result.type =
      type.find('/') == std::string::npos ? std::move(fallback) : type;

  struct Section {
    bool extended;
    std::string text;
  };
  std::map<std::string, std::map<int, Section>> continued;
  for (size_t i = 1; i < pieces.size(); ++i) {
    const size_t equals = pieces[i].find('=');
    if (equals == std::string_view::npos)
      continue;
    std::string name =
        PhString::toLower(PhString::trim(pieces[i].substr(0, equals)));
    const std::string_view raw = PhString::trim(pieces[i].substr(equals + 1));
    bool extended = false;
    if (name.ends_with('*')) {
      extended = true;
      name.pop_back();
    }
    int index = -1;
    if (const size_t star = name.find('*'); star != std::string::npos) {
      try {
        index = std::stoi(name.substr(star + 1));
      } catch (...) {
        continue;
      }
      name.resize(star);
    }
    if (index < 0 && !extended) {
      result.parameters[name] = unquoted(raw);
      continue;
    }
    continued[name][std::max(index, 0)] = {extended, unquoted(raw)};
  }
  for (const auto &[name, sections] : continued) {
    std::string charset;
    std::string bytes;
    bool first = true;
    for (const auto &[index, section] : sections) {
      std::string_view text = section.text;
      if (section.extended && first) {
        // charset'language'value
        const size_t q1 = text.find('\'');
        const size_t q2 = q1 == std::string_view::npos
                              ? std::string_view::npos
                              : text.find('\'', q1 + 1);
        if (q2 != std::string_view::npos) {
          charset = std::string(text.substr(0, q1));
          text = text.substr(q2 + 1);
        }
      }
      bytes += section.extended ? percentDecoded(text) : std::string(text);
      first = false;
    }
    result.parameters[name] =
        charset.empty() ? phValidUtf8(bytes) : toUtf8(bytes, charset);
  }
  return result;
}

std::string decodeTransfer(std::string_view body, std::string_view encoding) {
  const std::string lower = PhString::toLower(PhString::trim(encoding));
  if (lower == "base64")
    return decodeBase64Loosely(body);
  if (lower == "quoted-printable")
    return decodeQuotedPrintable(body, false);
  return std::string(body);
}

// RFC 3676: lines ending in a space go on in the next one.
std::string unflowed(std::string_view text, bool deleteSpace) {
  std::string out;
  size_t start = 0;
  bool joining = false;
  while (start <= text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string_view::npos)
      end = text.size();
    std::string_view line = text.substr(start, end - start);
    if (line.ends_with('\r'))
      line.remove_suffix(1);
    const bool signature = line == "-- ";
    size_t depth = 0;
    while (depth < line.size() && line[depth] == '>')
      ++depth;
    std::string_view content = line.substr(depth);
    if (content.starts_with(' ')) // space-stuffed
      content.remove_prefix(1);
    const bool flowed = !signature && content.ends_with(' ');
    if (flowed && deleteSpace)
      content.remove_suffix(1);
    if (!joining && depth > 0)
      out.append(line.substr(0, depth)).push_back(' ');
    out.append(content);
    joining = flowed;
    if (!flowed && end < text.size())
      out.push_back('\n');
    if (end >= text.size())
      break;
    start = end + 1;
  }
  return out;
}

// Text with its line ends as LF, the way the rest of the engine has text.
std::string lfLines(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\r') {
      out.push_back('\n');
      if (i + 1 < text.size() && text[i + 1] == '\n')
        ++i;
    } else
      out.push_back(text[i]);
  }
  return out;
}

class Reader {
public:
  explicit Reader(PhMailMessage &message) : _message(message) {}

  void read(std::string_view raw, int depth, bool top) {
    size_t bodyStart = 0;
    const auto headers = readHeaders(raw, bodyStart);
    const std::string_view body = raw.substr(bodyStart);
    if (top)
      readTop(headers);

    const std::string fallback = _inDigest ? "message/rfc822" : "text/plain";
    const auto type =
        parseContentType(headerValue(headers, "Content-Type"), fallback);
    const std::string_view disposition =
        headerValue(headers, "Content-Disposition");
    const auto dispositionInfo =
        parseContentType(std::string("x/") + std::string(disposition), "x/x");
    const bool isAttachment =
        PhString::toLower(disposition).starts_with("attachment");

    if (type.type.starts_with("multipart/") && depth < kMaxDepth) {
      const auto boundary = type.parameters.find("boundary");
      if (boundary != type.parameters.end() && !boundary->second.empty()) {
        const bool digest = type.type == "multipart/digest";
        const bool wasDigest = _inDigest;
        _inDigest = digest;
        for (const auto part : split(body, boundary->second))
          read(part, depth + 1, false);
        _inDigest = wasDigest;
        return;
      }
    }

    std::string name;
    if (const auto found = dispositionInfo.parameters.find("filename");
        found != dispositionInfo.parameters.end())
      name = decodeWords(found->second);
    else if (const auto named = type.parameters.find("name");
             named != type.parameters.end())
      name = decodeWords(named->second);

    const std::string data =
        decodeTransfer(body, headerValue(headers, "Content-Transfer-Encoding"));
    const bool isText = type.type == "text/plain" || type.type == "text/html";
    if (isText && !isAttachment && name.empty()) {
      const auto charset = type.parameters.find("charset");
      std::string text =
          toUtf8(data, charset == type.parameters.end() ? "us-ascii"
                                                        : charset->second);
      if (type.type == "text/plain") {
        const auto format = type.parameters.find("format");
        if (format != type.parameters.end() &&
            PhString::equalsIgnoreCase(format->second, "flowed")) {
          const auto delsp = type.parameters.find("delsp");
          text = unflowed(text,
                          delsp != type.parameters.end() &&
                              PhString::equalsIgnoreCase(delsp->second, "yes"));
        }
        append(_message.text, lfLines(text));
      } else {
        append(_message.html, lfLines(text));
      }
      return;
    }

    PhMailAttachment attachment;
    attachment.name = name;
    attachment.contentType = type.type;
    attachment.data = data;
    std::string id(PhString::trim(headerValue(headers, "Content-ID")));
    if (id.size() >= 2 && id.front() == '<' && id.back() == '>')
      id = id.substr(1, id.size() - 2);
    if (!isAttachment)
      attachment.contentId = id;
    if (attachment.name.empty() && type.type == "message/rfc822")
      attachment.name = "message.eml";
    _message.attachments.push_back(std::move(attachment));
  }

private:
  // A second body of one kind (a mixed message with text parts between
  // pictures) follows the first.
  static void append(std::string &to, const std::string &text) {
    if (!to.empty() && !text.empty())
      to += "\n";
    to += text;
  }

  static std::vector<std::string_view> split(std::string_view body,
                                             const std::string &boundary) {
    std::vector<std::string_view> parts;
    const std::string marker = "--" + boundary;
    size_t partStart = std::string_view::npos;
    size_t at = 0;
    while (at <= body.size()) {
      size_t end = body.find('\n', at);
      if (end == std::string_view::npos)
        end = body.size();
      std::string_view line = body.substr(at, end - at);
      if (line.ends_with('\r'))
        line.remove_suffix(1);
      if (line.starts_with(marker)) {
        const std::string_view rest =
            PhString::trim(line.substr(marker.size()));
        if (rest.empty() || rest == "--") {
          if (partStart != std::string_view::npos) {
            // The line break before the boundary belongs to the boundary.
            size_t partEnd = at;
            if (partEnd > partStart && body[partEnd - 1] == '\n')
              --partEnd;
            if (partEnd > partStart && body[partEnd - 1] == '\r')
              --partEnd;
            parts.push_back(body.substr(partStart, partEnd - partStart));
          }
          if (rest == "--")
            return parts;
          partStart = std::min(end + 1, body.size());
        }
      }
      if (end >= body.size())
        break;
      at = end + 1;
    }
    // No closing boundary: what was begun is still a part.
    if (partStart != std::string_view::npos && partStart < body.size())
      parts.push_back(body.substr(partStart));
    return parts;
  }

  void readTop(const std::vector<Header> &headers) {
    for (const auto &header : headers)
      _message.headers.emplace_back(header.name, decodeWords(header.value));
    const auto addresses = [&](std::string_view name) {
      return phParseMailAddresses(headerValue(headers, name));
    };
    if (auto from = addresses("From"); !from.empty())
      _message.from = from.front();
    _message.to = addresses("To");
    _message.cc = addresses("Cc");
    _message.replyTo = addresses("Reply-To");
    _message.subject = decodeWords(headerValue(headers, "Subject"));
    _message.date = phParseMailDate(headerValue(headers, "Date"));
    const auto ids = [](std::string_view value) {
      std::vector<std::string> out;
      size_t at = 0;
      while ((at = value.find('<', at)) != std::string_view::npos) {
        const size_t end = value.find('>', at);
        if (end == std::string_view::npos)
          break;
        out.emplace_back(value.substr(at + 1, end - at - 1));
        at = end + 1;
      }
      if (out.empty() && !PhString::trim(value).empty())
        out.emplace_back(PhString::trim(value));
      return out;
    };
    if (auto id = ids(headerValue(headers, "Message-ID")); !id.empty())
      _message.messageId = id.front();
    if (auto id = ids(headerValue(headers, "In-Reply-To")); !id.empty())
      _message.inReplyTo = id.front();
    _message.references = ids(headerValue(headers, "References"));
  }

  PhMailMessage &_message;
  bool _inDigest = false;
};

// ------------------------------------------------------------------- dates

// Days from 1970-01-01 to a civil date (H. Hinnant's algorithm).
int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const auto yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

void civilFromDays(int64_t z, int64_t &y, unsigned &m, unsigned &d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const auto doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = static_cast<int64_t>(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp < 10 ? mp + 3 : mp - 9;
  y += m <= 2;
}

constexpr std::array<std::string_view, 12> kMonths = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
constexpr std::array<std::string_view, 7> kWeekdays = {
    "Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed"};

} // namespace

std::string PhMailAddress::toString() const {
  return name.empty() ? address : quotedName(name) + " <" + address + ">";
}

std::string PhMailMessage::header(std::string_view name) const {
  for (const auto &[key, value] : headers)
    if (PhString::equalsIgnoreCase(key, name))
      return value;
  return {};
}

std::string phWriteMime(const PhMailMessage &message) {
  std::string out;
  const auto put = [&](std::string_view name, const std::string &value) {
    if (!value.empty())
      out += std::string(name) + ": " + value + "\r\n";
  };
  const auto putText = [&](std::string_view name, std::string_view value) {
    const std::string line = oneLine(value);
    if (line.empty())
      return;
    out += std::string(name) + ": " +
           (needsEncoding(line) ? encodedWords(line)
                                : foldedWords(line, name.size() + 2)) +
           "\r\n";
  };

  put("Date", phFormatMailDate(
                  message.date != 0
                      ? message.date
                      : std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count()));
  put("From", writtenAddress(message.from));
  put("Reply-To", writtenAddresses(message.replyTo));
  put("To", writtenAddresses(message.to));
  put("Cc", writtenAddresses(message.cc));
  putText("Subject", message.subject);
  const std::string id = message.messageId.empty()
                             ? phMakeMessageId(message.from.address)
                             : cleanAddress(message.messageId);
  put("Message-ID", "<" + id + ">");
  if (!message.inReplyTo.empty())
    put("In-Reply-To", "<" + cleanAddress(message.inReplyTo) + ">");
  std::string references;
  for (const auto &reference : message.references)
    references +=
        (references.empty() ? "<" : "\r\n <") + cleanAddress(reference) + ">";
  put("References", references);
  put("MIME-Version", "1.0");

  static constexpr std::array<std::string_view, 14> kOwn = {
      "date",
      "from",
      "reply-to",
      "to",
      "cc",
      "bcc",
      "subject",
      "message-id",
      "in-reply-to",
      "references",
      "mime-version",
      "content-type",
      "content-transfer-encoding",
      "content-disposition"};
  for (const auto &[name, value] : message.headers) {
    std::string key = oneLine(name);
    std::erase_if(key, [](char c) { return c == ':' || c == ' '; });
    if (key.empty() ||
        std::ranges::find(kOwn, PhString::toLower(key)) != kOwn.end())
      continue;
    putText(key, value);
  }

  std::vector<Part> related;
  std::vector<Part> attached;
  for (const auto &attachment : message.attachments)
    (attachment.contentId.empty() || message.html.empty() ? attached : related)
        .push_back(attachmentPart(attachment));

  std::optional<Part> body;
  std::optional<Part> html;
  if (!message.html.empty()) {
    html = textPart(message.html, "html");
    if (!related.empty()) {
      related.insert(related.begin(), *html);
      html = multipart("related", related);
    }
  }
  if (!message.text.empty() || !html)
    body = textPart(message.text, "plain");
  Part content = body && html ? multipart("alternative", {*body, *html})
                 : body       ? *body
                              : *html;
  if (!attached.empty()) {
    attached.insert(attached.begin(), content);
    content = multipart("mixed", attached);
  }
  return out + written(content);
}

PhMailMessage phReadMime(std::string_view raw) {
  PhMailMessage message;
  Reader(message).read(raw, 0, true);
  if (message.text.empty() && !message.html.empty())
    message.text = phHtmlToText(message.html);
  return message;
}

std::string phMakeMessageId(std::string_view fromAddress) {
  return randomHex(16) + "@" + domainOf(fromAddress);
}

std::string phContentTypeFor(std::string_view fileName) {
  static const std::map<std::string, std::string, std::less<>> kTypes = {
      {"png", "image/png"},         {"jpg", "image/jpeg"},
      {"jpeg", "image/jpeg"},       {"gif", "image/gif"},
      {"webp", "image/webp"},       {"svg", "image/svg+xml"},
      {"pdf", "application/pdf"},   {"zip", "application/zip"},
      {"json", "application/json"}, {"txt", "text/plain"},
      {"csv", "text/csv"},          {"html", "text/html"},
      {"htm", "text/html"},         {"md", "text/markdown"},
      {"wav", "audio/wav"},         {"mp3", "audio/mpeg"},
      {"ogg", "audio/ogg"},         {"mp4", "video/mp4"},
      {"mov", "video/quicktime"},   {"glb", "model/gltf-binary"}};
  const size_t dot = fileName.rfind('.');
  if (dot != std::string_view::npos) {
    const auto found = kTypes.find(PhString::toLower(fileName.substr(dot + 1)));
    if (found != kTypes.end())
      return found->second;
  }
  return "application/octet-stream";
}

std::vector<PhMailAddress> phParseMailAddresses(std::string_view text) {
  std::vector<PhMailAddress> out;
  // Split at ',' (and a group's ':' and ';') outside quotes, angle brackets
  // and comments.
  std::vector<std::string> items;
  std::string current;
  bool quoted = false;
  int angle = 0;
  int comment = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '\\' && (quoted || comment > 0) && i + 1 < text.size()) {
      current.push_back(c);
      current.push_back(text[++i]);
      continue;
    }
    if (!quoted && comment == 0 && c == '<')
      ++angle;
    else if (!quoted && comment == 0 && c == '>')
      angle = std::max(0, angle - 1);
    else if (!quoted && angle == 0 && c == '(')
      ++comment;
    else if (!quoted && angle == 0 && c == ')')
      comment = std::max(0, comment - 1);
    else if (comment == 0 && angle == 0 && c == '"')
      quoted = !quoted;
    else if (!quoted && angle == 0 && comment == 0 && (c == ',' || c == ';')) {
      items.push_back(current);
      current.clear();
      continue;
    } else if (!quoted && angle == 0 && comment == 0 && c == ':') {
      current.clear(); // "Group name:" names a group, not anyone in it
      continue;
    }
    current.push_back(c);
  }
  items.push_back(current);

  for (const auto &item : items) {
    const std::string_view trimmed = PhString::trim(item);
    if (trimmed.empty())
      continue;
    PhMailAddress address;
    const size_t open = trimmed.rfind('<');
    const size_t close = trimmed.rfind('>');
    if (open != std::string_view::npos && close != std::string_view::npos &&
        close > open) {
      address.address = std::string(
          PhString::trim(trimmed.substr(open + 1, close - open - 1)));
      address.name =
          decodeWords(unquoted(PhString::trim(trimmed.substr(0, open))));
    } else {
      // "a@x (Name)": the comment is the old way to give a name.
      std::string_view bare = trimmed;
      if (const size_t paren = bare.find('(');
          paren != std::string_view::npos) {
        const size_t end = bare.rfind(')');
        if (end != std::string_view::npos && end > paren)
          address.name = decodeWords(bare.substr(paren + 1, end - paren - 1));
        bare = PhString::trim(bare.substr(0, paren));
      }
      address.address = std::string(bare);
    }
    if (!address.address.empty())
      out.push_back(std::move(address));
  }
  return out;
}

bool phIsMailAddress(std::string_view address) {
  const size_t at = address.find('@');
  if (at == 0 || at == std::string_view::npos || at + 1 >= address.size() ||
      address.find('@', at + 1) != std::string_view::npos)
    return false;
  for (const char c : address) {
    const auto u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u == 0x7F || c == '<' || c == '>' || c == ',' ||
        c == ';' || c == '"' || c == '(' || c == ')' || c == '\\')
      return false;
  }
  return address.substr(at + 1).find('.') != std::string_view::npos ||
         address.substr(at + 1) == "localhost";
}

std::string phDecodeMailHeader(std::string_view value) {
  return decodeWords(value);
}

std::string phEncodeMailHeader(std::string_view value) {
  const std::string line = oneLine(value);
  return needsEncoding(line) ? encodedWords(line) : line;
}

std::string phHtmlToText(std::string_view html) {
  std::string out;
  const auto trimSpaces = [&] {
    while (!out.empty() && out.back() == ' ')
      out.pop_back();
  };
  // A new line unless at the start of one.
  const auto lineBreak = [&] {
    trimSpaces();
    if (!out.empty() && out.back() != '\n')
      out.push_back('\n');
  };
  // An empty line between blocks.
  const auto paragraph = [&] {
    lineBreak();
    if (!out.empty() && !out.ends_with("\n\n"))
      out.push_back('\n');
  };
  const auto space = [&] {
    if (!out.empty() && out.back() != ' ' && out.back() != '\n')
      out.push_back(' ');
  };
  static constexpr std::array<std::string_view, 3> kHidden = {"script", "style",
                                                              "head"};
  static constexpr std::array<std::string_view, 15> kParagraphs = {
      "p",  "h1",    "h2",         "h3",  "h4", "h5",      "h6",     "ul",
      "ol", "table", "blockquote", "pre", "hr", "section", "article"};
  static constexpr std::array<std::string_view, 3> kLines = {"div", "li", "tr"};
  size_t i = 0;
  while (i < html.size()) {
    const char c = html[i];
    if (c == '<') {
      if (html.substr(i, 4) == "<!--") {
        const size_t end = html.find("-->", i + 4);
        i = end == std::string_view::npos ? html.size() : end + 3;
        continue;
      }
      const size_t end = html.find('>', i);
      if (end == std::string_view::npos)
        break;
      std::string_view tag = html.substr(i + 1, end - i - 1);
      const bool closing = tag.starts_with('/');
      if (closing)
        tag.remove_prefix(1);
      size_t nameEnd = 0;
      while (nameEnd < tag.size() &&
             (std::isalnum(static_cast<unsigned char>(tag[nameEnd]))))
        ++nameEnd;
      const std::string name = PhString::toLower(tag.substr(0, nameEnd));
      i = end + 1;
      if (!closing && std::ranges::find(kHidden, name) != kHidden.end()) {
        const std::string close = "</" + name;
        size_t at = i;
        while (at < html.size()) {
          at = html.find("</", at);
          if (at == std::string_view::npos)
            break;
          if (PhString::equalsIgnoreCase(html.substr(at, close.size()), close))
            break;
          at += 2;
        }
        if (at == std::string_view::npos) {
          i = html.size();
        } else {
          const size_t gt = html.find('>', at);
          i = gt == std::string_view::npos ? html.size() : gt + 1;
        }
        continue;
      }
      if (name == "br") {
        trimSpaces();
        if (!out.empty())
          out.push_back('\n');
      } else if (std::ranges::find(kParagraphs, name) != kParagraphs.end()) {
        paragraph();
      } else if (std::ranges::find(kLines, name) != kLines.end()) {
        lineBreak();
        if (name == "li" && !closing)
          out += "- ";
      } else if (name == "td" || name == "th") {
        space();
      }
      continue;
    }
    if (c == '&') {
      const size_t semi = html.find(';', i);
      if (semi != std::string_view::npos && semi - i <= 10) {
        const std::string_view entity = html.substr(i + 1, semi - i - 1);
        uint32_t code = 0;
        if (entity.starts_with('#')) {
          const bool hex =
              entity.size() > 1 && (entity[1] == 'x' || entity[1] == 'X');
          for (const char d : entity.substr(hex ? 2 : 1)) {
            const int v =
                hex ? hexValue(d) : (d >= '0' && d <= '9' ? d - '0' : -1);
            if (v < 0) {
              code = 0;
              break;
            }
            code = code * (hex ? 16 : 10) + static_cast<uint32_t>(v);
            if (code > 0x10FFFF)
              break;
          }
        } else {
          static const std::map<std::string_view, uint32_t> kNamed = {
              {"amp", '&'},      {"lt", '<'},       {"gt", '>'},
              {"quot", '"'},     {"apos", '\''},    {"nbsp", ' '},
              {"copy", 0xA9},    {"reg", 0xAE},     {"hellip", 0x2026},
              {"mdash", 0x2014}, {"ndash", 0x2013}, {"yen", 0xA5},
              {"euro", 0x20AC},  {"laquo", 0xAB},   {"raquo", 0xBB},
              {"rsquo", 0x2019}, {"lsquo", 0x2018}, {"rdquo", 0x201D},
              {"ldquo", 0x201C}, {"bull", 0x2022},  {"middot", 0xB7},
              {"times", 0xD7}};
          const auto found = kNamed.find(entity);
          if (found != kNamed.end())
            code = found->second;
        }
        if (code > 0 && code <= 0x10FFFF &&
            !(code >= 0xD800 && code <= 0xDFFF)) {
          if (code < 0x80)
            out.push_back(static_cast<char>(code));
          else if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
          } else if (code < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
          } else {
            out.push_back(static_cast<char>(0xF0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
          }
          i = semi + 1;
          continue;
        }
      }
    }
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      space();
      ++i;
      continue;
    }
    out.push_back(c);
    ++i;
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '\n'))
    out.pop_back();
  return out;
}

std::string phFormatMailDate(int64_t seconds) {
  const int64_t days =
      seconds >= 0 ? seconds / 86400 : (seconds - 86399) / 86400;
  const int64_t inDay = seconds - days * 86400;
  int64_t year;
  unsigned month, day;
  civilFromDays(days, year, month, day);
  const auto weekday = static_cast<size_t>(((days % 7) + 7) % 7);
  char buffer[64];
  std::snprintf(
      buffer, sizeof(buffer), "%s, %02u %s %04lld %02d:%02d:%02d +0000",
      kWeekdays[weekday].data(), day, kMonths[month - 1].data(),
      static_cast<long long>(year), static_cast<int>(inDay / 3600),
      static_cast<int>(inDay / 60 % 60), static_cast<int>(inDay % 60));
  return buffer;
}

int64_t phParseMailDate(std::string_view text) {
  // Tokens: [weekday,] day month year hh:mm[:ss] zone, with comments and
  // obsolete zone names.
  std::string cleaned;
  int comment = 0;
  for (const char c : text) {
    if (c == '(')
      ++comment;
    else if (c == ')')
      comment = std::max(0, comment - 1);
    else if (comment == 0)
      cleaned.push_back(c == ',' ? ' ' : c);
  }
  std::vector<std::string> tokens;
  for (size_t at = 0; at < cleaned.size();) {
    while (at < cleaned.size() &&
           std::isspace(static_cast<unsigned char>(cleaned[at])))
      ++at;
    size_t end = at;
    while (end < cleaned.size() &&
           !std::isspace(static_cast<unsigned char>(cleaned[end])))
      ++end;
    if (end > at)
      tokens.emplace_back(cleaned.substr(at, end - at));
    at = end;
  }
  if (!tokens.empty() && std::isalpha(static_cast<unsigned char>(tokens[0][0])))
    tokens.erase(tokens.begin()); // the weekday
  if (tokens.size() < 4)
    return 0;
  const auto number = [](const std::string &s, int &out) {
    if (s.empty() || s.size() > 4)
      return false;
    out = 0;
    for (const char c : s) {
      if (c < '0' || c > '9')
        return false;
      out = out * 10 + (c - '0');
    }
    return true;
  };
  int day = 0, year = 0;
  if (!number(tokens[0], day) || day < 1 || day > 31)
    return 0;
  const auto month = std::ranges::find_if(kMonths, [&](std::string_view m) {
    return PhString::equalsIgnoreCase(m, tokens[1].substr(0, 3));
  });
  if (month == kMonths.end() || !number(tokens[2], year))
    return 0;
  if (tokens[2].size() <= 2)
    year += year < 50 ? 2000 : 1900;
  else if (tokens[2].size() == 3)
    year += 1900;
  int hour = 0, minute = 0, second = 0;
  {
    const std::string &time = tokens[3];
    const size_t c1 = time.find(':');
    const size_t c2 =
        c1 == std::string::npos ? std::string::npos : time.find(':', c1 + 1);
    if (c1 == std::string::npos || !number(time.substr(0, c1), hour) ||
        !number(time.substr(c1 + 1, c2 == std::string::npos ? std::string::npos
                                                            : c2 - c1 - 1),
                minute) ||
        (c2 != std::string::npos && !number(time.substr(c2 + 1), second)))
      return 0;
  }
  int offset = 0; // minutes east
  if (tokens.size() > 4) {
    const std::string &zone = tokens[4];
    if ((zone[0] == '+' || zone[0] == '-') && zone.size() == 5) {
      int value = 0;
      if (number(zone.substr(1), value))
        offset = (value / 100 * 60 + value % 100) * (zone[0] == '-' ? -1 : 1);
    } else {
      static const std::map<std::string, int> kZones = {
          {"UT", 0},        {"GMT", 0},       {"Z", 0},
          {"EST", -5 * 60}, {"EDT", -4 * 60}, {"CST", -6 * 60},
          {"CDT", -5 * 60}, {"MST", -7 * 60}, {"MDT", -6 * 60},
          {"PST", -8 * 60}, {"PDT", -7 * 60}, {"JST", 9 * 60}};
      std::string upper(zone);
      for (auto &ch : upper)
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
      if (const auto found = kZones.find(upper); found != kZones.end())
        offset = found->second;
    }
  }
  const auto monthIndex = static_cast<unsigned>(month - kMonths.begin() + 1);
  return daysFromCivil(year, monthIndex, static_cast<unsigned>(day)) * 86400 +
         hour * 3600 + minute * 60 + second - offset * 60;
}

bool phMailAddressMatches(const std::vector<std::string> &patterns,
                          std::string_view address) {
  const std::string lower = PhString::toLower(address);
  for (const auto &pattern : patterns) {
    const std::string p = PhString::toLower(PhString::trim(pattern));
    if (p == "*" || p == lower ||
        (p.starts_with("*@") && lower.ends_with(p.substr(1))))
      return true;
  }
  return false;
}

bool phMailAuthenticated(const PhMailMessage &message) {
  const std::string results = message.header("Authentication-Results");
  const std::string from = PhString::toLower(message.from.address);
  const size_t at = from.rfind('@');
  if (results.empty() || at == std::string::npos)
    return false;
  const std::string domain = from.substr(at + 1);
  // "mx.example; dkim=pass header.d=example.com; spf=...; dmarc=pass ..."
  // (RFC 8601); comments in parentheses say nothing that counts.
  std::string plain;
  int depth = 0;
  for (const char c : PhString::toLower(results)) {
    if (c == '(')
      ++depth;
    else if (c == ')' && depth > 0)
      --depth;
    else if (depth == 0)
      plain.push_back(c);
  }
  bool first = true;
  for (const auto part : PhString::split(plain, ';')) {
    if (std::exchange(first, false))
      continue; // the server's name
    std::vector<std::string> words;
    for (const auto word : PhString::split(PhString::trim(part), ' '))
      if (!word.empty())
        words.emplace_back(word);
    if (words.empty())
      continue;
    if (words.front() == "dmarc=pass")
      return true;
    if (words.front() != "dkim=pass")
      continue;
    for (const auto &word : words) {
      std::string signer;
      if (word.starts_with("header.d="))
        signer = word.substr(9);
      else if (word.starts_with("header.i="))
        signer = word.substr(word.find('@') == std::string::npos
                                 ? 9
                                 : word.find('@') + 1);
      if (!signer.empty() &&
          (domain == signer || domain.ends_with("." + signer)))
        return true;
    }
  }
  return false;
}

namespace {

// At most `limit` bytes, not ending inside a character.
std::string cut(const std::string &text, size_t limit) {
  if (text.size() <= limit)
    return text;
  size_t end = limit;
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
    --end;
  return text.substr(0, end);
}

nlohmann::json addressesJson(const std::vector<PhMailAddress> &addresses) {
  nlohmann::json out = nlohmann::json::array();
  for (const auto &address : addresses)
    out.push_back(address.toString());
  return out;
}

std::vector<PhMailAddress> addressesFrom(const nlohmann::json &value) {
  std::vector<PhMailAddress> out;
  if (value.is_string())
    return phParseMailAddresses(value.get<std::string>());
  if (value.is_array())
    for (const auto &item : value)
      if (item.is_string())
        for (auto &address : phParseMailAddresses(item.get<std::string>()))
          out.push_back(std::move(address));
  return out;
}

} // namespace

std::string phMailJson(const PhMailMessage &message, size_t textLimit) {
  nlohmann::json attachments = nlohmann::json::array();
  for (const auto &attachment : message.attachments)
    attachments.push_back({{"name", attachment.name},
                           {"contentType", attachment.contentType},
                           {"size", attachment.data.size()}});
  nlohmann::json headers = nlohmann::json::object();
  for (const auto &[name, value] : message.headers)
    if (!headers.contains(name))
      headers[name] = value;
  nlohmann::json out = {
      {"from", message.from.toString()},
      {"fromAddress", message.from.address},
      {"to", addressesJson(message.to)},
      {"cc", addressesJson(message.cc)},
      {"replyTo", addressesJson(message.replyTo)},
      {"subject", message.subject},
      {"date", message.date},
      {"messageId", message.messageId},
      {"inReplyTo", message.inReplyTo},
      {"references", message.references},
      {"text", cut(message.text, textLimit)},
      {"html", cut(message.html, textLimit)},
      {"attachments", std::move(attachments)},
      {"headers", std::move(headers)},
  };
  return out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

PhMailMessage phMailFromJson(std::string_view json) {
  PhMailMessage message;
  const auto in = nlohmann::json::parse(json, nullptr, false);
  if (!in.is_object())
    return message;
  const auto text = [&](const char *key) {
    const auto found = in.find(key);
    return found != in.end() && found->is_string() ? found->get<std::string>()
                                                   : std::string();
  };
  const auto from = addressesFrom(in.value("from", nlohmann::json()));
  if (!from.empty())
    message.from = from.front();
  message.to = addressesFrom(in.value("to", nlohmann::json()));
  message.cc = addressesFrom(in.value("cc", nlohmann::json()));
  message.bcc = addressesFrom(in.value("bcc", nlohmann::json()));
  message.replyTo = addressesFrom(in.value("replyTo", nlohmann::json()));
  message.subject = text("subject");
  message.text = text("text");
  message.html = text("html");
  message.messageId = text("messageId");
  message.inReplyTo = text("inReplyTo");
  if (const auto found = in.find("date");
      found != in.end() && found->is_number_integer())
    message.date = found->get<int64_t>();
  if (const auto references = in.find("references");
      references != in.end()) {
    if (references->is_array()) {
      for (const auto &reference : *references)
        if (reference.is_string())
          message.references.push_back(reference.get<std::string>());
    } else if (references->is_string()) {
      const std::string list = references->get<std::string>();
      for (const auto word : PhString::split(list, ' '))
        if (!word.empty())
          message.references.emplace_back(word);
    }
  }
  return message;
}

PhMailMessage phMailReply(const PhMailMessage &original) {
  PhMailMessage reply;
  reply.to = original.replyTo.empty()
                 ? std::vector<PhMailAddress>{original.from}
                 : original.replyTo;
  std::erase_if(reply.to, [](const PhMailAddress &address) {
    return address.address.empty();
  });
  const std::string subject(PhString::trim(original.subject));
  reply.subject = PhString::toLower(subject.substr(0, 3)) == "re:"
                      ? subject
                      : "Re: " + subject;
  reply.inReplyTo = original.messageId;
  reply.references = original.references;
  if (reply.references.empty() && !original.inReplyTo.empty())
    reply.references.push_back(original.inReplyTo);
  if (!original.messageId.empty())
    reply.references.push_back(original.messageId);
  return reply;
}
