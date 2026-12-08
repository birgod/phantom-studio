#include "render/PhStrokeText.hpp"

#include "core/PhImagePainter.hpp"
#include "render/PhPrimitiveBatch.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace {

constexpr float kAdvance = 6.0f;

// Each glyph: strokes split by '|', each a run of points, a point two digits
// (x 0..4, y 0..8; the baseline at 2).
const char *glyphOf(char c) {
  switch (c) {
  case '0':
    return "123243473818070312";
  case '1':
    return "172822|1232";
  case '2':
    return "07183847460242";
  case '3':
    return "084825354443321203";
  case '4':
    return "32380444";
  case '5':
    return "4808053544433202";
  case '6':
    return "38180703123243443505";
  case '7':
    return "084812";
  case '8':
    return "150607183847463515|1504031232434435";
  case '9':
    return "45150607183847433212";
  case 'a':
    return "4642|4536160503123243";
  case 'b':
    return "0802|0516364543321203";
  case 'c':
    return "4536160503123243";
  case 'd':
    return "4842|4536160503123243";
  case 'e':
    return "04444536160503123243";
  case 'f':
    return "38281712|0636";
  case 'g':
    return "4641301001|4536160504133344";
  case 'h':
    return "0802|0516364542";
  case 'i':
    return "2622|2827";
  case 'j':
    return "26211000|2827";
  case 'k':
    return "0802|4603|1442";
  case 'l':
    return "282332";
  case 'm':
    return "0602|05162522|25364542";
  case 'n':
    return "0602|0516364542";
  case 'o':
    return "123243453616050312";
  case 'p':
    return "0600|0516364543321203";
  case 'q':
    return "4640|4536160503123243";
  case 'r':
    return "0602|042646";
  case 's':
    return "45361605143443321203";
  case 't':
    return "18132232|0636";
  case 'u':
    return "0603123243|4642";
  case 'v':
    return "062246";
  case 'w':
    return "0612253246";
  case 'x':
    return "0642|4602";
  case 'y':
    return "0622|4610";
  case 'z':
    return "06460242";
  case '#':
    return "1228|3238|0444|0646";
  case '.':
    return "2223";
  case ',':
    return "2321";
  case ':':
    return "2526|2223";
  case '-':
    return "1434";
  case '/':
    return "0248";
  case '_':
    return "0141";
  case '+':
    return "1434|2325";
  case '%':
    return "0248|0708|4142";
  case '(':
    return "38272332";
  case ')':
    return "18272312";
  default:
    return nullptr;
  }
}

} // namespace

float phStrokeTextWidth(std::string_view text) {
  if (text.empty())
    return 0.0f;
  // The last glyph's own width, not its gap.
  return kAdvance * static_cast<float>(text.size() - 1) + 4.0f;
}

void phAddStrokeText(PhPrimitiveBatch &batch, const PhVector3f &origin,
                     const PhVector3f &right, const PhVector3f &up,
                     std::string_view text, float widthPx,
                     const PhColor &color) {
  std::vector<PhVector3f> points;
  float x = 0.0f;
  for (const char raw : text) {
    const char c =
        static_cast<char>(std::tolower(static_cast<unsigned char>(raw)));
    if (const char *glyph = glyphOf(c)) {
      points.clear();
      const auto flush = [&] {
        if (points.size() >= 2)
          batch.addPolyline(points.data(), points.size(), widthPx, color);
        points.clear();
      };
      for (const char *p = glyph; *p;) {
        if (*p == '|') {
          flush();
          ++p;
          continue;
        }
        const float gx = static_cast<float>(p[0] - '0');
        const float gy = static_cast<float>(p[1] - '0');
        points.push_back(origin + (x + gx) * right + gy * up);
        p += 2;
      }
      flush();
    }
    x += kAdvance;
  }
}

void phForEachStrokeSegment(
    std::string_view text,
    const std::function<void(float, float, float, float)> &segment) {
  float x = 0.0f;
  for (const char raw : text) {
    const char c =
        static_cast<char>(std::tolower(static_cast<unsigned char>(raw)));
    if (const char *glyph = glyphOf(c)) {
      bool have = false;
      float px = 0.0f, py = 0.0f;
      for (const char *p = glyph; *p;) {
        if (*p == '|') {
          have = false;
          ++p;
          continue;
        }
        const float gx = x + static_cast<float>(p[0] - '0');
        const float gy = static_cast<float>(p[1] - '0');
        if (have)
          segment(px, py, gx, gy);
        px = gx;
        py = gy;
        have = true;
        p += 2;
      }
    }
    x += kAdvance;
  }
}

void phPaintStrokeLabel(const PhImagePainter &paint, float x, float y,
                        std::string_view text, float heightPx,
                        const std::array<uint8_t, 3> &colour, bool above) {
  if (text.empty())
    return;
  // As phAddStrokeLabel2d: eight units of glyphs, a unit of margin round.
  const float unit = heightPx / 10.0f;
  const float top = above ? y - 10.0f * unit : y;
  const float width = (phStrokeTextWidth(text) + 2.0f) * unit;
  paint.rectangle(static_cast<int>(std::floor(x)),
                  static_cast<int>(std::floor(top)),
                  static_cast<int>(std::ceil(x + width)),
                  static_cast<int>(std::ceil(top + 10.0f * unit)), {0, 0, 0});
  const int thickness = std::max(1, static_cast<int>(std::lround(unit * 0.9f)));
  // Glyph y is up from the bottom; the picture's is down from the top.
  const float left = x + unit, bottom = top + 9.0f * unit;
  phForEachStrokeSegment(text, [&](float x0, float y0, float x1, float y1) {
    paint.line(left + x0 * unit, bottom - y0 * unit, left + x1 * unit,
               bottom - y1 * unit, thickness, colour);
  });
}

void phAddStrokeLabel2d(PhPrimitiveBatch &batch, const PhVector2f &at,
                        std::string_view text, float heightPx,
                        float worldPerPixel, const PhColor &color, bool below) {
  if (text.empty())
    return;
  // Eight units the glyphs, a unit of margin above and below.
  const float unit = heightPx / 10.0f * worldPerPixel;
  const float width = phStrokeTextWidth(text) + 2.0f;
  const PhVector2f corner =
      below ? at - PhVector2f(0.0f, 10.0f * unit) : at; // bottom-left
  const PhVector3f quad[4] = {
      {corner.x(), corner.y(), 0.0f},
      {corner.x() + width * unit, corner.y(), 0.0f},
      {corner.x() + width * unit, corner.y() + 10.0f * unit, 0.0f},
      {corner.x(), corner.y() + 10.0f * unit, 0.0f}};
  static constexpr uint16_t kQuad[6] = {0, 1, 2, 0, 2, 3};
  batch.addTriangles(quad, 4, kQuad, 6, PhColor(0.0f, 0.0f, 0.0f, 0.6f));
  phAddStrokeText(batch, PhVector3f(corner.x() + unit, corner.y() + unit, 0.0f),
                  PhVector3f(unit, 0.0f, 0.0f), PhVector3f(0.0f, unit, 0.0f),
                  text, std::max(1.0f, heightPx / 10.0f), color);
}
