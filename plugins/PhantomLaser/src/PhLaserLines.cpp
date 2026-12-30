#include "PhLaserLines.hpp"

#include <core/PhVectorPicture.hpp>
#include <font/PhFontChoice.hpp>
#include <font/PhFontFace.hpp>
#include <font/PhTextLayout.hpp>
#include <render/PhDrawing.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace {

constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;
// How far a curve made of straight pieces may be off, in the square.
constexpr float kOff = 0.001f;

PhColor lightOf(const PhColor &color) {
  const auto part = [&](float value) {
    const float light = value * color.a;
    return std::isfinite(light) ? std::clamp(light, 0.0f, 1.0f) : 0.0f;
  };
  return {part(color.r), part(color.g), part(color.b), 1.0f};
}
bool isDark(const PhColor &light) {
  return light.r <= 0.0f && light.g <= 0.0f && light.b <= 0.0f;
}

// From the places of a drawing, Y down, to those of the square.
struct Square {
  PhVector2f middle;
  float scale;

  explicit Square(const PhVector2f &size)
      : middle{size.x() * 0.5f, size.y() * 0.5f},
        scale(2.0f / std::max({size.x(), size.y(), 1e-6f})) {}
  PhVector2f operator()(const PhVector2f &place) const {
    return {(place.x() - middle.x()) * scale, (middle.y() - place.y()) * scale};
  }
};

void add(PhLaserLines &lines, std::vector<PhVector2f> points,
         std::vector<PhColor> colors, bool closed) {
  if (points.empty() || std::ranges::all_of(colors, isDark))
    return;
  closed = closed && points.size() > 2;
  lines.push_back({std::move(points), std::move(colors), closed});
}

// Along an ellipse about the origin, from one angle to another.
void addArc(std::vector<PhVector2f> &out, const PhVector2f &middle,
            const PhVector2f &half, float from, float to, float scale) {
  const float radius = std::max(half.x(), half.y()) * scale;
  const float step =
      2.0f * std::acos(1.0f - std::min(kOff / std::max(radius, kOff), 0.3f));
  const int steps = std::clamp(
      static_cast<int>(std::ceil(std::abs(to - from) / step)), 2, 720);
  for (int i = 0; i <= steps; ++i) {
    const float at =
        std::lerp(from, to, static_cast<float>(i) / static_cast<float>(steps));
    out.emplace_back(middle.x() + half.x() * std::cos(at),
                     middle.y() + half.y() * std::sin(at));
  }
}

void addMark(PhLaserLines &lines, const PhDrawing::Mark &mark,
             const Square &square, const PhFontChoice &font,
             PhLaserLetters *middles) {
  using Kind = PhDrawing::Mark::Kind;
  const std::vector<PhColor> color = {lightOf(mark.color)};
  // Of a mark made about the origin.
  const float c = std::cos(mark.turn * kRadian),
              s = std::sin(mark.turn * kRadian);
  const auto placed = [&](std::vector<PhVector2f> points) {
    for (PhVector2f &p : points)
      p = square({mark.at.x() + p.x() * c - p.y() * s,
                  mark.at.y() + p.x() * s + p.y() * c});
    return points;
  };
  const auto all = [&](const std::vector<PhVector2f> &points) {
    std::vector<PhVector2f> out;
    out.reserve(points.size());
    for (const PhVector2f &p : points)
      out.push_back(square(p));
    return out;
  };

  switch (mark.kind) {
  case Kind::Shape:
    add(lines, all(mark.points), color, true);
    break;
  case Kind::Band: {
    // Down one side and back up the other.
    std::vector<PhVector2f> around;
    for (size_t i = 0; i + 1 < mark.points.size(); i += 2)
      around.push_back(mark.points[i]);
    for (size_t i = mark.points.size() / 2; i-- > 0;)
      around.push_back(mark.points[i * 2 + 1]);
    add(lines, all(around), color, true);
    break;
  }
  case Kind::Line: {
    const size_t count = mark.points.size();
    std::vector<PhColor> colors = color;
    if (mark.colors.size() == count || mark.widths.size() == count) {
      colors.clear();
      for (size_t i = 0; i < count; ++i) {
        const bool none = mark.widths.size() == count && mark.widths[i] <= 0.0f;
        colors.push_back(none ? PhColor(0.0f, 0.0f, 0.0f)
                         : mark.colors.size() == count ? lightOf(mark.colors[i])
                                                       : color.front());
      }
    }
    std::vector<PhVector2f> points = all(mark.points);
    const bool closed = count > 3 &&
                        mark.points.front() == mark.points.back() &&
                        (colors.size() == 1 || colors.front() == colors.back());
    if (closed) {
      points.pop_back();
      if (colors.size() > 1)
        colors.pop_back();
    }
    add(lines, std::move(points), std::move(colors), closed);
    break;
  }
  case Kind::Rect: {
    const float x = mark.half.x(), y = mark.half.y();
    const float r = std::min({mark.corner, x, y});
    std::vector<PhVector2f> edge;
    if (r <= 0.0f) {
      edge = {{-x, -y}, {x, -y}, {x, y}, {-x, y}};
    } else {
      constexpr float kRight = 90.0f * kRadian;
      const PhVector2f middles[4] = {
          {x - r, -y + r}, {x - r, y - r}, {-x + r, y - r}, {-x + r, -y + r}};
      for (int i = 0; i < 4; ++i)
        addArc(edge, middles[i], {r, r}, kRight * static_cast<float>(i - 1),
               kRight * static_cast<float>(i), square.scale);
    }
    add(lines, placed(std::move(edge)), color, true);
    break;
  }
  case Kind::Round: {
    const float around = std::clamp(mark.to - mark.from, -360.0f, 360.0f);
    const bool whole = std::abs(around) >= 360.0f;
    const float from = mark.from * kRadian;
    std::vector<PhVector2f> edge;
    addArc(edge, {0.0f, 0.0f}, mark.half, from, from + around * kRadian,
           square.scale);
    if (whole)
      edge.pop_back();
    else if (mark.width <= 0.0f)
      edge.emplace_back(0.0f, 0.0f); // a slice, with its point
    add(lines, placed(std::move(edge)), color, whole || mark.width <= 0.0f);
    break;
  }
  case Kind::Text: {
    if (!font.isReady())
      break;
    // Where PhPaintMesh::textAt has them.
    const PhTextLayout layout = phLayoutText(font, mark.text, mark.align);
    const PhFontMetrics &metrics = font.face->metrics();
    const float middle =
        (metrics.ascent + metrics.descent + layout.lastBaseline) * 0.5f;
    const float left = mark.align == PhTextAlign::Left ? 0.0f
                       : mark.align == PhTextAlign::Center
                           ? layout.width * -0.5f
                           : -layout.width;
    const auto put = [&](const PhPositionedGlyph &glyph,
                         const std::vector<PhVector2f> &way, bool closed) {
      std::vector<PhVector2f> points;
      points.reserve(way.size());
      for (const PhVector2f &point : way) {
        const PhVector2f p = glyph.placeOf(point);
        points.emplace_back((left + p.x()) * mark.height,
                            (middle - p.y()) * mark.height);
      }
      if (closed && points.size() > 1 && points.front() == points.back())
        points.pop_back();
      add(lines, placed(std::move(points)), color, closed);
    };
    for (const PhPositionedGlyph &glyph : layout.glyphs) {
      const PhFontFace &from = layout.faceOf(glyph, *font.face);
      if (!middles) {
        for (const auto &contour : from.glyphContours(glyph.glyph))
          put(glyph, contour, true);
        continue;
      }
      const auto [letter, isNew] =
          middles->try_emplace(from.keyOf(glyph.glyph));
      if (isNew)
        letter->second = phLaserMiddle(
            PhOutlines::enclosed(from.glyphContours(glyph.glyph)), true);
      for (const PhLaserWay &way : letter->second)
        put(glyph, way.points, way.closed);
    }
    break;
  }
  }
}

} // namespace

PhLaserLines phLaserLinesOf(const PhDrawing &drawing, const PhVector2f &size,
                            const PhFontChoice &font, PhLaserLetters *middles) {
  PhLaserLines lines;
  const Square square(size);
  PhDrawing own = drawing; // it shares its parts
  for (const auto &marks : own.parts())
    for (const PhDrawing::Mark &mark : *marks)
      addMark(lines, mark, square, font, middles);
  return lines;
}

PhLaserLines phLaserFrame() {
  const std::vector<PhColor> white = {PhColor(1.0f, 1.0f, 1.0f, 1.0f)};
  std::vector<PhVector2f> circle;
  addArc(circle, {0.0f, 0.0f}, {0.5f, 0.5f}, 0.0f, 360.0f * kRadian, 1.0f);
  circle.pop_back();
  return {
      {{{-1.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, -1.0f}, {-1.0f, -1.0f}},
       white,
       true},
      {{{-1.0f, 0.0f}, {1.0f, 0.0f}}, white, false},
      {{{0.0f, -1.0f}, {0.0f, 1.0f}}, white, false},
      {std::move(circle), white, true},
      {{{-0.1f, 0.7f}, {0.0f, 0.9f}, {0.1f, 0.7f}}, white, false},
  };
}

PhLaserLines phLaserLinesOf(const PhVectorPicture &picture, bool asMiddle) {
  PhLaserLines lines;
  const Square square(picture.size);
  const auto isLit = [](const PhVectorPaint &paint) {
    return paint.kind == PhVectorPaint::Kind::Solid
               ? !isDark(lightOf(paint.color))
               : !std::ranges::all_of(paint.stops, [](const auto &stop) {
                   return isDark(lightOf(stop.color));
                 });
  };
  const auto put = [&](const PhVectorPaint &paint,
                       const std::vector<PhVector2f> &way, bool closed) {
    std::vector<PhVector2f> points;
    std::vector<PhColor> colors;
    points.reserve(way.size());
    const bool solid = paint.kind == PhVectorPaint::Kind::Solid;
    if (solid)
      colors.push_back(lightOf(paint.color));
    for (const PhVector2f &p : way) {
      points.push_back(square(p));
      if (!solid)
        colors.push_back(lightOf(paint.colorAt(p)));
    }
    add(lines, std::move(points), std::move(colors), closed);
  };
  for (size_t i = 0; i < picture.shapes.size(); ++i) {
    const PhVectorPicture::Shape &shape = picture.shapes[i];
    if (!asMiddle) {
      for (const PhOutlines::Outline &outline : shape.outlines)
        put(shape.paint, outline, true);
    } else if (!shape.ways.empty()) {
      for (const PhVectorPicture::Shape::Way &way : shape.ways)
        put(shape.paint, way.points, way.closed);
    } else if (isLit(shape.paint) &&
               // Its line goes around it already.
               !(shape.edged && i + 1 < picture.shapes.size() &&
                 isLit(picture.shapes[i + 1].paint))) {
      for (const PhLaserWay &way : phLaserMiddle(shape.outlines))
        put(shape.paint, way.points, way.closed);
    }
  }
  return lines;
}
