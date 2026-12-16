#include "codec/document/impl/PhTextDocumentCodecs.hpp"

#include "core/PhCharset.hpp"
#include "core/PhHtml.hpp"
#include "core/PhString.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string_view>

namespace {

bool isAny(const char *ext, const std::vector<std::string> &extensions) {
  return ext && std::ranges::find(extensions, ext) != extensions.end();
}

// UTF-8 without its mark and with \n line ends. `charset` is what the file
// says it is in, when it says.
std::string utf8Of(std::string_view bytes, std::string_view charset = {}) {
  std::string text;
  if (bytes.starts_with("\xEF\xBB\xBF")) {
    text = phValidUtf8(bytes.substr(3));
  } else if (bytes.starts_with("\xFF\xFE") || bytes.starts_with("\xFE\xFF")) {
    text = phToUtf8(bytes, "UTF-16").value_or(std::string());
  } else if (!charset.empty() && !PhString::equalsIgnoreCase(charset, "utf-8"))
    text = phToUtf8(bytes, charset).value_or(phValidUtf8(bytes));
  else if (phIsValidUtf8(bytes))
    text = std::string(bytes);
  else
    // Not UTF-8 and saying nothing: what Japanese Windows writes.
    text = phToUtf8(bytes, "Shift_JIS").value_or(phValidUtf8(bytes));
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\r') {
      out.push_back('\n');
      if (i + 1 < text.size() && text[i + 1] == '\n')
        ++i;
      continue;
    }
    out.push_back(text[i]);
  }
  return out;
}

// The charset a page's <meta> names, in its first bytes.
std::string metaCharset(std::string_view html) {
  const std::string head = PhString::toLower(html.substr(0, 2048));
  const size_t at = head.find("charset=");
  if (at == std::string::npos)
    return {};
  size_t begin = at + 8;
  while (begin < head.size() && (head[begin] == '"' || head[begin] == '\''))
    ++begin;
  size_t end = begin;
  while (end < head.size() &&
         (std::isalnum(static_cast<unsigned char>(head[end])) ||
          head[end] == '-' || head[end] == '_'))
    ++end;
  return head.substr(begin, end - begin);
}

} // namespace

const std::vector<std::string> &PhTextDocumentCodec::extensions() const {
  static const std::vector<std::string> kExtensions = {
      "txt",  "text", "md",  "markdown", "csv", "tsv",
      "json", "log",  "rst", "yaml",     "yml", "toml"};
  return kExtensions;
}

bool PhTextDocumentCodec::canDecode(const uint8_t *, size_t,
                                    const char *ext) const {
  return isAny(ext, extensions());
}

bool PhTextDocumentCodec::decode(const uint8_t *data, size_t size,
                                 PhDocumentText &out, std::string *) const {
  out.text =
      utf8Of(std::string_view(reinterpret_cast<const char *>(data), size));
  out.title.clear();
  // A Markdown file's first heading.
  for (size_t at = 0; at < out.text.size();) {
    const size_t end = std::min(out.text.find('\n', at), out.text.size());
    const std::string_view line =
        PhString::trim(std::string_view(out.text).substr(at, end - at));
    if (line.starts_with("# ")) {
      out.title = std::string(PhString::trim(line.substr(2)));
      break;
    }
    if (!line.empty())
      break;
    at = end + 1;
  }
  return true;
}

const std::vector<std::string> &PhHtmlDocumentCodec::extensions() const {
  static const std::vector<std::string> kExtensions = {"html", "htm", "xhtml"};
  return kExtensions;
}

bool PhHtmlDocumentCodec::canDecode(const uint8_t *header, size_t headerSize,
                                    const char *ext) const {
  if (isAny(ext, extensions()))
    return true;
  if (!header)
    return false;
  const std::string start =
      PhString::toLower(std::string_view(reinterpret_cast<const char *>(header),
                                         std::min<size_t>(headerSize, 16)));
  return start.starts_with("<!doctype html") || start.starts_with("<html");
}

bool PhHtmlDocumentCodec::decode(const uint8_t *data, size_t size,
                                 PhDocumentText &out, std::string *) const {
  const std::string_view bytes(reinterpret_cast<const char *>(data), size);
  const std::string html = utf8Of(bytes, metaCharset(bytes));
  out.title = phHtmlTitle(html);
  out.text = phHtmlToText(html, true);
  return true;
}

PH_REGISTRATION {
  PhType<PhTextDocumentCodec>("TextDocumentCodec")
      .module("Codec")
      .constructor<>()
      .base_class<PhDocumentCodecInterface>();
  PhType<PhHtmlDocumentCodec>("HtmlDocumentCodec")
      .module("Codec")
      .constructor<>()
      .base_class<PhDocumentCodecInterface>();
}
