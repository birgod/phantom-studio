#include "core/PhVectorPicture.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <span>
#include <unordered_map>
#include <utility>

namespace {

using PhOutlines::Outline;

// Finds the shapes at a place without asking every one of them.
class Finder {
public:
  explicit Finder(const PhVectorPicture &picture) : _picture(picture) {
    _inside.reserve(picture.shapes.size());
    for (const auto &shape : picture.shapes) {
      _inside.emplace_back(shape.outlines);
      _opaque.push_back(shape.paint.isOpaque());
    }
    _cells.resize(kAcross * kAcross);
    for (uint32_t i = 0; i < _inside.size(); ++i) {
      const PhOutlines::Inside &shape = _inside[i];
      if (shape.most().x() < shape.least().x())
        continue;
      for (int y = cell(shape.least().y(), picture.size.y());
           y <= cell(shape.most().y(), picture.size.y()); ++y)
        for (int x = cell(shape.least().x(), picture.size.x());
             x <= cell(shape.most().x(), picture.size.x()); ++x)
          _cells[static_cast<size_t>(y * kAcross + x)].push_back(i);
    }
  }

  // What is seen at a place, from the lowest up: nothing under an opaque one.
  std::vector<uint32_t> at(const PhVector2f &place) const {
    std::vector<uint32_t> seen;
    const auto &near = _cells[static_cast<size_t>(
        cell(place.y(), _picture.size.y()) * kAcross +
        cell(place.x(), _picture.size.x()))];
    for (size_t i = near.size(); i-- > 0;)
      if (_inside[near[i]].contains(place)) {
        seen.push_back(near[i]);
        if (_opaque[near[i]])
          break;
      }
    std::ranges::reverse(seen);
    return seen;
  }

private:
  static constexpr int kAcross = 64;
  static int cell(float at, float size) {
    return std::clamp(static_cast<int>(at / std::max(size, 1e-6f) * kAcross), 0,
                      kAcross - 1);
  }
  const PhVectorPicture &_picture;
  std::vector<PhOutlines::Inside> _inside;
  std::vector<bool> _opaque;
  std::vector<std::vector<uint32_t>> _cells;
};

std::vector<Outline> allOutlines(const PhVectorPicture &picture) {
  std::vector<Outline> all;
  for (const auto &shape : picture.shapes)
    all.insert(all.end(), shape.outlines.begin(), shape.outlines.end());
  return all;
}

PhColor over(const PhColor &top, const PhColor &under) {
  const float a = top.a + under.a * (1.0f - top.a);
  if (a <= 0.0f)
    return {0.0f, 0.0f, 0.0f, 0.0f};
  const auto mix = [&](float t, float u) {
    return (t * top.a + u * under.a * (1.0f - top.a)) / a;
  };
  return {mix(top.r, under.r), mix(top.g, under.g), mix(top.b, under.b), a};
}

// Lines across a gradient, near enough to one another for the colours between
// them to be as good as drawn. A vertex has one colour, and a face few of them.
void addBands(const PhVectorPaint &paint, const PhOutlines::Inside &shape,
              std::vector<Outline> &cuts) {
  if (paint.kind != PhVectorPaint::Kind::Linear &&
      paint.kind != PhVectorPaint::Kind::Radial)
    return;
  const auto &m = paint.toGradient;
  const double turn = double(m[0]) * m[3] - double(m[1]) * m[2];
  if (std::abs(turn) < 1e-20)
    return;
  const auto back = [&](double x, double y) {
    x -= m[4];
    y -= m[5];
    return PhVector2f(static_cast<float>((m[3] * x - m[2] * y) / turn),
                      static_cast<float>((m[0] * y - m[1] * x) / turn));
  };
  // What of the gradient is under the shape.
  float least = 1e30f, most = -1e30f, low = 1e30f, high = -1e30f;
  for (const PhVector2f &corner :
       {shape.least(), shape.most(),
        PhVector2f(shape.least().x(), shape.most().y()),
        PhVector2f(shape.most().x(), shape.least().y())}) {
    const PhVector2f p = paint.gradientAt(corner);
    const float along = paint.alongAt(p);
    least = std::min(least, along);
    most = std::max(most, along);
    low = std::min(low, p.y());
    high = std::max(high, p.y());
  }
  if (paint.kind == PhVectorPaint::Kind::Radial)
    least = 0.0f; // it may be in the middle
  // All the same way round as the outlines of the shapes.
  const auto add = [&](Outline outline) {
    if (turn < 0.0)
      std::ranges::reverse(outline);
    cuts.push_back(std::move(outline));
  };
  const bool pads = paint.spread == PhVectorPaint::Spread::Pad;
  const float from = pads ? std::max(least, 0.0f) : least;
  const float to = pads ? std::min(most, 1.0f) : most;
  // One that is repeated ever so often is no gradient to the eye any more.
  if (paint.stops.empty() || to - from > 64.0f)
    return;
  // As many as the colours are apart: between two of them light is not halfway
  // where the colour is.
  std::vector<float> within = {0.0f, paint.stops.front().at};
  for (size_t i = 1; i < paint.stops.size(); ++i) {
    const auto &a = paint.stops[i - 1], &b = paint.stops[i];
    const float apart = std::max(
        {std::abs(a.color.r - b.color.r), std::abs(a.color.g - b.color.g),
         std::abs(a.color.b - b.color.b), std::abs(a.color.a - b.color.a)});
    const int steps = std::max(static_cast<int>(std::ceil(apart * 8.0f)), 1);
    for (int k = 1; k <= steps; ++k)
      within.push_back(a.at + (b.at - a.at) * static_cast<float>(k) /
                                  static_cast<float>(steps));
  }
  // One ring close to the middle has its colour.
  if (paint.kind == PhVectorPaint::Kind::Radial)
    within.push_back(1.0f / 64.0f);
  std::vector<float> places;
  for (float whole = std::floor(from); whole <= to; whole += 1.0f)
    for (const float at : within) {
      const bool turned = paint.spread == PhVectorPaint::Spread::Reflect &&
                          static_cast<long>(whole) % 2 != 0;
      places.push_back(whole + (turned ? 1.0f - at : at));
    }
  std::ranges::sort(places);
  float last = -1e30f;
  std::vector<float> kept;
  for (const float at : places)
    if (at >= from && at <= to && at - last > 1.0f / 256.0f)
      kept.push_back(last = at);

  if (paint.kind == PhVectorPaint::Kind::Linear) {
    const float beyond = (high - low) * 0.01f + 1e-4f;
    low -= beyond;
    high += beyond;
    for (size_t i = 0; i + 1 < kept.size(); i += 2)
      add({back(kept[i], low), back(kept[i + 1], low), back(kept[i + 1], high),
           back(kept[i], high)});
    if (kept.size() % 2 == 1)
      add({back(kept.back(), low), back(most + 1.0f, low),
           back(most + 1.0f, high), back(kept.back(), high)});
  } else {
    constexpr int kRound = 40;
    const PhVector2f focal = paint.focalWithin();
    const float inner = paint.focalRadiusWithin();
    for (const float at : kept) {
      if (at <= 0.0f)
        continue;
      Outline ring;
      const double radius = inner + (1.0 - inner) * at;
      for (int i = 0; i < kRound; ++i) {
        const double a = 2.0 * std::numbers::pi * i / kRound;
        ring.push_back(back(focal.x() * (1.0 - at) + radius * std::cos(a),
                            focal.y() * (1.0 - at) + radius * std::sin(a)));
      }
      add(std::move(ring));
    }
  }
}

} // namespace

PhVector2f PhVectorPaint::gradientAt(const PhVector2f &p) const {
  const auto &m = toGradient;
  return {m[0] * p.x() + m[2] * p.y() + m[4],
          m[1] * p.x() + m[3] * p.y() + m[5]};
}

PhVector2f PhVectorPaint::focalWithin() const {
  constexpr float kMost = 0.99f;
  const float off = focal.norm();
  return off > kMost ? PhVector2f(focal * (kMost / off)) : focal;
}
float PhVectorPaint::focalRadiusWithin() const {
  return std::clamp(focalRadius, 0.0f, 0.99f);
}

// As gradient2d.hlsli has it.
float PhVectorPaint::alongAt(const PhVector2f &p) const {
  if (kind == Kind::Linear)
    return p.x();
  if (kind == Kind::Angular) {
    const float turns =
        std::atan2(p.y(), p.x()) / (2.0f * std::numbers::pi_v<float>);
    return turns - std::floor(turns);
  }
  if (!isOffCentre())
    return p.norm();
  // The largest circle through here of those between the two.
  const PhVector2f from = focalWithin(), out(p - from);
  const float inner = focalRadiusWithin(), grows = 1.0f - inner;
  const float a = from.squaredNorm() - grows * grows;
  const float b = inner * grows - out.dot(from);
  const float c = out.squaredNorm() - inner * inner;
  if (std::abs(a) < 1e-6f)
    return std::abs(b) < 1e-12f ? 0.0f : c / (2.0f * b);
  return (b - std::sqrt(std::max(b * b - a * c, 0.0f))) / a;
}

PhColor PhVectorPaint::colorAlong(float along) const {
  if (stops.empty())
    return color;
  if (along <= stops.front().at)
    return stops.front().color;
  for (size_t i = 1; i < stops.size(); ++i) {
    const Stop &a = stops[i - 1], &b = stops[i];
    if (along >= b.at)
      continue;
    const float t = (along - a.at) / std::max(b.at - a.at, 1e-9f);
    const auto mix = [t](float from, float to) {
      return from + (to - from) * t;
    };
    return {mix(a.color.r, b.color.r), mix(a.color.g, b.color.g),
            mix(a.color.b, b.color.b), mix(a.color.a, b.color.a)};
  }
  return stops.back().color;
}

float PhVectorPaint::offsetWithin() const {
  if (kind == Kind::Angular || spread == Spread::Repeat)
    return offset - std::floor(offset);
  if (spread == Spread::Reflect)
    return offset - 2.0f * std::floor(offset * 0.5f);
  return offset;
}

PhColor PhVectorPaint::colorAt(const PhVector2f &place) const {
  if (kind == Kind::Solid)
    return color;
  float along = alongAt(gradientAt(place)) - offsetWithin();
  if (kind == Kind::Angular || spread == Spread::Repeat)
    along -= std::floor(along);
  else if (spread == Spread::Reflect)
    along = 1.0f - std::abs(along - 2.0f * std::floor(along * 0.5f) - 1.0f);
  return colorAlong(along);
}

float PhVectorPaint::mostOpacity() const {
  if (kind == Kind::Solid)
    return color.a;
  float most = 0.0f;
  for (const Stop &stop : stops)
    most = std::max(most, stop.color.a);
  return most;
}

bool PhVectorPaint::isOpaque() const {
  constexpr float kWhole = 0.998f;
  return kind == Kind::Solid ? color.a >= kWhole
                             : std::ranges::all_of(stops, [](const Stop &stop) {
                                 return stop.color.a >= kWhole;
                               });
}

PhVectorPicture::Surface PhVectorPicture::surface() const {
  Surface result;
  PhOutlines::Triangles made = PhOutlines::triangles(allOutlines(*this), false);
  const Finder finder(*this);
  result.indices.reserve(made.indices.size());
  result.shapes.reserve(made.indices.size() / 3);
  for (size_t i = 0; i < made.indices.size(); i += 3) {
    const uint32_t *corner = &made.indices[i];
    const PhVector2f middle((made.points[corner[0]] + made.points[corner[1]] +
                             made.points[corner[2]]) *
                            (1.0f / 3.0f));
    for (const uint32_t shape : finder.at(middle)) {
      result.indices.insert(result.indices.end(), corner, corner + 3);
      result.shapes.push_back(shape);
    }
  }
  result.points = std::move(made.points);
  return result;
}

PhMeshExtrude::Solid PhVectorPicture::solid(float scale,
                                            const PhMeshExtrude::Settings &how,
                                            const SolidColors &colors) const {
  const auto place = [&](const PhVector2f &p) {
    return PhVector2f((p.x() - size.x() * 0.5f) * scale,
                      (size.y() * 0.5f - p.y()) * scale);
  };
  const auto from = [&](const PhVector3f &p) {
    return PhVector2f(p.x() / scale + size.x() * 0.5f,
                      size.y() * 0.5f - p.y() / scale);
  };
  // What is hardly there, a shadow or a shine, is no body: it colours what is
  // under it. But a drawing of nothing else is as it is.
  std::vector<Outline> outlines, cuts;
  for (const Shape &shape : shapes)
    if (shape.paint.mostOpacity() >= 0.5f)
      outlines.insert(outlines.end(), shape.outlines.begin(),
                      shape.outlines.end());
  if (outlines.empty())
    outlines = allOutlines(*this);
  if (colors.faces) {
    cuts = allOutlines(*this);
    for (const Shape &shape : shapes)
      addBands(shape.paint, PhOutlines::Inside(shape.outlines), cuts);
  }
  for (auto *lot : {&outlines, &cuts})
    for (Outline &outline : *lot) {
      for (PhVector2f &p : outline)
        p = place(p);
      // Seen the right way up, the inside is on the other side.
      std::ranges::reverse(outline);
    }
  PhMeshExtrude::Solid solid = PhMeshExtrude::extrude(outlines, how, cuts);
  if (!colors.faces && !colors.sides)
    return solid;

  const Finder finder(*this);
  const auto colorOf = [&](const std::vector<uint32_t> &seen,
                           const PhVector2f &at) {
    PhColor color(0.0f, 0.0f, 0.0f, 0.0f);
    for (const uint32_t shape : seen)
      color = over(shapes[shape].paint.colorAt(at), color);
    if (colors.linear)
      for (float *part : {&color.r, &color.g, &color.b})
        *part = std::pow(std::max(*part, 0.0f), 2.2f);
    return color;
  };
  // The triangles in the colours of the shapes there. A point between two of
  // them has a vertex for each: nothing runs from one into the next.
  const std::vector<PhMesh3d::Vertex> plain = std::move(solid.vertices);
  solid.vertices.clear();
  solid.vertices.reserve(plain.size() * 2);
  const float in = std::max(size.x(), size.y()) * 1e-3f;
  const auto paint = [&](std::vector<uint32_t> &indices, bool colored,
                         bool sides) {
    std::map<std::vector<uint32_t>, uint32_t> stacks;
    std::unordered_map<uint64_t, uint32_t> made;
    made.reserve(indices.size());
    std::vector<uint32_t> last;
    for (size_t i = 0; i < indices.size(); i += 3) {
      std::vector<uint32_t> seen;
      if (colored) {
        const PhMesh3d::Vertex &a = plain[indices[i]],
                               &b = plain[indices[i + 1]],
                               &c = plain[indices[i + 2]];
        PhVector2f middle =
            from((a.position + b.position + c.position) * (1.0f / 3.0f));
        if (sides) {
          // A little inside of the edge it is at. Outwards in the picture,
          // whose Y is down.
          const PhVector3f normal = a.normal + b.normal + c.normal;
          const PhVector2f out(normal.x(), -normal.y());
          if (const float length = out.norm(); length > 1e-4f)
            middle = PhVector2f(middle - out * (in / length));
        }
        seen = finder.at(middle);
        // A sliver right on a line may be in none.
        if (seen.empty())
          seen = last;
      }
      const uint64_t stack =
          stacks.try_emplace(seen, static_cast<uint32_t>(stacks.size()))
              .first->second;
      for (size_t k = i; k < i + 3; ++k) {
        const uint32_t index = indices[k];
        const auto [known, isNew] = made.try_emplace(
            stack << 32 | index, static_cast<uint32_t>(solid.vertices.size()));
        if (isNew) {
          PhMesh3d::Vertex vertex = plain[index];
          if (!seen.empty())
            vertex.color = colorOf(seen, from(vertex.position));
          solid.vertices.push_back(vertex);
        }
        indices[k] = known->second;
      }
      last = std::move(seen);
    }
  };
  paint(solid.faces, colors.faces, false);
  paint(solid.sides, colors.sides, true);
  return solid;
}
