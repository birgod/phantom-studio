#include "render/PhPictureShape2d.hpp"

#include "core/PhImage.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <unordered_map>
#include <vector>

namespace {

// Of the picture of colours. A gradient is as fine as this, whatever size it
// is drawn at.
constexpr int kColumns = 1024;
// What every GPU here takes; further gradients have the last one's colours.
constexpr int kMostRows = 8192;

using Texel = std::array<uint8_t, 4>;

Texel texelOf(const PhColor &color) {
  const auto byte = [](float value) {
    return static_cast<uint8_t>(
        std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
  };
  return {byte(color.r), byte(color.g), byte(color.b), byte(color.a)};
}

} // namespace

float PhPictureShape2d::kindOf(const PhVectorPaint &paint) {
  if (paint.kind == PhVectorPaint::Kind::Solid)
    return 0.0f;
  return (paint.kind == PhVectorPaint::Kind::Radial ? 1.0f : 0.0f) +
         2.0f * static_cast<float>(paint.spread);
}

PhPictureShape2d
PhPictureShape2d::make(const PhVectorPicture &picture,
                       const PhVectorPicture::Surface &surface) {
  PhPictureShape2d made;
  made.shape.layout = PhVertexLayout2d::PosPaint;
  if (surface.indices.empty() || picture.size.x() <= 0.0f ||
      picture.size.y() <= 0.0f)
    return made;

  // Where the colours of each shape are: a drawing has few of them.
  struct Place {
    int row = 0;
    float along = 0.0f; // of a plain colour
  };
  std::vector<Place> places(picture.shapes.size());
  std::vector<std::vector<Texel>> rows;
  std::map<std::vector<Texel>, int> gradients;
  std::map<Texel, Place> plain;
  int plainRow = -1;
  const auto addRow = [&](std::vector<Texel> row) {
    if (rows.size() < kMostRows)
      rows.push_back(std::move(row));
    return static_cast<int>(rows.size()) - 1;
  };
  for (size_t i = 0; i < picture.shapes.size(); ++i) {
    const PhVectorPaint &paint = picture.shapes[i].paint;
    if (paint.kind != PhVectorPaint::Kind::Solid) {
      std::vector<Texel> row(kColumns);
      for (int x = 0; x < kColumns; ++x)
        row[x] = texelOf(paint.colorAlong(static_cast<float>(x) /
                                          static_cast<float>(kColumns - 1)));
      const auto [known, isNew] = gradients.try_emplace(row, 0);
      if (isNew)
        known->second = addRow(std::move(row));
      places[i].row = known->second;
      continue;
    }
    const auto [known, isNew] = plain.try_emplace(texelOf(paint.color));
    if (isNew) {
      const int column = static_cast<int>((plain.size() - 1) % kColumns);
      if (column == 0)
        plainRow = addRow(std::vector<Texel>(kColumns));
      rows[plainRow][column] = known->first;
      known->second = {plainRow, static_cast<float>(column) /
                                     static_cast<float>(kColumns - 1)};
    }
    places[i] = known->second;
  }

  made.colors = std::make_shared<PhImage>(
      kColumns, static_cast<int>(rows.size()), PhPixelFormat::RGBA8);
  for (size_t y = 0; y < rows.size(); ++y)
    std::copy_n(rows[y].front().data(), kColumns * sizeof(Texel),
                made.colors->data() + y * kColumns * sizeof(Texel));

  // A point between two shapes is one of each.
  std::unordered_map<uint64_t, uint32_t> corners;
  corners.reserve(surface.points.size() * 2);
  made.shape.indices.reserve(surface.indices.size());
  for (size_t i = 0; i < surface.indices.size(); ++i) {
    const uint32_t point = surface.indices[i], of = surface.shapes[i / 3];
    const auto [known, isNew] =
        corners.try_emplace(static_cast<uint64_t>(of) << 32 | point,
                            static_cast<uint32_t>(corners.size()));
    made.shape.indices.push_back(known->second);
    if (!isNew)
      continue;
    const PhVector2f &at = surface.points[point];
    const PhVectorPaint &paint = picture.shapes[of].paint;
    const PhVector2f within = paint.kind == PhVectorPaint::Kind::Solid
                                  ? PhVector2f{places[of].along, 0.0f}
                                  : paint.gradientAt(at);
    made.shape.vertices.insert(made.shape.vertices.end(),
                               {at.x() / picture.size.x(),
                                1.0f - at.y() / picture.size.y(), within.x(),
                                within.y(), static_cast<float>(places[of].row),
                                kindOf(paint)});
  }
  return made;
}

PhByteArray PhPictureMaterial2d::fragmentUniform(float opacity, bool,
                                                 const PhColor &tint) const {
  const PhColor one = oneColor.value_or(PhColor{0.0f, 0.0f, 0.0f, 1.0f});
  const float values[8] = {tint.r, tint.g, tint.b, tint.a * opacity * one.a,
                           one.r,  one.g,  one.b,  oneColor ? 1.0f : 0.0f};
  return PhByteArray(reinterpret_cast<const uint8_t *>(values), sizeof(values));
}
