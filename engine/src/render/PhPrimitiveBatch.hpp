#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

// Line end style. Round caps double as joins for polylines and curves;
// butt caps cut the line off exactly at the endpoints (e.g. clipped lines).
enum class PhGpuLineCap : uint8_t { Round, Butt };

// Batched renderer for editor/debug primitives.
//
// Modern GPU APIs rasterize lines and points at a fixed 1px, so lines and
// points are expanded to screen-space quads in the vertex shader (constant
// pixel width) and antialiased with a capsule SDF in the fragment shader.
// Round caps double as round joins, so polylines and tessellated curves
// look continuous. Fill primitives are plain per-vertex colored triangles.
//
// Positions are world space (or any space consistent with the
// viewProjection passed to flush); widths and sizes are viewport pixels, of the
// size passed to flush.
// Usage: clear(), add*() calls, then flush() inside an active render pass.
class PH_API PhPrimitiveBatch {
public:
  PhPrimitiveBatch();
  ~PhPrimitiveBatch();

  PhPrimitiveBatch(const PhPrimitiveBatch &) = delete;
  PhPrimitiveBatch &operator=(const PhPrimitiveBatch &) = delete;
  PhPrimitiveBatch(PhPrimitiveBatch &&) = delete;
  PhPrimitiveBatch &operator=(PhPrimitiveBatch &&) = delete;

  // Depth attachment format of the render pass flush() runs in
  // (Unknown when the pass has no depth attachment). Default: D32F.
  void setDepthFormat(PhGpuTextureFormat format);

  // Enable depth testing (LESS) against the render pass depth attachment so
  // primitives are occluded by previously drawn geometry. Depth is never
  // written. Default: false (primitives draw as an overlay on top).
  void setDepthTest(bool enable);

  // MSAA sample count of the target this batch draws into. Defaults to the GPU
  // setting, which is what the 2D path renders at; the 3D overlay pass draws
  // onto the single-sampled display image and sets Count1.
  void setSampleCount(PhGpuSampleCount count);

  void clear();
  bool isEmpty() const;

  // Lines and points (antialiased, constant pixel width)
  void addPoint(const PhVector3f &position, float sizePx, const PhColor &color);
  void addLine(const PhVector3f &p0, const PhVector3f &p1, float widthPx,
               const PhColor &color, PhGpuLineCap cap = PhGpuLineCap::Round);
  void addPolyline(const PhVector3f *points, size_t count, float widthPx,
                   const PhColor &color, bool closed = false);
  void addCircle(const PhVector3f &center, const PhVector3f &ax0,
                 const PhVector3f &ax1, float radius, float widthPx,
                 const PhColor &color, int segments = 48);
  void addWireBox(const PhVector3f &center, const PhVector3f &halfExtents,
                  float widthPx, const PhColor &color);
  void addWireSphere(const PhVector3f &center, float radius, float widthPx,
                     const PhColor &color, int segments = 48);
  void addFrustum(const PhVector3f &origin, const PhVector3f corners[4],
                  float widthPx, const PhColor &color);

  // 2D conveniences (z = 0)
  void addRect2d(float x, float y, float w, float h, float widthPx,
                 const PhColor &color);
  void addCircle2d(float cx, float cy, float radius, float widthPx,
                   const PhColor &color, int segments = 48);

  // Filled triangles (MSAA-antialiased)
  void addTriangles(const PhVector3f *vertices, size_t vertexCount,
                    const uint16_t *indices, size_t indexCount,
                    const PhColor &color);
  void addBox(const PhVector3f &center, const PhVector3f &halfExtents,
              const PhColor &color);
  void addCone(const PhVector3f &base, const PhVector3f &dir, float length,
               float radius, const PhColor &color, int segments = 16);
  void addSphere(const PhVector3f &center, float radius, const PhColor &color,
                 int segments = 16);

  // Upload and draw everything added since clear(). Must be called inside
  // a render pass whose attachments match setDepthFormat() and the engine
  // MSAA setting. Fills draw first, lines and points on top.
  // When scissors are given, the same content is drawn once per scissor
  // rect (clip regions); the scissor is restored to the full viewport after.
  // Where the pass's viewport has more pixels than the size given here, as on
  // an enlarged screen, widths and scissors are as much larger, and edges as
  // fine as its pixels are.
  bool flush(PhGpuCommandBuffer &cb, const PhMatrix4f &viewProjection,
             float viewportWidth, float viewportHeight,
             const PhGpuScissor *scissors = nullptr, size_t scissorCount = 0);

  // Release GPU resources (pipelines, buffers)
  void invalidate();

private:
  bool ensurePipelines();

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
