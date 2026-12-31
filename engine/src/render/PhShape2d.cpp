#include "render/PhShape2d.hpp"

#include <algorithm>

PhRectf PhShape2d::bounds() const {
  const size_t step = floatsPerVertex();
  if (vertices.size() < step)
    return {};
  PhVector2f least(vertices[0], vertices[1]), most = least;
  for (size_t i = step; i + step <= vertices.size(); i += step) {
    least.x() = std::min(least.x(), vertices[i]);
    least.y() = std::min(least.y(), vertices[i + 1]);
    most.x() = std::max(most.x(), vertices[i]);
    most.y() = std::max(most.y(), vertices[i + 1]);
  }
  return PhRectf::fromMinMax(least, most);
}

PhShape2d PhShape2d::rect(bool flipH, bool flipV) {
  const float u0 = flipH ? 1.0f : 0.0f;
  const float u1 = flipH ? 0.0f : 1.0f;
  const float v0 = flipV ? 0.0f : 1.0f; // top
  const float v1 = flipV ? 1.0f : 0.0f; // bottom
  PhShape2d s;
  s.layout = PhVertexLayout2d::PosUV;
  s.vertices = {
      0.0f, 0.0f, u0, v0, // top-left
      1.0f, 0.0f, u1, v0, // top-right
      1.0f, 1.0f, u1, v1, // bottom-right
      0.0f, 1.0f, u0, v1, // bottom-left
  };
  s.indices = {0, 1, 2, 0, 2, 3};
  return s;
}
