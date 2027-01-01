#include "render/PhHeightField.hpp"

#include "core/PhImage.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshModify.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

void PhHeightField::measure() {
  // Between four corners it is no steeper than along their sides.
  float along = 0.0f, across = 0.0f;
  for (uint32_t z = 0; z < rows; ++z)
    for (uint32_t x = 0; x < columns; ++x) {
      const float *const here = &values[size_t{z} * columns + x];
      if (x + 1 < columns)
        along = std::max(along, std::abs(here[1] - here[0]));
      if (z + 1 < rows)
        across = std::max(across, std::abs(here[columns] - here[0]));
    }
  along *= float(columns - 1) / (2.0f * half.x());
  across *= float(rows - 1) / (2.0f * half.y());
  least = 1.0f / std::sqrt(1.0f + along * along + across * across);
}

PhVector3f PhHeightField::reach() const {
  float high = 0.0f;
  for (const float value : values)
    high = std::max(high, std::abs(value));
  return {half.x(), high, half.y()};
}

float PhHeightField::at(float x, float z) const {
  const auto place = [](float along, float reach, uint32_t corners) {
    const float whole = (along / reach + 1.0f) * 0.5f * float(corners - 1);
    const float within = std::clamp(whole, 0.0f, float(corners - 1));
    const uint32_t low = std::min(uint32_t(within), corners - 2);
    return std::pair(low, within - float(low));
  };
  const auto [column, right] = place(x, half.x(), columns);
  const auto [row, front] = place(z, half.y(), rows);
  const float *const here = &values[size_t{row} * columns + column];
  return std::lerp(std::lerp(here[0], here[1], right),
                   std::lerp(here[columns], here[columns + 1], right), front);
}

std::shared_ptr<const PhHeightField>
PhHeightField::read(const PhImage &picture, const PhVector2f &half,
                    float height, float middle, uint32_t most) {
  if (!picture.isValid())
    return nullptr;
  auto made = std::make_shared<PhHeightField>();
  made->half = {std::max(half.x(), 1e-4f), std::max(half.y(), 1e-4f)};
  const auto cornersOf = [most](int pixels) {
    return std::clamp(uint32_t(pixels) + 1, 2u, std::max(most, 2u));
  };
  made->columns = cornersOf(picture.width());
  made->rows = cornersOf(picture.height());
  const float right = float(made->columns - 1), front = float(made->rows - 1);
  made->values.reserve(size_t{made->columns} * made->rows);
  for (uint32_t z = 0; z < made->rows; ++z)
    for (uint32_t x = 0; x < made->columns; ++x) {
      const float bright =
          PhMeshModify::brightness(picture, {1.0f - x / right, z / front});
      const float value = (bright - middle) * height;
      made->values.push_back(std::isfinite(value) ? value : 0.0f);
    }

  const auto [black, white] =
      std::minmax({-middle * height, (1.0f - middle) * height});
  const auto [lowest, highest] = std::ranges::minmax(made->values);
  // Brighter than white counts, and not what white is off by in adding it up:
  // one picture of a video would have another range than the next.
  const float off = (white - black) * 1e-4f;
  made->range = {lowest < black - off ? lowest : black,
                 highest > white + off ? highest : white};

  made->measure();
  return made;
}

std::shared_ptr<const PhHeightField> PhHeightField::read(const PhMesh3d &mesh,
                                                         uint32_t most) {
  const auto vertices = mesh.vertices();
  const PhAABB &bounds = mesh.localBounds();
  if (vertices.size() < 4 || !bounds.isValid())
    return nullptr;
  // How many places there are along a side, evenly from end to end.
  const auto placesAlong = [&](int axis) -> uint32_t {
    std::vector<float> all;
    all.reserve(vertices.size());
    for (const PhMesh3d::Vertex &vertex : vertices)
      all.push_back(vertex.position[axis]);
    std::ranges::sort(all);
    const float side = all.back() - all.front();
    if (!(side > 0.0f) || !(std::abs(all.back() + all.front()) < side * 1e-3f))
      return 0;
    uint32_t count = 1;
    float last = all.front();
    for (const float at : all)
      if (at - last > side * 1e-5f) {
        ++count;
        last = at;
      }
    return count;
  };
  const uint32_t columns = placesAlong(0);
  const uint32_t rows = columns >= 2 ? placesAlong(2) : 0;
  if (rows < 2 || size_t{columns} * rows > vertices.size() ||
      mesh.indexCount() != size_t{columns - 1} * (rows - 1) * 6)
    return nullptr;

  auto made = std::make_shared<PhHeightField>();
  const PhVector2f half(bounds.max.x(), bounds.max.z());
  made->half = half;
  made->columns = columns;
  made->rows = rows;
  constexpr float kNone = std::numeric_limits<float>::quiet_NaN();
  made->values.assign(size_t{columns} * rows, kNone);
  const float within = 1e-4f * std::max(half.x(), half.y());
  for (const PhMesh3d::Vertex &vertex : vertices) {
    const PhVector3f &at = vertex.position;
    const float x = (at.x() / half.x() + 1.0f) * 0.5f * float(columns - 1),
                z = (at.z() / half.y() + 1.0f) * 0.5f * float(rows - 1);
    const float column = std::round(x), row = std::round(z);
    if (!(std::abs(x - column) < 0.05f) || !(std::abs(z - row) < 0.05f) ||
        !std::isfinite(at.y()))
      return nullptr;
    float &value = made->values[size_t(row) * columns + size_t(column)];
    // Two there at another height are a wall, which it cannot have.
    if (!std::isnan(value) && std::abs(value - at.y()) > within)
      return nullptr;
    value = at.y();
  }
  if (std::ranges::any_of(made->values, [](float v) { return std::isnan(v); }))
    return nullptr;
  if (columns > most || rows > most) {
    PhHeightField fewer;
    fewer.half = made->half;
    fewer.columns = std::min(columns, most);
    fewer.rows = std::min(rows, most);
    for (uint32_t z = 0; z < fewer.rows; ++z)
      for (uint32_t x = 0; x < fewer.columns; ++x)
        fewer.values.push_back(made->at(
            (2.0f * float(x) / float(fewer.columns - 1) - 1.0f) *
                made->half.x(),
            (2.0f * float(z) / float(fewer.rows - 1) - 1.0f) * made->half.y()));
    *made = std::move(fewer);
  }
  // With room to spare: a ground that moves a little has the same.
  const auto [lowest, highest] = std::ranges::minmax(made->values);
  const float room =
      std::exp2(std::ceil(std::log2(std::max(highest - lowest, 1e-3f))) - 2.0f);
  made->range = {std::floor(lowest / room) * room,
                 std::ceil(highest / room) * room};
  made->measure();
  return made;
}
