#include "font/PhTextLayout.hpp"

#include "core/PhCodePoints.hpp"
#include "font/PhFontFallback.hpp"
#include "font/PhTextPhrases.hpp"
#include "font/PhVerticalOrientation.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include <SheenBidi/SheenBidi.h>
#include <linebreak.h>

std::vector<char32_t> phDecodeUtf8(const std::string &utf8) {
  std::vector<char32_t> out;
  size_t i = 0, n = utf8.size();
  while (i < n) {
    unsigned char c = static_cast<unsigned char>(utf8[i]);
    char32_t cp = 0;
    int extra = 0;
    if (c < 0x80) {
      cp = c;
    } else if ((c >> 5) == 0x6) {
      cp = c & 0x1F;
      extra = 1;
    } else if ((c >> 4) == 0xE) {
      cp = c & 0x0F;
      extra = 2;
    } else if ((c >> 3) == 0x1E) {
      cp = c & 0x07;
      extra = 3;
    } else {
      ++i; // invalid lead byte
      continue;
    }
    if (i + extra >= n)
      break; // truncated sequence
    ++i;
    bool ok = true;
    for (int k = 0; k < extra; ++k, ++i) {
      unsigned char cc = static_cast<unsigned char>(utf8[i]);
      if ((cc >> 6) != 0x2) {
        ok = false;
        break;
      }
      cp = (cp << 6) | (cc & 0x3F);
    }
    if (ok)
      out.push_back(cp);
  }
  return out;
}

namespace {

// Characters in a row that are of one script and one font and read one way.
struct Run {
  size_t from = 0, count = 0;
  uint32_t script = 0;
  bool isRightToLeft = false;
  uint16_t font = 0; // PhPositionedGlyph::font
};

// What is between two line ends of the text, and which way its parts go.
class Paragraph {
public:
  // `fonts` has that of each character.
  Paragraph(std::span<const char32_t> text, std::vector<uint16_t> fonts)
      : _text(text), _fonts(std::move(fonts)) {
    constexpr char32_t kFirstRightToLeft = 0x590;
    if (text.empty())
      return;
    SBCodepointSequence sequence{SBStringEncodingUTF32, text.data(),
                                 text.size()};
    if (std::ranges::any_of(text,
                            [](char32_t c) { return c >= kFirstRightToLeft; }))
      if (SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence)) {
        for (size_t at = 0; at < text.size();) {
          SBParagraphRef part = SBAlgorithmCreateParagraph(
              algorithm, at, text.size() - at, SBLevelDefaultLTR);
          if (!part)
            break;
          const size_t length = SBParagraphGetLength(part);
          _parts.push_back({part, at, length});
          if (length == 0)
            break;
          at += length;
        }
        SBAlgorithmRelease(algorithm);
      }
    if (SBScriptLocatorRef locator = SBScriptLocatorCreate()) {
      SBScriptLocatorLoadCodepoints(locator, &sequence);
      const SBScriptAgent *agent = SBScriptLocatorGetAgent(locator);
      while (SBScriptLocatorMoveNext(locator))
        _scripts.push_back({agent->offset, agent->length,
                            SBScriptGetUnicodeTag(agent->script)});
      SBScriptLocatorRelease(locator);
    }
  }
  ~Paragraph() {
    for (const Part &part : _parts)
      SBParagraphRelease(part.paragraph);
  }
  Paragraph(const Paragraph &) = delete;
  Paragraph &operator=(const Paragraph &) = delete;

  std::span<const char32_t> text() const { return _text; }

  // Those of a line of it, from left to right.
  std::vector<Run> runs(size_t from, size_t to) const {
    std::vector<Run> ways, runs;
    if (from >= to)
      return runs;
    if (_parts.empty())
      ways.push_back({from, to - from});
    for (const Part &part : _parts) {
      const size_t first = std::max(from, part.from);
      const size_t last = std::min(to, part.from + part.count);
      if (first >= last)
        continue;
      if (SBLineRef line =
              SBParagraphCreateLine(part.paragraph, first, last - first)) {
        const SBRun *each = SBLineGetRunsPtr(line);
        for (size_t i = 0; i < SBLineGetRunCount(line); ++i)
          ways.push_back(
              {each[i].offset, each[i].length, 0, each[i].level % 2 == 1});
        SBLineRelease(line);
      }
    }
    for (const Run &way : ways) {
      const size_t before = runs.size();
      auto script =
          std::ranges::upper_bound(_scripts, way.from, {}, &Run::from);
      if (script != _scripts.begin())
        --script;
      for (; script != _scripts.end() && script->from < way.from + way.count;
           ++script) {
        const size_t first = std::max(way.from, script->from);
        const size_t last =
            std::min(way.from + way.count, script->from + script->count);
        for (size_t at = first, end; at < last; at = end) {
          for (end = at + 1; end < last && _fonts[end] == _fonts[at];)
            ++end;
          runs.push_back(
              {at, end - at, script->script, way.isRightToLeft, _fonts[at]});
        }
      }
      if (way.isRightToLeft)
        std::reverse(runs.begin() + static_cast<ptrdiff_t>(before), runs.end());
    }
    return runs;
  }

private:
  struct Part {
    SBParagraphRef paragraph;
    size_t from, count;
  };
  std::span<const char32_t> _text;
  std::vector<uint16_t> _fonts;
  std::vector<Part> _parts; // none where all goes from left to right
  std::vector<Run> _scripts;
};

// A glyph of a line: `x` and `y` are off the pen, which goes along its baseline
// or down its middle.
struct Placed {
  PhShapedGlyph glyph;
  std::array<float, 4> shape{1.0f, 0.0f, 0.0f, 1.0f};
  bool isRightToLeft = false;
  char32_t ruby = 0; // the character it is, of one of those
  uint16_t font = 0; // PhPositionedGlyph::font
};

// Has digits be as wide as each other, where that is asked for.
class EvenDigits {
public:
  EvenDigits(const PhFontFace &font, bool isOn) {
    for (size_t kind = 0; isOn && kind < kZeros.size(); ++kind)
      for (char32_t i = 0; i < 10; ++i)
        _widths[kind] = std::max(_widths[kind],
                                 font.glyphMetrics(kZeros[kind] + i).advance);
  }
  std::vector<PhShapedGlyph> operator()(std::vector<PhShapedGlyph> glyphs,
                                        std::span<const char32_t> text) const {
    for (PhShapedGlyph &glyph : glyphs)
      for (size_t kind = 0; kind < kZeros.size(); ++kind) {
        const char32_t c = text[glyph.cluster];
        // Not a mark on one.
        if (_widths[kind] <= 0.0f || glyph.advance <= 0.0f ||
            c < kZeros[kind] || c >= kZeros[kind] + 10)
          continue;
        glyph.x += (_widths[kind] - glyph.advance) * 0.5f;
        glyph.advance = _widths[kind];
      }
    return glyphs;
  }

private:
  static constexpr std::array<char32_t, 2> kZeros{U'0', U'\uFF10'};
  std::array<float, 2> _widths{};
};

// The font a text is set in, and those that have the letters it has not.
class Faces {
public:
  Faces(const PhFontFace &own, const PhTextSettings &settings)
      : _own(own), _look(own.look()), _fallback(settings.fallback),
        _size(settings.fallbackSize), _evensDigits(settings.evenDigits) {
    _evened.emplace_back(own, _evensDigits);
  }

  const PhFontFace &operator[](uint16_t font) const {
    return font == 0 ? _own : *_others[font - 1];
  }
  const EvenDigits &evened(uint16_t font) const { return _evened[font]; }
  // How large its letters are beside those of the first.
  float sizeOf(uint16_t font) const { return font == 0 ? 1.0f : _size; }

  // That of each character of a text.
  std::vector<uint16_t> of(std::span<const char32_t> text) {
    std::vector<uint16_t> fonts(text.size(), 0);
    for (size_t i = 0; i < text.size(); ++i) {
      const char32_t c = text[i];
      constexpr char32_t kJoiner = 0x200D;
      // What goes with a letter is of its font, which joins the two.
      if (i > 0 && (phIsMark(c) || text[i - 1] == kJoiner))
        fonts[i] = fonts[i - 1];
      else if (!isUnseen(c))
        fonts[i] = fontFor(c);
    }
    return fonts;
  }
  uint16_t fontFor(char32_t letter) {
    if (_own.hasGlyph(letter))
      return 0;
    auto face = _fallback && _fallback->isReady() && _fallback->hasGlyph(letter)
                    ? _fallback
                    : phFaceWith(letter, _look);
    if (!face)
      return 0; // which has a box for it
    const auto at = std::ranges::find(_others, face);
    const auto number = static_cast<uint16_t>(at - _others.begin() + 1);
    if (at == _others.end()) {
      _evened.emplace_back(*face, _evensDigits);
      _others.push_back(std::move(face));
    }
    return number;
  }

  std::vector<std::shared_ptr<const PhFontFace>> takeOthers() {
    return std::move(_others);
  }

private:
  // Shows nothing in any font, whether that has it or not.
  static bool isUnseen(char32_t c) {
    return c <= 0x20 || (c >= 0x7F && c <= 0xA0) || c == 0xAD ||
           (c >= 0x2000 && c <= 0x200F) || (c >= 0x2028 && c <= 0x202F) ||
           (c >= 0x205F && c <= 0x206F) || (c >= 0xFE00 && c <= 0xFE0F) ||
           c == 0xFEFF || (c >= 0xE0000 && c <= 0xE0FFF);
  }

  const PhFontFace &_own;
  PhFontLook _look;
  std::shared_ptr<const PhFontFace> _fallback;
  float _size;
  bool _evensDigits;
  std::vector<std::shared_ptr<const PhFontFace>> _others;
  std::vector<EvenDigits> _evened; // of its own first
};

// Lines that go down.
class Down {
public:
  Down(const Faces &faces, const PhTextSettings &settings)
      : _faces(faces), _digits(settings.uprightDigits),
        _ligatures(settings.letterSpacing == 0.0f) {
    const PhFontFace &font = faces[0];
    const float capital = font.glyphMetrics(U'H').bearingY;
    _middle = capital > 0.0f
                  ? capital * 0.5f
                  : (font.metrics().ascent + font.metrics().descent) * 0.5f;
  }

  void place(std::span<const char32_t> text, const Run &run,
             std::vector<Placed> &to) const {
    enum class Way { Upright, Sideways, Digits };
    struct Stretch {
      size_t from, count;
      Way way;
    };
    std::vector<Stretch> stretches;
    const size_t end = run.from + run.count;
    for (size_t i = run.from; i < end;) {
      if (const size_t digits = digitsAt(text, run, i); digits > 0) {
        stretches.push_back({i, digits, Way::Digits});
        i += digits;
        continue;
      }
      Way way = liesDown(text[i]) ? Way::Sideways : Way::Upright;
      const bool goesOn =
          !stretches.empty() && stretches.back().way != Way::Digits;
      // It is of the letter before it.
      if (goesOn && isMark(text[i]))
        way = stretches.back().way;
      if (goesOn && stretches.back().way == way)
        ++stretches.back().count;
      else
        stretches.push_back({i, 1, way});
      ++i;
    }
    if (run.isRightToLeft)
      std::ranges::reverse(stretches);
    for (const auto &[from, count, way] : stretches)
      switch (way) {
      case Way::Upright:
        placeUpright(text, from, count, run, to);
        break;
      case Way::Sideways:
        for (const PhShapedGlyph &glyph : _faces.evened(run.font)(
                 _faces[run.font].shape(text, from, count, run.script,
                                        run.isRightToLeft, _ligatures),
                 text))
          to.push_back(lying(glyph, _middle, run.isRightToLeft));
        break;
      case Way::Digits:
        placeDigits(text, from, count, run, to);
        break;
      }
  }

private:
  static bool liesDown(char32_t c) {
    return phVerticalOrientation(c) == PhVerticalOrientation::Sideways;
  }
  // Those that go with any letter: joiners, variation selectors, and what is
  // put over or under it.
  static bool isMark(char32_t c) {
    return (c >= 0x300 && c <= 0x36F) || c == 0x200C || c == 0x200D ||
           (c >= 0x20D0 && c <= 0x20F0) || (c >= 0x3099 && c <= 0x309A) ||
           (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xE0100 && c <= 0xE01EF);
  }
  static bool isDigit(char32_t c) { return c >= U'0' && c <= U'9'; }

  // How many digits stand side by side from there on: a number by itself, and
  // not a part of a word that lies.
  size_t digitsAt(std::span<const char32_t> text, const Run &run,
                  size_t at) const {
    size_t end = at;
    while (end < run.from + run.count && isDigit(text[end]))
      ++end;
    const auto isApart = [&](size_t i) {
      return text[i] == U' ' || !liesDown(text[i]);
    };
    if (end == at || end - at > static_cast<size_t>(std::max(_digits, 0)) ||
        (at > 0 && !isApart(at - 1)) || (end < text.size() && !isApart(end)))
      return 0;
    return end - at;
  }

  // Turned to the right, `middle` above its baseline on the pen's line.
  static Placed lying(PhShapedGlyph glyph, float middle, bool isRightToLeft) {
    const float x = glyph.y - middle, y = -glyph.x;
    glyph.x = x;
    glyph.y = y;
    return {glyph, {0.0f, -1.0f, 1.0f, 0.0f}, isRightToLeft};
  }

  void placeUpright(std::span<const char32_t> text, size_t from, size_t count,
                    const Run &run, std::vector<Placed> &to) const {
    const PhFontFace &font = _faces[run.font];
    for (const PhShapedGlyph &glyph :
         font.shapeDown(text, from, count, run.script, _ligatures)) {
      const char32_t c = text[glyph.cluster];
      // One that the font has only for lines across.
      if (phVerticalOrientation(c) == PhVerticalOrientation::Transformed &&
          glyph.glyph == font.glyphOf(c)) {
        constexpr float kMiddle = PhFontFace::kSquareTop - 0.5f;
        to.push_back(lying({glyph.glyph, glyph.cluster,
                            font.glyphMetrics(glyph.glyph).advance},
                           kMiddle, run.isRightToLeft));
      } else {
        to.push_back({glyph, {1.0f, 0.0f, 0.0f, 1.0f}, run.isRightToLeft});
      }
    }
  }

  // As one letter, no wider than the others are.
  void placeDigits(std::span<const char32_t> text, size_t from, size_t count,
                   const Run &run, std::vector<Placed> &to) const {
    const std::vector<PhShapedGlyph> digits = _faces[run.font].shape(
        text, from, count, run.script, false, _ligatures);
    float width = 0.0f;
    for (const PhShapedGlyph &digit : digits)
      width += digit.advance;
    const float narrower = width > 1.0f ? 1.0f / width : 1.0f;
    float pen = width * -0.5f;
    for (const PhShapedGlyph &each : digits) {
      PhShapedGlyph digit = each;
      digit.x = (pen + digit.x) * narrower;
      digit.y -= PhFontFace::kSquareTop;
      pen += digit.advance;
      // The pen goes on after the last.
      digit.advance = &each == &digits.back() ? 1.0f : 0.0f;
      digit.cluster = static_cast<uint32_t>(from);
      to.push_back({digit, {narrower, 0.0f, 0.0f, 1.0f}, run.isRightToLeft});
    }
  }

  const Faces &_faces;
  int _digits;
  bool _ligatures;
  // Of the capitals of the font it is set in, above the baseline: what lies is
  // on one line, whichever font it is of.
  float _middle = 0.0f;
};

// Chinese and Japanese letters, and what is as wide.
bool isWide(char32_t c) {
  return (c >= 0x3001 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) ||
         (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF);
}

// One has nothing in the half before it, and one in that after it.
bool isOpening(char32_t c) {
  static constexpr std::u32string_view kAll = U"「『（［｛〈《【〔〖〘〝｟";
  return kAll.find(c) != kAll.npos;
}
bool isClosing(char32_t c) {
  static constexpr std::u32string_view kAll =
      U"」』）］｝〉》】〕〗〙〟｠、。，．";
  return kAll.find(c) != kAll.npos;
}
// What may stand beyond the end of a line.
bool mayHang(char32_t c) {
  static constexpr std::u32string_view kAll = U"、。，．､｡";
  return kAll.find(c) != kAll.npos;
}
// Has no dot for emphasis.
bool isPunctuation(char32_t c) {
  static constexpr std::u32string_view kOthers = U"・：；！？‥…―—–゠〜～";
  return isOpening(c) || isClosing(c) || mayHang(c) ||
         kOthers.find(c) != kOthers.npos || (c > U' ' && c < U'0') ||
         (c > U'9' && c < U'A') || (c > U'Z' && c < U'a') ||
         (c > U'z' && c < 0x7F);
}

bool isSpace(char32_t c) { return c == U' ' || c == U'\t' || c == U'\u3000'; }

// After which characters a line may end.
std::vector<bool> breaksIn(std::span<const char32_t> text) {
  // Small kana do not begin a line, nor what is as wide as a letter elsewhere.
  const bool isJapanese = std::ranges::any_of(text, [](char32_t c) {
    return (c >= 0x3040 && c <= 0x30FF) || (c >= 0x3400 && c <= 0x9FFF) ||
           (c >= 0x20000 && c <= 0x3FFFF);
  });
  std::vector<char> found(text.size());
  static_assert(sizeof(utf32_t) == sizeof(char32_t));
  set_linebreaks_utf32(reinterpret_cast<const utf32_t *>(text.data()),
                       text.size(), isJapanese ? "ja-strict" : "en-strict",
                       found.data());
  std::vector<bool> breaks(text.size());
  for (size_t i = 0; i < text.size(); ++i)
    breaks[i] =
        found[i] == LINEBREAK_ALLOWBREAK || found[i] == LINEBREAK_MUSTBREAK;
  return breaks;
}

// Those of `breaks` that do not part a phrase, where `phrases` begin with these
// of the characters.
std::vector<bool> breaksBetween(std::span<const char32_t> text,
                                std::vector<bool> breaks,
                                std::span<const uint32_t> phrases,
                                size_t from) {
  // Only of Japanese they are known, which has kana.
  if (std::ranges::none_of(text, [](char32_t c) {
        return (c >= 0x3041 && c <= 0x30FF) || (c >= 0xFF66 && c <= 0xFF9D);
      }))
    return breaks;
  for (size_t i = 0; i + 1 < text.size(); ++i)
    // A word of Latin letters is broken as ever.
    breaks[i] =
        breaks[i] && (isSpace(text[i]) || text[i] == kPhZeroWidthSpace ||
                      (!isWide(text[i]) && !isWide(text[i + 1])) ||
                      std::ranges::binary_search(
                          phrases, static_cast<uint32_t>(from + i + 1)));
  return breaks;
}

// How much narrower each character is where it begins a line or ends one.
struct Spare {
  std::vector<float> before, after;
};

struct Line {
  size_t from = 0, to = 0;
  bool hangs = false; // the last of it is beyond the end
};

// From which character to which each line goes that is no longer than
// `longest`, without the spaces it is broken at. `placed` is all of the text.
// Broken after one of `better` where there is any, and else of `breaks`.
std::vector<Line> linesOf(std::span<const char32_t> text,
                          const std::vector<Placed> &placed, float longest,
                          float letterSpacing, const std::vector<bool> &better,
                          const std::vector<bool> &breaks, const Spare &spare,
                          bool hangs) {
  const size_t count = text.size();
  // A letter with all that is one with it is not taken apart.
  std::vector<float> wide(count, 0.0f);
  std::vector<bool> begins(count + 1, false);
  begins[0] = begins[count] = true;
  for (const Placed &each : placed) {
    wide[each.glyph.cluster] += each.glyph.advance;
    begins[each.glyph.cluster] = true;
  }
  longest += 1e-4f;

  std::vector<Line> lines;
  size_t from = 0;
  do {
    size_t to = count, good = from, fair = from;
    float width = 0.0f;
    bool isBlank = true; // so far: there is nothing to go on after
    size_t hung = 0;     // up to where, with the one that is beyond the end
    for (size_t at = from, next; at < count; at = next) {
      for (next = at + 1; !begins[next];)
        ++next;
      const float before = width;
      width += wide[at] + (at > from ? letterSpacing : -spare.before[at]);
      if (!isSpace(text[at])) {
        const bool isOver = width - spare.after[at] > longest && !isBlank;
        if (isOver && hangs && before <= longest && mayHang(text[at]) &&
            (next == count || breaks[next - 1])) {
          hung = next;
        } else if (isOver) {
          to = good > from ? good : fair > from ? fair : at;
          break;
        }
        isBlank = false;
      }
      if (better[next - 1] && !isBlank)
        good = next;
      if (breaks[next - 1] && !isBlank)
        fair = next;
    }
    size_t shown = to;
    if (to < count || width > longest)
      while (shown > from && isSpace(text[shown - 1]))
        --shown;
    lines.push_back({from, shown, hung == shown && hung > from});
    from = to;
  } while (from < count);
  return lines;
}

// Of a letter and its marks: which of `placed`, and how long it is.
struct Cluster {
  size_t first = 0, last = 0;
  float length = 0.0f;
};
std::vector<Cluster> clustersOf(const std::vector<Placed> &placed) {
  std::vector<Cluster> clusters;
  for (size_t i = 0; i < placed.size(); ++i) {
    if (i == 0 || placed[i].glyph.cluster != placed[i - 1].glyph.cluster)
      clusters.push_back({i, i, 0.0f});
    clusters.back().last = i;
    clusters.back().length += placed[i].glyph.advance;
  }
  return clusters;
}

constexpr float kRubySize = 0.5f;

// Puts `ruby` to what `placed` has of the characters from `from` to `to`, the
// letters of `text`, and moves those apart where it is longer. `small` is what
// it is by itself, as large as they are.
void addRuby(std::vector<Placed> &placed, std::span<const char32_t> text,
             size_t from, size_t to, const std::u32string &ruby,
             const std::vector<Placed> &small, float letterSpacing,
             bool isVertical) {
  const auto isOf = [&](const Cluster &cluster) {
    const uint32_t which = placed[cluster.first].glyph.cluster;
    return which >= from && which < to;
  };
  std::vector<Cluster> of = clustersOf(placed);
  // Those next to one another.
  const auto begin = std::ranges::find_if(of, isOf);
  of.erase(std::find_if_not(begin, of.end(), isOf), of.end());
  of.erase(of.begin(), begin);
  const std::vector<Cluster> letters = clustersOf(small);
  if (of.empty() || letters.empty())
    return;

  const auto count = static_cast<float>(of.size());
  float length = (count - 1.0f) * letterSpacing, own = 0.0f;
  for (const Cluster &cluster : of)
    length += cluster.length;
  for (const Cluster &letter : letters)
    own += letter.length * kRubySize;
  const auto move = [&](Placed &one, float by) {
    if (isVertical)
      one.glyph.y -= by;
    else
      one.glyph.x += by;
  };
  float pen = 0.0f, between = 0.0f;
  if (const float over = own - length; over > 0.0f) {
    // Half as far before the first and after the last as between two; words
    // stay in one.
    const bool isApart = std::ranges::all_of(
        text.subspan(from, to - from), [](char32_t c) { return isWide(c); });
    const float each = isApart ? over / count : 0.0f;
    const float before = isApart ? each * 0.5f : over * 0.5f;
    for (Cluster &cluster : of) {
      for (size_t i = cluster.first; i <= cluster.last; ++i)
        move(placed[i], before);
      placed[cluster.last].glyph.advance += each;
      cluster.length += each;
    }
    if (!isApart) {
      placed[of.back().last].glyph.advance += over;
      of.back().length += over;
    }
  } else if (std::ranges::all_of(ruby, isWide)) {
    between = -over / static_cast<float>(letters.size());
    pen = between * 0.5f;
  } else {
    pen = -over * 0.5f;
  }

  // Each is of the letter it is at, and after it.
  std::vector<std::vector<Placed>> at(of.size());
  size_t where = 0;
  float begins = 0.0f;
  for (const Cluster &letter : letters) {
    const float size = letter.length * kRubySize;
    while (where + 1 < of.size() &&
           begins + of[where].length + letterSpacing <= pen + size * 0.5f)
      begins += of[where++].length + letterSpacing;
    const uint32_t cluster = placed[of[where].first].glyph.cluster;
    float within = pen - begins - of[where].length;
    for (size_t i = letter.first; i <= letter.last; ++i) {
      Placed one = small[i];
      one.ruby = ruby[one.glyph.cluster];
      const float advance = one.glyph.advance * kRubySize;
      one.glyph.cluster = cluster;
      one.glyph.advance = 0.0f;
      one.glyph.x *= kRubySize;
      one.glyph.y *= kRubySize;
      for (float &part : one.shape)
        part *= kRubySize;
      move(one, within);
      // Its square stands on that of the letters, or to the right of it.
      if (isVertical)
        one.glyph.x += 0.5f + kRubySize * 0.5f;
      else
        one.glyph.y += PhFontFace::kSquareTop +
                       (1.0f - PhFontFace::kSquareTop) * kRubySize;
      at[where].push_back(one);
      within += advance;
    }
    pen += size + between;
  }
  for (size_t i = of.size(); i-- > 0;)
    placed.insert(placed.begin() + static_cast<ptrdiff_t>(of[i].last + 1),
                  at[i].begin(), at[i].end());
}

// What is drawn of a glyph, as far as it goes in both ways.
struct Ink {
  PhVector2f least{std::numeric_limits<float>::max(),
                   std::numeric_limits<float>::max()};
  PhVector2f most{std::numeric_limits<float>::lowest(),
                  std::numeric_limits<float>::lowest()};
};
Ink inkOf(const PhFontFace &font, PhGlyph glyph) {
  Ink ink;
  for (const auto &contour : font.glyphContours(glyph))
    for (const PhVector2f &at : contour) {
      ink.least = {std::min(ink.least.x(), at.x()),
                   std::min(ink.least.y(), at.y())};
      ink.most = {std::max(ink.most.x(), at.x()),
                  std::max(ink.most.y(), at.y())};
    }
  return ink;
}

// Puts a dot to each of what `placed` has of the characters from `from` to
// `to`.
void addDots(std::vector<Placed> &placed, std::span<const char32_t> text,
             size_t from, size_t to, Faces &faces, bool isVertical) {
  // As such dots are in books: drops in lines that go down.
  const char32_t dot = isVertical ? U'﹅' : U'•';
  const uint16_t which = faces.fontFor(dot);
  const PhFontFace &font = faces[which];
  if (!font.hasGlyph(dot))
    return;
  const PhGlyph glyph = font.glyphOf(dot);
  const Ink ink = inkOf(font, glyph);
  const float small = kRubySize * faces.sizeOf(which);
  const PhVector2f middle((ink.least + ink.most) * (0.5f * small));
  // So near to the square of its letter that it is not taken for one of the
  // line before.
  constexpr float kApart = 0.08f;
  const PhVector2f size((ink.most - ink.least) * small);
  const float across =
      0.5f + kApart + (isVertical ? size.x() : size.y()) * 0.5f;
  const std::vector<Cluster> clusters = clustersOf(placed);
  for (size_t i = clusters.size(); i-- > 0;) {
    const Cluster &cluster = clusters[i];
    const uint32_t letter = placed[cluster.first].glyph.cluster;
    if (letter < from || letter >= to || cluster.length <= 0.0f ||
        isSpace(text[letter]) || isPunctuation(text[letter]))
      continue;
    // From the pen after the letter.
    const float along = cluster.length * -0.5f;
    const float x = isVertical ? across : along;
    const float y =
        isVertical ? -along : PhFontFace::kSquareTop - 0.5f + across;
    Placed one;
    one.ruby = dot;
    one.font = which;
    one.isRightToLeft = placed[cluster.last].isRightToLeft;
    one.glyph.glyph = glyph;
    one.glyph.cluster = letter;
    one.glyph.advance = 0.0f;
    one.glyph.x = x - middle.x();
    one.glyph.y = y - middle.y();
    one.shape = {small, 0.0f, 0.0f, small};
    placed.insert(placed.begin() + static_cast<ptrdiff_t>(cluster.last + 1),
                  one);
  }
}

// The empty halves of the brackets and such in `placed`: before it, or after.
// None of one that has something there, whatever it is.
struct Halves {
  float before = 0.0f, after = 0.0f;
};
Halves halvesOf(const Placed &one, char32_t c, const Faces &faces,
                bool isVertical) {
  const float size = faces.sizeOf(one.font);
  const float half = 0.5f * size, slack = 0.05f * size;
  const bool opens = isOpening(c), closes = isClosing(c);
  if ((!opens && !closes) || one.isRightToLeft ||
      std::abs(one.glyph.advance - size) > 0.01f * size)
    return {};
  const Ink ink = inkOf(faces[one.font], one.glyph.glyph);
  float least = std::numeric_limits<float>::max(), most = -least;
  for (const float u : {ink.least.x(), ink.most.x()})
    for (const float v : {ink.least.y(), ink.most.y()}) {
      const float at =
          isVertical ? -(one.shape[1] * u + one.shape[3] * v + one.glyph.y)
                     : one.shape[0] * u + one.shape[2] * v + one.glyph.x;
      least = std::min(least, at);
      most = std::max(most, at);
    }
  if (opens && least >= half - slack)
    return {half, 0.0f};
  if (closes && most <= half + slack)
    return {0.0f, half};
  return {};
}

// Takes those out of `placed` that are not needed: where two such meet, and at
// the ends of a line where it has these.
void closeUp(std::vector<Placed> &placed, std::span<const char32_t> text,
             const Faces &faces, bool isVertical, bool begins, bool ends) {
  static constexpr std::u32string_view kMiddle = U"・：；";
  std::vector<Cluster> clusters = clustersOf(placed);
  const auto characterOf = [&](const Cluster &cluster) {
    return text[placed[cluster.first].glyph.cluster];
  };
  // What parts phrases is not between them.
  std::erase_if(clusters, [&](const Cluster &cluster) {
    const char32_t c = characterOf(cluster);
    return c == kPhZeroWidthSpace || c == kPhWordJoiner;
  });
  for (size_t i = 0; i < clusters.size(); ++i) {
    if (clusters[i].first != clusters[i].last)
      continue;
    Placed &one = placed[clusters[i].first];
    const Halves halves =
        halvesOf(one, characterOf(clusters[i]), faces, isVertical);
    const char32_t before = i > 0 ? characterOf(clusters[i - 1]) : 0;
    const char32_t after =
        i + 1 < clusters.size() ? characterOf(clusters[i + 1]) : 0;
    if (halves.before > 0.0f &&
        (before == 0 ? begins : before == U'\u3000' || isOpening(before))) {
      one.glyph.advance -= halves.before;
      (isVertical ? one.glyph.y : one.glyph.x) +=
          isVertical ? halves.before : -halves.before;
    }
    if (halves.after > 0.0f &&
        (after == 0
             ? ends
             : after == U'\u3000' || isOpening(after) || isClosing(after) ||
                   kMiddle.find(after) != kMiddle.npos))
      one.glyph.advance -= halves.after;
  }
}

// Before which of `placed` a line is made longer; `isWhole` has the characters
// that stay with the one before them.
std::vector<size_t> gapsIn(const std::vector<Placed> &placed,
                           std::span<const char32_t> text,
                           const std::vector<bool> &isWhole) {
  std::vector<size_t> gaps;
  bool isBlank = true; // so far: what sets a line in stays as it is
  for (size_t i = 0; i < placed.size(); ++i) {
    const uint32_t cluster = placed[i].glyph.cluster;
    if (i > 0 && cluster != placed[i - 1].glyph.cluster && !isBlank) {
      const char32_t before = text[placed[i - 1].glyph.cluster],
                     after = text[cluster];
      // A dash or an ellipsis is two of them.
      const bool isOne = before == after && before >= 0x2014 &&
                         before <= 0x2026 && before != U'\u2019';
      if (isSpace(before) || (!isSpace(after) && !isOne && !isWhole[cluster] &&
                              (isWide(before) || isWide(after))))
        gaps.push_back(i);
    }
    isBlank = isBlank && isSpace(text[cluster]);
  }
  return gaps;
}

} // namespace

PhTextLayout phLayoutText(const PhFontFace &font, const std::string &utf8,
                          const PhTextSettings &settings) {
  PhTextLayout layout;
  const PhFontMetrics &m = font.metrics();
  if (m.unitsPerEm <= 0)
    return layout;

  const std::vector<char32_t> text = phDecodeUtf8(utf8);
  const bool hasRuby = !settings.rubies.empty();
  // From one square to the next with what is between them.
  const float lineHeight =
      (hasRuby ? std::max(m.lineHeight, 1.0f + kRubySize) : m.lineHeight) *
      settings.lineSpacing;
  Faces faces(font, settings);
  const Down down(faces, settings);
  const auto placeText = [&](const Paragraph &paragraph, size_t from,
                             size_t to) {
    std::vector<Placed> placed;
    for (const Run &run : paragraph.runs(from, to)) {
      const size_t before = placed.size();
      if (settings.isVertical)
        down.place(paragraph.text(), run, placed);
      else
        for (const PhShapedGlyph &glyph : faces.evened(run.font)(
                 faces[run.font].shape(paragraph.text(), run.from, run.count,
                                       run.script, run.isRightToLeft,
                                       settings.letterSpacing == 0.0f),
                 paragraph.text()))
          placed.push_back(
              {glyph, {1.0f, 0.0f, 0.0f, 1.0f}, run.isRightToLeft});
      if (run.font == 0)
        continue;
      const float size = faces.sizeOf(run.font);
      for (size_t i = before; i < placed.size(); ++i) {
        Placed &one = placed[i];
        one.font = run.font;
        for (float *part : {&one.glyph.x, &one.glyph.y, &one.glyph.advance})
          *part *= size;
        for (float &part : one.shape)
          part *= size;
        (settings.isVertical ? one.glyph.x : one.glyph.y) +=
            settings.fallbackOffset;
      }
    }
    return placed;
  };
  // What each of them is by itself.
  std::vector<std::vector<Placed>> rubies;
  for (const PhRuby &ruby : settings.rubies) {
    const std::span<const char32_t> letters(ruby.text.data(), ruby.text.size());
    rubies.push_back(
        placeText(Paragraph(letters, faces.of(letters)), 0, letters.size()));
  }
  // `begin` is where the paragraph is in the text. What is no line yet has
  // what is only left out at the ends of one.
  const auto place = [&](const Paragraph &paragraph, size_t begin, size_t from,
                         size_t to, bool isLine) {
    std::vector<Placed> placed = placeText(paragraph, from, to);
    if (settings.closesUp)
      closeUp(placed, paragraph.text(), faces, settings.isVertical, isLine,
              isLine);
    for (size_t i = 0; i < rubies.size(); ++i) {
      const PhRuby &ruby = settings.rubies[i];
      if (ruby.isEmphasis) {
        if (ruby.from < begin + to && ruby.from + ruby.count > begin + from)
          addDots(placed, paragraph.text(),
                  ruby.from > begin ? ruby.from - begin : 0,
                  ruby.from + ruby.count - begin, faces, settings.isVertical);
        continue;
      }
      // Of one that is in two lines all is in the first.
      if (ruby.from >= begin + from && ruby.from < begin + to)
        addRuby(placed, paragraph.text(), ruby.from - begin,
                std::min<size_t>(ruby.from + ruby.count - begin, to), ruby.text,
                rubies[i], settings.letterSpacing, settings.isVertical);
    }
    return placed;
  };

  std::vector<float> lengths; // of the lines
  // `from` is where the paragraph is in the text; each of `gaps` is made so
  // much longer that it is a line of `longest`. One that `hangs` has the last
  // letter beyond that.
  const auto addLine = [&](const std::vector<Placed> &placed,
                           const Paragraph &paragraph, size_t from,
                           const std::vector<size_t> &gaps = {},
                           float longest = 0.0f, bool hangs = false) {
    const int line = static_cast<int>(lengths.size());
    const float baseline = -static_cast<float>(line) * lineHeight;
    float wider = 0.0f;
    if (!gaps.empty()) {
      std::vector<Cluster> clusters = clustersOf(placed);
      if (hangs)
        clusters.pop_back();
      float length = -settings.letterSpacing;
      for (const Cluster &each : clusters)
        length += each.length + settings.letterSpacing;
      wider =
          std::max(longest - length, 0.0f) / static_cast<float>(gaps.size());
    }
    auto gap = gaps.begin();
    float pen = 0.0f, begins = 0.0f, ends = 0.0f;
    std::optional<uint32_t> cluster;
    for (size_t i = 0; i < placed.size(); ++i) {
      const auto &[glyph, shape, isRightToLeft, ruby, number] = placed[i];
      if (cluster && *cluster != glyph.cluster) {
        ends = pen;
        pen += settings.letterSpacing;
      }
      if (gap != gaps.end() && *gap == i) {
        pen += wider;
        ++gap;
      }
      if (cluster != glyph.cluster)
        begins = pen;
      cluster = glyph.cluster;
      PhPositionedGlyph &one = layout.glyphs.emplace_back();
      one.glyph = glyph.glyph;
      one.font = number;
      one.codepoint = ruby != 0 ? ruby : paragraph.text()[glyph.cluster];
      one.isRuby = ruby != 0;
      one.cluster = static_cast<uint32_t>(from + glyph.cluster);
      one.x = settings.isVertical ? glyph.x : pen + glyph.x;
      one.y = settings.isVertical ? glyph.y - pen : baseline + glyph.y;
      one.baseline = settings.isVertical ? 0.0f : baseline;
      one.advance = glyph.advance;
      one.along = ruby != 0 ? begins : pen;
      one.shape = shape;
      one.line = line;
      one.isRightToLeft = isRightToLeft;
      pen += glyph.advance;
    }
    lengths.push_back(hangs ? ends : pen);
  };
  for (size_t from = 0; from <= text.size();) {
    const size_t to = static_cast<size_t>(
        std::find(text.begin() + static_cast<ptrdiff_t>(from), text.end(),
                  U'\n') -
        text.begin());
    const std::span<const char32_t> letters(text.data() + from, to - from);
    const Paragraph paragraph(letters, faces.of(letters));
    const std::vector<Placed> all = place(paragraph, from, 0, to - from, false);
    // The characters that are of a ruby with the one before them.
    std::vector<bool> isWhole(to - from, false);
    for (const PhRuby &ruby : settings.rubies)
      for (size_t i = ruby.from + 1; i < ruby.from + ruby.count; ++i)
        if (i > from && i < to && !ruby.isEmphasis)
          isWhole[i - from] = true;
    const bool wraps = settings.wrapLength > 0.0f && !all.empty();
    std::vector<Line> lines{{0, to - from}};
    if (wraps) {
      std::vector<bool> breaks = breaksIn(paragraph.text());
      for (size_t i = 1; i < isWhole.size(); ++i)
        if (isWhole[i])
          breaks[i - 1] = false;
      Spare spare{std::vector<float>(to - from, 0.0f),
                  std::vector<float>(to - from, 0.0f)};
      if (settings.closesUp)
        for (const Placed &one : all)
          if (one.ruby == 0) {
            // Nothing is left of what has been taken out already.
            const char32_t c = paragraph.text()[one.glyph.cluster];
            const auto [before, after] =
                halvesOf(one, c, faces, settings.isVertical);
            spare.before[one.glyph.cluster] = before;
            spare.after[one.glyph.cluster] = after;
          }
      lines = linesOf(paragraph.text(), all, settings.wrapLength,
                      settings.letterSpacing,
                      settings.phrases ? breaksBetween(paragraph.text(), breaks,
                                                       *settings.phrases, from)
                                       : breaks,
                      breaks, spare, settings.hangs);
    }
    if (lines.size() == 1 && lines[0].to == to - from && !lines[0].hangs &&
        !settings.closesUp)
      addLine(all, paragraph, from);
    else
      for (size_t i = 0; i < lines.size(); ++i) {
        const std::vector<Placed> line =
            place(paragraph, from, lines[i].from, lines[i].to, true);
        const bool fills = settings.isJustified && i + 1 < lines.size();
        std::vector<size_t> gaps;
        if (fills)
          gaps = gapsIn(line, paragraph.text(), isWhole);
        // Before one that is beyond the end there is nothing to fill.
        if (lines[i].hangs && !gaps.empty() &&
            gaps.back() == clustersOf(line).back().first)
          gaps.pop_back();
        addLine(line, paragraph, from, gaps, settings.wrapLength,
                lines[i].hangs);
      }
    from = to + 1;
  }

  const float longest =
      std::max(settings.wrapLength, std::ranges::max(lengths));
  layout.others = faces.takeOthers();
  layout.othersSize = settings.fallbackSize;
  layout.lineCount = static_cast<int>(lengths.size());
  layout.isVertical = settings.isVertical;
  // How far the first line reaches up, or to the right from its middle.
  const float ascent =
      hasRuby ? std::max(m.ascent, PhFontFace::kSquareTop + kRubySize)
              : m.ascent;
  const float half = (m.ascent - m.descent) * 0.5f;
  const float beside = hasRuby ? std::max(half, 0.5f + kRubySize) : half;
  const float across =
      (settings.isVertical ? half + beside : ascent - m.descent) +
      static_cast<float>(layout.lineCount - 1) * lineHeight;
  // Where the middle of the first line that goes down is.
  const float right = across - beside;
  for (PhPositionedGlyph &glyph : layout.glyphs) {
    const float over = longest - lengths[glyph.line];
    const float by = settings.align == PhTextAlign::Left     ? 0.0f
                     : settings.align == PhTextAlign::Center ? over * 0.5f
                                                             : over;
    if (!settings.isVertical) {
      glyph.x += by;
      continue;
    }
    glyph.along += by;
    glyph.y -= by;
    glyph.baseline = right - static_cast<float>(glyph.line) * lineHeight;
    glyph.x += glyph.baseline;
  }
  const float last = static_cast<float>(1 - layout.lineCount) * lineHeight;
  layout.width = settings.isVertical ? across : longest;
  layout.height = settings.isVertical ? longest : across;
  layout.top = settings.isVertical ? 0.0f : ascent;
  layout.firstMiddle =
      settings.isVertical ? right : (m.ascent + m.descent) * 0.5f;
  layout.lastBaseline = settings.isVertical ? right + last : last;
  return layout;
}

PhTextLayout phLayoutText(const PhFontFace &font, const std::string &utf8,
                          PhTextAlign align, float lineSpacing,
                          float letterSpacing) {
  PhTextSettings settings;
  settings.align = align;
  settings.lineSpacing = lineSpacing;
  settings.letterSpacing = letterSpacing;
  return phLayoutText(font, utf8, settings);
}

PhTextLayout phLayoutText(const PhFontChoice &font, const std::string &utf8,
                          PhTextAlign align) {
  PhTextSettings settings;
  settings.align = align;
  settings.setFallback(font);
  return phLayoutText(*font.face, utf8, settings);
}
