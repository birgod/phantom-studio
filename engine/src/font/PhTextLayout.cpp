#include "font/PhTextLayout.hpp"

#include "font/PhTextPhrases.hpp"
#include "font/PhVerticalOrientation.hpp"

#include <algorithm>
#include <optional>
#include <span>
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

// Characters in a row that are of one script and read one way.
struct Run {
  size_t from = 0, count = 0;
  uint32_t script = 0;
  bool isRightToLeft = false;
};

// What is between two line ends of the text, and which way its parts go.
class Paragraph {
public:
  explicit Paragraph(std::span<const char32_t> text) : _text(text) {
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
                            SBScriptGetUnicodeTag(agent->script), false});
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
      ways.push_back({from, to - from, 0, false});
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
        if (first < last)
          runs.push_back(
              {first, last - first, script->script, way.isRightToLeft});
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
  std::vector<Part> _parts; // none where all goes from left to right
  std::vector<Run> _scripts;
};

// A glyph of a line: `x` and `y` are off the pen, which goes along its baseline
// or down its middle.
struct Placed {
  PhShapedGlyph glyph;
  std::array<float, 4> shape{1.0f, 0.0f, 0.0f, 1.0f};
  bool isRightToLeft = false;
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

// Lines that go down.
class Down {
public:
  Down(const PhFontFace &font, const PhTextSettings &settings,
       const EvenDigits &evened)
      : _font(font), _evened(evened), _digits(settings.uprightDigits),
        _ligatures(settings.letterSpacing == 0.0f) {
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
        for (const PhShapedGlyph &glyph :
             _evened(_font.shape(text, from, count, run.script,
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
    for (const PhShapedGlyph &glyph :
         _font.shapeDown(text, from, count, run.script, _ligatures)) {
      const char32_t c = text[glyph.cluster];
      // One that the font has only for lines across.
      if (phVerticalOrientation(c) == PhVerticalOrientation::Transformed &&
          glyph.glyph == _font.glyphOf(c)) {
        constexpr float kMiddle = PhFontFace::kSquareTop - 0.5f;
        to.push_back(lying({glyph.glyph, glyph.cluster,
                            _font.glyphMetrics(glyph.glyph).advance},
                           kMiddle, run.isRightToLeft));
      } else {
        to.push_back({glyph, {1.0f, 0.0f, 0.0f, 1.0f}, run.isRightToLeft});
      }
    }
  }

  // As one letter, no wider than the others are.
  void placeDigits(std::span<const char32_t> text, size_t from, size_t count,
                   const Run &run, std::vector<Placed> &to) const {
    const std::vector<PhShapedGlyph> digits =
        _font.shape(text, from, count, run.script, false, _ligatures);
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

  const PhFontFace &_font;
  const EvenDigits &_evened;
  int _digits;
  bool _ligatures;
  float _middle = 0.0f; // of its capitals, above the baseline
};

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
  const auto isWide = [](char32_t c) {
    return (c >= 0x3001 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF);
  };
  for (size_t i = 0; i + 1 < text.size(); ++i)
    // A word of Latin letters is broken as ever.
    breaks[i] =
        breaks[i] && (isSpace(text[i]) || text[i] == kPhZeroWidthSpace ||
                      (!isWide(text[i]) && !isWide(text[i + 1])) ||
                      std::ranges::binary_search(
                          phrases, static_cast<uint32_t>(from + i + 1)));
  return breaks;
}

// From which character to which each line goes that is no longer than
// `longest`, without the spaces it is broken at. `placed` is all of the text.
// Broken after one of `better` where there is any, and else of `breaks`.
std::vector<std::pair<size_t, size_t>>
linesOf(std::span<const char32_t> text, const std::vector<Placed> &placed,
        float longest, float letterSpacing, const std::vector<bool> &better,
        const std::vector<bool> &breaks) {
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

  std::vector<std::pair<size_t, size_t>> lines;
  size_t from = 0;
  do {
    size_t to = count, good = from, fair = from;
    float width = 0.0f;
    bool isBlank = true; // so far: there is nothing to go on after
    for (size_t at = from, next; at < count; at = next) {
      for (next = at + 1; !begins[next];)
        ++next;
      width += wide[at] + (at > from ? letterSpacing : 0.0f);
      if (!isSpace(text[at])) {
        if (width > longest && !isBlank) {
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
    lines.emplace_back(from, shown);
    from = to;
  } while (from < count);
  return lines;
}

} // namespace

PhTextLayout phLayoutText(const PhFontFace &font, const std::string &utf8,
                          const PhTextSettings &settings) {
  PhTextLayout layout;
  const PhFontMetrics &m = font.metrics();
  if (m.unitsPerEm <= 0)
    return layout;

  const std::vector<char32_t> text = phDecodeUtf8(utf8);
  const float lineHeight = m.lineHeight * settings.lineSpacing;
  const EvenDigits evened(font, settings.evenDigits);
  const Down down(font, settings, evened);
  const auto place = [&](const Paragraph &paragraph, size_t from, size_t to) {
    std::vector<Placed> placed;
    for (const Run &run : paragraph.runs(from, to)) {
      if (settings.isVertical) {
        down.place(paragraph.text(), run, placed);
        continue;
      }
      for (const PhShapedGlyph &glyph :
           evened(font.shape(paragraph.text(), run.from, run.count, run.script,
                             run.isRightToLeft, settings.letterSpacing == 0.0f),
                  paragraph.text()))
        placed.push_back({glyph, {1.0f, 0.0f, 0.0f, 1.0f}, run.isRightToLeft});
    }
    return placed;
  };

  std::vector<float> lengths; // of the lines
  // `from` is where the paragraph is in the text.
  const auto addLine = [&](const std::vector<Placed> &placed,
                           const Paragraph &paragraph, size_t from) {
    const int number = static_cast<int>(lengths.size());
    const float baseline = -static_cast<float>(number) * lineHeight;
    float pen = 0.0f;
    std::optional<uint32_t> cluster;
    for (const auto &[glyph, shape, isRightToLeft] : placed) {
      if (cluster && *cluster != glyph.cluster)
        pen += settings.letterSpacing;
      cluster = glyph.cluster;
      PhPositionedGlyph &one = layout.glyphs.emplace_back();
      one.glyph = glyph.glyph;
      one.codepoint = paragraph.text()[glyph.cluster];
      one.cluster = static_cast<uint32_t>(from + glyph.cluster);
      one.x = settings.isVertical ? glyph.x : pen + glyph.x;
      one.y = settings.isVertical ? glyph.y - pen : baseline + glyph.y;
      one.baseline = settings.isVertical ? 0.0f : baseline;
      one.advance = glyph.advance;
      one.along = pen;
      one.shape = shape;
      one.line = number;
      one.isRightToLeft = isRightToLeft;
      pen += glyph.advance;
    }
    lengths.push_back(pen);
  };
  for (size_t from = 0; from <= text.size();) {
    const size_t to = static_cast<size_t>(
        std::find(text.begin() + static_cast<ptrdiff_t>(from), text.end(),
                  U'\n') -
        text.begin());
    const Paragraph paragraph({text.data() + from, to - from});
    const std::vector<Placed> all = place(paragraph, 0, to - from);
    const bool wraps = settings.wrapLength > 0.0f && !all.empty();
    std::vector<std::pair<size_t, size_t>> lines{{0, to - from}};
    if (wraps) {
      const std::vector<bool> breaks = breaksIn(paragraph.text());
      lines = linesOf(paragraph.text(), all, settings.wrapLength,
                      settings.letterSpacing,
                      settings.phrases ? breaksBetween(paragraph.text(), breaks,
                                                       *settings.phrases, from)
                                       : breaks,
                      breaks);
    }
    if (lines.size() == 1 && lines[0].second == to - from)
      addLine(all, paragraph, from);
    else
      for (const auto &[first, last] : lines)
        addLine(place(paragraph, first, last), paragraph, from);
    from = to + 1;
  }

  const float longest =
      std::max(settings.wrapLength, std::ranges::max(lengths));
  layout.lineCount = static_cast<int>(lengths.size());
  layout.isVertical = settings.isVertical;
  const float across = m.ascent - m.descent +
                       static_cast<float>(layout.lineCount - 1) * lineHeight;
  // Where the middle of the first line that goes down is.
  const float right = across - (m.ascent - m.descent) * 0.5f;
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
  layout.top = settings.isVertical ? 0.0f : m.ascent;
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
