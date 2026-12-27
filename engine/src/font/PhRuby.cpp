#include "font/PhRuby.hpp"

#include "core/PhCodePoints.hpp"
#include "font/PhTextLayout.hpp"
#include "font/PhTextPhrases.hpp"

#include <algorithm>
#include <iterator>
#include <optional>

namespace {

bool isChinese(char32_t c) {
  return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) ||
         (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x3FFFF) ||
         c == U'々' || c == U'〆' || c == U'〇' || c == U'ヶ' || c == U'仝' ||
         (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xE0100 && c <= 0xE01EF);
}

// Parts phrases or keeps them together, and is not to be seen.
bool isOfPhrases(char32_t c) {
  return c == kPhZeroWidthSpace || c == kPhWordJoiner;
}

} // namespace

PhRubyText phReadRuby(const std::string &utf8) {
  if (utf8.find("《") == std::string::npos)
    return {utf8, {}};
  const std::vector<char32_t> written = phDecodeUtf8(utf8);
  std::u32string text;
  std::vector<PhRuby> rubies;
  std::optional<size_t> bar; // in `text`, of this line, since the last ruby
  size_t least = 0;          // before which nothing is free any more
  for (size_t i = 0; i < written.size(); ++i) {
    const char32_t c = written[i];
    if (c == U'\n') {
      bar.reset();
      least = text.size() + 1;
    }
    if (c == U'｜' || c == U'|')
      bar = text.size();
    if (c == U'《' && i + 1 < written.size() && written[i + 1] == U'《') {
      size_t end = i + 2;
      while (end < written.size() && written[end] != U'》' &&
             written[end] != U'《' && written[end] != U'\n')
        ++end;
      if (end > i + 2 && end + 1 < written.size() && written[end] == U'》' &&
          written[end + 1] == U'》') {
        PhRuby &dots = rubies.emplace_back();
        dots.from = static_cast<uint32_t>(text.size());
        dots.count = static_cast<uint32_t>(end - i - 2);
        dots.isEmphasis = true;
        text.append(written.begin() + static_cast<ptrdiff_t>(i + 2),
                    written.begin() + static_cast<ptrdiff_t>(end));
        bar.reset();
        least = text.size();
        i = end + 1;
        continue;
      }
    }
    if (c == U'《') {
      size_t end = i + 1;
      while (end < written.size() && written[end] != U'》' &&
             written[end] != U'《' && written[end] != U'\n')
        ++end;
      const bool isClosed =
          end > i + 1 && end < written.size() && written[end] == U'》';
      // What parts it from the next phrase may be before it as well.
      size_t to = text.size();
      while (to > least && isOfPhrases(text[to - 1]))
        --to;
      size_t from = to;
      if (bar && *bar + 1 < to)
        from = *bar + 1;
      else
        while (from > least && isChinese(text[from - 1]))
          --from;
      if (isClosed && from < to) {
        if (bar && from == *bar + 1) {
          text.erase(*bar, 1);
          --from;
          --to;
        }
        PhRuby &ruby = rubies.emplace_back();
        ruby.from = static_cast<uint32_t>(from);
        ruby.count = static_cast<uint32_t>(to - from);
        std::copy_if(written.begin() + static_cast<ptrdiff_t>(i + 1),
                     written.begin() + static_cast<ptrdiff_t>(end),
                     std::back_inserter(ruby.text),
                     [](char32_t each) { return !isOfPhrases(each); });
        bar.reset();
        least = text.size();
        i = end;
        continue;
      }
    }
    text += c;
  }
  return {phFromCodePoints(text), std::move(rubies)};
}
