#include "core/PhHtml.hpp"

#include "core/PhString.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <map>

namespace {

int hexValue(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return -1;
}

void appendUtf8(std::string &out, uint32_t code) {
  if (code < 0x80) {
    out.push_back(static_cast<char>(code));
  } else if (code < 0x800) {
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
}

// The character an entity at `i` (on its '&') names, appended; the index past
// it, or `i` when it is not one.
size_t readEntity(std::string_view html, size_t i, std::string &out) {
  const size_t semi = html.find(';', i);
  if (semi == std::string_view::npos || semi - i > 10)
    return i;
  const std::string_view entity = html.substr(i + 1, semi - i - 1);
  uint32_t code = 0;
  if (entity.starts_with('#')) {
    const bool hex =
        entity.size() > 1 && (entity[1] == 'x' || entity[1] == 'X');
    for (const char d : entity.substr(hex ? 2 : 1)) {
      const int v = hex ? hexValue(d) : (d >= '0' && d <= '9' ? d - '0' : -1);
      if (v < 0 || code > 0x10FFFF) {
        code = 0;
        break;
      }
      code = code * (hex ? 16 : 10) + static_cast<uint32_t>(v);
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
        {"times", 0xD7},   {"deg", 0xB0},     {"trade", 0x2122}};
    if (const auto found = kNamed.find(entity); found != kNamed.end())
      code = found->second;
  }
  if (code == 0 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
    return i;
  appendUtf8(out, code);
  return semi + 1;
}

// Past the element `name` that starts before `i`: its closing tag's end.
size_t skipElement(std::string_view html, size_t i, const std::string &name) {
  const std::string close = "</" + name;
  for (size_t at = i; (at = html.find("</", at)) != std::string_view::npos;
       at += 2)
    if (PhString::equalsIgnoreCase(html.substr(at, close.size()), close)) {
      const size_t gt = html.find('>', at);
      return gt == std::string_view::npos ? html.size() : gt + 1;
    }
  return html.size();
}

} // namespace

std::string phHtmlEscape(std::string_view text) {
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

std::string phHtmlToText(std::string_view html, bool headings) {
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
  static constexpr std::array<std::string_view, 7> kHidden = {
      "script", "style", "head", "noscript", "template", "svg", "iframe"};
  static constexpr std::array<std::string_view, 17> kParagraphs = {
      "p",  "h1", "h2",      "h3",      "h4",         "h5",
      "h6", "ul", "ol",      "table",   "blockquote", "pre",
      "hr", "dl", "section", "article", "figure"};
  static constexpr std::array<std::string_view, 6> kLines = {
      "div", "li", "tr", "dt", "dd", "figcaption"};
  int inPre = 0;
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
             std::isalnum(static_cast<unsigned char>(tag[nameEnd])))
        ++nameEnd;
      const std::string name = PhString::toLower(tag.substr(0, nameEnd));
      i = end + 1;
      if (!closing && std::ranges::find(kHidden, name) != kHidden.end()) {
        i = skipElement(html, i, name);
        continue;
      }
      if (name == "br") {
        trimSpaces();
        if (!out.empty())
          out.push_back('\n');
      } else if (std::ranges::find(kParagraphs, name) != kParagraphs.end()) {
        paragraph();
        if (name == "pre")
          inPre = std::max(0, inPre + (closing ? -1 : 1));
        if (headings && !closing && name.size() == 2 && name[0] == 'h')
          out += std::string(static_cast<size_t>(name[1] - '0'), '#') + ' ';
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
      if (const size_t next = readEntity(html, i, out); next != i) {
        i = next;
        continue;
      }
    }
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      if (headings && inPre > 0 && c != '\r')
        out.push_back(c);
      else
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

std::string phHtmlTitle(std::string_view html) {
  size_t at = 0;
  while ((at = html.find('<', at)) != std::string_view::npos) {
    if (PhString::equalsIgnoreCase(html.substr(at, 6), "<title") &&
        at + 6 < html.size() && (html[at + 6] == '>' || html[at + 6] == ' '))
      break;
    ++at;
  }
  if (at == std::string_view::npos)
    return {};
  const size_t open = html.find('>', at);
  if (open == std::string_view::npos)
    return {};
  size_t close = open + 1;
  while ((close = html.find("</", close)) != std::string_view::npos &&
         !PhString::equalsIgnoreCase(html.substr(close, 7), "</title"))
    close += 2;
  return phHtmlToText(html.substr(
      open + 1,
      (close == std::string_view::npos ? html.size() : close) - open - 1));
}
