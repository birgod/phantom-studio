#include "font/PhTextLayout.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <utility>

#include <SheenBidi/SheenBidi.h>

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

// Those of a line, from left to right.
std::vector<Run> runsOf(std::span<const char32_t> line) {
  constexpr char32_t kFirstRightToLeft = 0x590;
  std::vector<Run> ways;
  if (line.empty())
    return ways;
  SBCodepointSequence sequence{SBStringEncodingUTF32, line.data(), line.size()};
  if (std::ranges::all_of(line,
                          [](char32_t c) { return c < kFirstRightToLeft; })) {
    ways.push_back({0, line.size(), 0, false});
  } else if (SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence)) {
    for (size_t at = 0; at < line.size();) {
      SBParagraphRef paragraph = SBAlgorithmCreateParagraph(
          algorithm, at, line.size() - at, SBLevelDefaultLTR);
      if (!paragraph)
        break;
      const size_t length = SBParagraphGetLength(paragraph);
      if (SBLineRef shown = SBParagraphCreateLine(paragraph, at, length)) {
        const SBRun *runs = SBLineGetRunsPtr(shown);
        for (size_t i = 0; i < SBLineGetRunCount(shown); ++i)
          ways.push_back(
              {runs[i].offset, runs[i].length, 0, runs[i].level % 2 == 1});
        SBLineRelease(shown);
      }
      SBParagraphRelease(paragraph);
      if (length == 0)
        break;
      at += length;
    }
    SBAlgorithmRelease(algorithm);
  }

  std::vector<Run> scripts;
  if (SBScriptLocatorRef locator = SBScriptLocatorCreate()) {
    SBScriptLocatorLoadCodepoints(locator, &sequence);
    const SBScriptAgent *agent = SBScriptLocatorGetAgent(locator);
    while (SBScriptLocatorMoveNext(locator))
      scripts.push_back({agent->offset, agent->length,
                         SBScriptGetUnicodeTag(agent->script), false});
    SBScriptLocatorRelease(locator);
  }

  std::vector<Run> runs;
  for (const Run &way : ways) {
    const size_t first = runs.size();
    for (const Run &script : scripts) {
      const size_t from = std::max(way.from, script.from);
      const size_t to =
          std::min(way.from + way.count, script.from + script.count);
      if (from < to)
        runs.push_back({from, to - from, script.script, way.isRightToLeft});
    }
    if (way.isRightToLeft)
      std::reverse(runs.begin() + static_cast<ptrdiff_t>(first), runs.end());
  }
  return runs;
}

} // namespace

PhTextLayout phLayoutText(const PhFontFace &font, const std::string &utf8,
                          PhTextAlign align, float lineSpacing,
                          float letterSpacing) {
  PhTextLayout layout;
  const PhFontMetrics &m = font.metrics();
  if (m.unitsPerEm <= 0)
    return layout;

  const std::vector<char32_t> text = phDecodeUtf8(utf8);
  const float lineHeight = m.lineHeight * lineSpacing;
  struct Line {
    size_t first = 0; // glyph
    float width = 0.0f;
  };
  std::vector<Line> lines;
  for (size_t from = 0; from <= text.size();) {
    const size_t to = static_cast<size_t>(
        std::find(text.begin() + static_cast<ptrdiff_t>(from), text.end(),
                  U'\n') -
        text.begin());
    const std::span<const char32_t> line(text.data() + from, to - from);
    const int number = static_cast<int>(lines.size());
    const float baseline = -static_cast<float>(number) * lineHeight;
    lines.push_back({layout.glyphs.size(), 0.0f});
    float pen = 0.0f;
    std::optional<uint32_t> cluster;
    for (const Run &run : runsOf(line))
      for (const PhShapedGlyph &glyph :
           font.shape(line, run.from, run.count, run.script, run.isRightToLeft,
                      letterSpacing == 0.0f)) {
        if (cluster && *cluster != glyph.cluster)
          pen += letterSpacing;
        cluster = glyph.cluster;
        layout.glyphs.push_back({glyph.glyph, line[glyph.cluster],
                                 static_cast<uint32_t>(from + glyph.cluster),
                                 pen + glyph.x, baseline + glyph.y, baseline,
                                 glyph.advance, number, run.isRightToLeft});
        pen += glyph.advance;
      }
    lines.back().width = pen;
    layout.width = std::max(layout.width, pen);
    from = to + 1;
  }

  if (align != PhTextAlign::Left)
    for (PhPositionedGlyph &glyph : layout.glyphs)
      glyph.x += (layout.width - lines[glyph.line].width) *
                 (align == PhTextAlign::Center ? 0.5f : 1.0f);
  layout.lineCount = static_cast<int>(lines.size());
  layout.lastBaseline = static_cast<float>(1 - layout.lineCount) * lineHeight;
  layout.height = m.ascent - m.descent - layout.lastBaseline;
  return layout;
}
