#pragma once

#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <vector>

// Vertex layout of a 2D shape. Picks the vertex attributes and the shader
// family the renderer pairs it with. Extend as new shape kinds appear.
enum class PhVertexLayout2d {
  PosUV, // float2 position + float2 uv (textured: sprite / warp / text atlas)
  PosAlpha, // float2 position + float  alpha (solid shape: mask)
  Pos,      // float2 position only (solid geometry: polygon text)
  PosPaint, // float2 position + float4 of its paint (PhPictureShape2d)
  // float2 position + float2 uv + float2 how much of the material's colour and
  // of how opaque that is there is + float4 of a colour added to it
  PosUVMix,
};

/**
 * @brief Geometry drawn by PhShapeRenderer2d
 *
 * Interleaved float vertices in `layout` plus indices. Shape providers (warp /
 * mask) build these; the default is a unit rect. The renderer keys its pipeline
 * on (shader, layout) and re-uploads when `revision` changes.
 */
class PH_API PhShape2d {
public:
  PhVertexLayout2d layout = PhVertexLayout2d::PosUV;
  std::vector<float> vertices; // interleaved per layout
  std::vector<uint32_t> indices;
  uint64_t revision = 0; // bump when geometry changes (upload cache)

  uint32_t floatsPerVertex() const {
    switch (layout) {
    case PhVertexLayout2d::PosUV:
      return 4u;
    case PhVertexLayout2d::PosAlpha:
      return 3u;
    case PhVertexLayout2d::Pos:
      return 2u;
    case PhVertexLayout2d::PosPaint:
      return 6u;
    case PhVertexLayout2d::PosUVMix:
      return 10u;
    }
    return 4u;
  }
  uint32_t stride() const { return floatsPerVertex() * sizeof(float); }
  uint32_t vertexCount() const {
    return static_cast<uint32_t>(vertices.size()) / floatsPerVertex();
  }
  uint32_t indexCount() const { return static_cast<uint32_t>(indices.size()); }
  bool empty() const { return indices.empty(); }
  // Around all of its vertices.
  PhRectf bounds() const;

  // Unit quad (0,0)-(1,1), PosUV. Base V inverted (SDL3 GPU V=0 at bottom);
  // flipV restores the natural orientation.
  static PhShape2d rect(bool flipH = false, bool flipV = false);
};
