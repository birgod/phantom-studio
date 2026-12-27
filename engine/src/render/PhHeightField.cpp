#include "render/PhHeightField.hpp"

#include "core/PhImage.hpp"
#include "core/PhMeshModify.hpp"

#include <algorithm>
#include <cmath>

PhVector3f PhHeightField::reach() const {
  float high = 0.0f;
  for (const float value : values)
    high = std::max(high, std::abs(value));
  return {half.x(), high, half.y()};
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

  // Between four corners it is no steeper than along their sides.
  float along = 0.0f, across = 0.0f;
  for (uint32_t z = 0; z < made->rows; ++z)
    for (uint32_t x = 0; x < made->columns; ++x) {
      const float *const here = &made->values[size_t{z} * made->columns + x];
      if (x + 1 < made->columns)
        along = std::max(along, std::abs(here[1] - here[0]));
      if (z + 1 < made->rows)
        across = std::max(across, std::abs(here[made->columns] - here[0]));
    }
  along *= right / (2.0f * made->half.x());
  across *= front / (2.0f * made->half.y());
  made->least = 1.0f / std::sqrt(1.0f + along * along + across * across);
  return made;
}
