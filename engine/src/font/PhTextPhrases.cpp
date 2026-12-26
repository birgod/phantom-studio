#include "font/PhTextPhrases.hpp"

#include "core/PhCodePoints.hpp"

#include <algorithm>
#include <iterator>

#include <budoux/ja.hpp>

namespace {

bool isHiragana(char32_t c) { return c >= 0x3041 && c <= 0x309F; }
bool isKana(char32_t c) {
  return isHiragana(c) || (c >= 0x30A1 && c <= 0x30FA) ||
         (c >= 0x31F0 && c <= 0x31FF) || (c >= 0xFF66 && c <= 0xFF9D);
}
bool isEastAsian(char32_t c) {
  return isKana(c) || (c >= 0x3400 && c <= 0x4DBF) ||
         (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) ||
         (c >= 0x20000 && c <= 0x3FFFF);
}

constexpr std::u32string_view kOpening = U"「『（【〈《［｛〔〝“‘([{｢";
// What does not begin a line: it goes with what is before it.
constexpr std::u32string_view kFollowing =
    U"」』）】〉》］｝〕〟”’)]}｣、。，．､｡,.！？!?：；:;"
    U"…‥・･～〜ー々〻ゝゞヽヾ％%"
    U"ぁぃぅぇぉっゃゅょゎゕゖァィゥェォッャュョヮヵヶｧｨｩｪｫｯｬｭｮｰﾞﾟ"
    U"\u3099\u309A";
constexpr std::u32string_view kEnding = U"。！？｡";
constexpr std::u32string_view kPausing = U"、，､";

bool isDigit(char32_t c) {
  return (c >= U'0' && c <= U'9') || (c >= U'０' && c <= U'９');
}
bool isOneOf(std::u32string_view these, char32_t c) {
  return these.find(c) != std::u32string_view::npos;
}

// Whether the model has a phrase begin with text[at].
bool isLikely(std::u32string_view text, size_t at) {
  int score = -budoux::ja::kTotal;
  const auto size = std::ssize(text);
  for (const budoux::ja::Feature &feature : budoux::ja::kFeatures) {
    const std::ptrdiff_t from = static_cast<std::ptrdiff_t>(at) + feature.from;
    if (from < 0 || from + feature.length > size)
      continue;
    char32_t key[3]{};
    std::copy_n(text.begin() + from, feature.length, key);
    const auto *end = feature.weights + feature.count;
    const auto *found = std::lower_bound(
        feature.weights, end, key,
        [](const budoux::ja::Weight &weight, const char32_t (&wanted)[3]) {
          return std::ranges::lexicographical_compare(weight.text, wanted);
        });
    if (found != end && std::ranges::equal(found->text, key))
      score += 2 * found->weight;
  }
  return score > 0;
}

// Of a part with no spaces. `at` is where in the whole text each character is,
// without the marks put between them, and `cuts` those that are after a zero
// width space: one of them begins a phrase, and what is around it is told as if
// nothing had been put there.
void part(std::u32string_view text, const std::vector<uint32_t> &at,
          const std::vector<size_t> &cuts, bool isJapanese,
          std::vector<uint32_t> &starts) {
  size_t begin = 0; // of the phrase it is in
  const auto add = [&](size_t i) {
    if (i > begin && at[i - 1] + 1 == at[i]) {
      starts.push_back(at[i]);
      begin = i;
    }
  };
  for (size_t i = 1; i < text.size(); ++i) {
    if (std::ranges::binary_search(cuts, i)) {
      begin = i;
      continue;
    }
    const char32_t last = text[i - 1], next = text[i];
    if (isOneOf(kFollowing, next))
      continue;
    // The weights know after which commas it goes on.
    if (isOneOf(kEnding, last) ||
        (!isJapanese && isOneOf(kPausing, last) && !isDigit(next)) ||
        ((last == U'!' || last == U'?') &&
         (isEastAsian(next) || isOneOf(kOpening, next)))) {
      add(i);
      continue;
    }
    if (!isJapanese || !isLikely(text, i))
      continue;
    // A bracket goes with what is in it.
    size_t begins = i;
    while (begins > 0 && isOneOf(kOpening, text[begins - 1]))
      --begins;
    // No phrase is a single hiragana, though the weights find one in "hai":
    // but for one that was parted from its word by hand.
    size_t first = begin;
    while (first < begins && isOneOf(kOpening, text[first]))
      ++first;
    if (first + 1 == begins && isHiragana(last) &&
        !std::ranges::binary_search(cuts, begin))
      continue;
    add(begins);
  }
}

} // namespace

std::vector<uint32_t> phPhraseStarts(std::u32string_view text) {
  std::vector<uint32_t> starts;
  // Without any kana it may be Chinese, of which the weights know nothing.
  const bool isJapanese = std::ranges::any_of(text, isKana);
  if (!isJapanese && std::ranges::none_of(text, isEastAsian))
    return starts;
  std::u32string some;
  std::vector<uint32_t> at;
  std::vector<size_t> cuts;
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i == text.size() || phIsSpace(text[i])) {
      part(some, at, cuts, isJapanese, starts);
      some.clear();
      at.clear();
      cuts.clear();
    } else if (text[i] == kPhZeroWidthSpace) {
      cuts.push_back(some.size());
    } else if (text[i] != kPhWordJoiner) {
      some.push_back(text[i]);
      at.push_back(static_cast<uint32_t>(i));
    }
  }
  return starts;
}
