#include "ai/PhSpeechText.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace {
constexpr std::array<std::string_view, 7> kEnders = {
    "\xE3\x80\x82", // 。
    "\xEF\xBC\x81", // ！
    "\xEF\xBC\x9F", // ？
    "!",
    "?",
    "\n",
    "\xE2\x80\xA6", // …
};
constexpr std::array<std::string_view, 6> kOpeners = {
    "\xE3\x80\x8C", // 「
    "\xE3\x80\x8E", // 『
    "\xEF\xBC\x88", // （
    "(",
    "\xE2\x80\x9C", // “
    "\xE3\x80\x90", // 【
};
constexpr std::array<std::string_view, 7> kClosers = {
    "\xE3\x80\x8D", // 」
    "\xE3\x80\x8F", // 』
    "\xEF\xBC\x89", // ）
    ")",
    "\xE2\x80\x9D", // ”
    "\xE3\x80\x91", // 】
    "\"",
};
constexpr std::array<std::string_view, 5> kPauses = {
    "\xE3\x80\x81", // 、
    "\xEF\xBC\x8C", // ，
    ",",
    " ",
    "\xE3\x80\x80", // ideographic space
};

template <size_t N>
size_t matchAt(const std::string &text, size_t at,
               const std::array<std::string_view, N> &set) {
  for (const auto &piece : set)
    if (text.compare(at, piece.size(), piece) == 0)
      return piece.size();
  return 0;
}

bool isContinuation(unsigned char c) { return (c & 0xC0) == 0x80; }

size_t charLength(const std::string &text, size_t at) {
  size_t n = 1;
  while (at + n < text.size() &&
         isContinuation(static_cast<unsigned char>(text[at + n])))
    ++n;
  return n;
}

std::string trimmed(const std::string &text) {
  const auto blank = [](char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
  };
  size_t begin = 0;
  size_t end = text.size();
  while (begin < end && blank(text[begin]))
    ++begin;
  // An ideographic space is blank too.
  while (text.compare(begin, 3, "\xE3\x80\x80") == 0 && begin + 3 <= end)
    begin += 3;
  while (end > begin && blank(text[end - 1]))
    --end;
  while (end >= begin + 3 && text.compare(end - 3, 3, "\xE3\x80\x80") == 0)
    end -= 3;
  return text.substr(begin, end - begin);
}

// Cuts what is too long to be said at once.
void addCut(std::vector<std::string> &out, std::string sentence,
            size_t maxBytes) {
  while (sentence.size() > maxBytes) {
    size_t cut = 0;
    size_t lastChar = 0;
    for (size_t i = 0; i < sentence.size() && i < maxBytes;) {
      const size_t n = charLength(sentence, i);
      if (i + n > maxBytes)
        break;
      if (const size_t pause = matchAt(sentence, i, kPauses))
        cut = i + pause;
      i += n;
      lastChar = i;
    }
    if (cut == 0)
      cut = std::max<size_t>(lastChar, 1);
    if (std::string piece = trimmed(sentence.substr(0, cut)); !piece.empty())
      out.push_back(std::move(piece));
    sentence = trimmed(sentence.substr(cut));
  }
  if (!sentence.empty())
    out.push_back(std::move(sentence));
}
} // namespace

std::vector<std::string> phSplitSpeech(const std::string &text,
                                       size_t maxBytes) {
  maxBytes = std::max<size_t>(maxBytes, 4);
  std::vector<std::string> sentences;
  size_t start = 0;
  int depth = 0;
  size_t i = 0;
  auto finish = [&](size_t end) {
    if (std::string sentence = trimmed(text.substr(start, end - start));
        !sentence.empty())
      addCut(sentences, std::move(sentence), maxBytes);
    start = end;
  };
  while (i < text.size()) {
    if (const size_t n = matchAt(text, i, kOpeners)) {
      ++depth;
      i += n;
      continue;
    }
    // A plain quote both opens and closes; only the curly ones are counted.
    if (const size_t n = matchAt(text, i, kClosers); n && text[i] != '"') {
      depth = std::max(0, depth - 1);
      i += n;
      continue;
    }
    // A line break ends one whatever is open: a bracket left open does not
    // run on into the next paragraph.
    if (text[i] == '\n')
      depth = 0;
    size_t ender = depth == 0 ? matchAt(text, i, kEnders) : 0;
    // A full stop ends a sentence only where a space follows it.
    if (depth == 0 && text[i] == '.' &&
        (i + 1 == text.size() || text[i + 1] == ' ' || text[i + 1] == '\n'))
      ender = 1;
    if (!ender) {
      i += charLength(text, i);
      continue;
    }
    i += ender;
    // "！？", "!!", "。」" and the like go with the sentence they end.
    for (;;) {
      if (size_t n = matchAt(text, i, kEnders)) {
        i += n;
      } else if (size_t c = matchAt(text, i, kClosers)) {
        i += c;
      } else if (i < text.size() && text[i] == '.') {
        ++i;
      } else {
        break;
      }
    }
    finish(i);
  }
  finish(text.size());
  return sentences;
}
