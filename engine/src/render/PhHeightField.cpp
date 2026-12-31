#include "render/PhHeightField.hpp"

#include "core/PhImage.hpp"
#include "core/PhMeshModify.hpp"

#include <algorithm>
#include <cmath>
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
