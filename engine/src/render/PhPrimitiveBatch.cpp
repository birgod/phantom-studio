#include "render/PhPrimitiveBatch.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"

#include <cmath>
#include <cstring>
#include <numbers>
#include <optional>
#include <vector>

namespace {

struct LineInstance {
  float p0[3];
  float p1[3];
  float width;
  float color[4];
  float cap; // 0 = round, 1 = butt
};
static_assert(sizeof(LineInstance) == 48);

struct FillVertex {
  float position[3];
  float color[4];
};
static_assert(sizeof(FillVertex) == 28);

struct LineFrameUniform {
  float viewProjection[16];
  float viewportSize[2];
  float pixelRatio;
  float pad;
};
static_assert(sizeof(LineFrameUniform) == 80);

struct FillFrameUniform {
  float viewProjection[16];
};
static_assert(sizeof(FillFrameUniform) == 64);

void perpBasis(const PhVector3f &d, PhVector3f &u, PhVector3f &v) {
  PhVector3f ref(0.0f, 1.0f, 0.0f);
  if (std::abs(d.dot(ref)) > 0.9f)
    ref = PhVector3f(1.0f, 0.0f, 0.0f);
  u = d.cross(ref).normalized();
  v = d.cross(u).normalized();
}

// Grow-only stream buffer reused across frames
bool uploadStream(std::unique_ptr<PhGpuBuffer> &buffer, PhGpuDevice *device,
                  PhGpuBufferType type, const void *data, uint32_t bytes) {
  if (!buffer || buffer->size() < bytes) {
    buffer = device->newBuffer();
    buffer->setType(type);
    buffer->setUsage(PhGpuBufferUsage::Stream);
    buffer->setSize(bytes * 2);
    if (!buffer->create()) {
      buffer.reset();
      return false;
    }
  }
  return buffer->update(
      PhByteArray(reinterpret_cast<const uint8_t *>(data), bytes));
}

} // namespace

struct PhPrimitiveBatch::Impl {
  std::vector<LineInstance> lines;
  std::vector<FillVertex> fillVertices;
  std::vector<uint32_t> fillIndices;

  std::unique_ptr<PhGpuShader> lineShader;
  std::unique_ptr<PhGpuShader> fillShader;
  std::shared_ptr<PhGpuPipeline> linePipeline;
  std::shared_ptr<PhGpuPipeline> fillPipeline;
  std::unique_ptr<PhGpuBuffer> lineBuffer;
  std::unique_ptr<PhGpuBuffer> fillVertexBuffer;
  std::unique_ptr<PhGpuBuffer> fillIndexBuffer;

  PhGpuTextureFormat depthFormat = PhGpuTextureFormat::D32F;
  bool depthTest = false;
  std::optional<PhGpuSampleCount> sampleCount;
};

PhPrimitiveBatch::PhPrimitiveBatch() : _impl(std::make_unique<Impl>()) {}

PhPrimitiveBatch::~PhPrimitiveBatch() = default;

void PhPrimitiveBatch::setDepthFormat(PhGpuTextureFormat format) {
  if (_impl->depthFormat == format)
    return;
  _impl->depthFormat = format;
  invalidate();
}

void PhPrimitiveBatch::setDepthTest(bool enable) {
  if (_impl->depthTest == enable)
    return;
  _impl->depthTest = enable;
  invalidate();
}

void PhPrimitiveBatch::setSampleCount(PhGpuSampleCount count) {
  if (_impl->sampleCount == count)
    return;
  _impl->sampleCount = count;
  invalidate();
}

void PhPrimitiveBatch::clear() {
  _impl->lines.clear();
  _impl->fillVertices.clear();
  _impl->fillIndices.clear();
}

bool PhPrimitiveBatch::isEmpty() const {
  return _impl->lines.empty() && _impl->fillIndices.empty();
}

// ---------------------------------------------------------------------------
// Lines and points
// ---------------------------------------------------------------------------

void PhPrimitiveBatch::addPoint(const PhVector3f &position, float sizePx,
                                const PhColor &color) {
  addLine(position, position, sizePx, color);
}

void PhPrimitiveBatch::addLine(const PhVector3f &p0, const PhVector3f &p1,
                               float widthPx, const PhColor &color,
                               PhGpuLineCap cap) {
  LineInstance line;
  line.p0[0] = p0.x();
  line.p0[1] = p0.y();
  line.p0[2] = p0.z();
  line.p1[0] = p1.x();
  line.p1[1] = p1.y();
  line.p1[2] = p1.z();
  line.width = widthPx;
  line.color[0] = color.r;
  line.color[1] = color.g;
  line.color[2] = color.b;
  line.color[3] = color.a;
  line.cap = cap == PhGpuLineCap::Butt ? 1.0f : 0.0f;
  _impl->lines.push_back(line);
}

void PhPrimitiveBatch::addPolyline(const PhVector3f *points, size_t count,
                                   float widthPx, const PhColor &color,
                                   bool closed) {
  if (!points || count < 2)
    return;
  for (size_t i = 0; i + 1 < count; ++i)
    addLine(points[i], points[i + 1], widthPx, color);
  if (closed)
    addLine(points[count - 1], points[0], widthPx, color);
}

void PhPrimitiveBatch::addCircle(const PhVector3f &center,
                                 const PhVector3f &ax0, const PhVector3f &ax1,
                                 float radius, float widthPx,
                                 const PhColor &color, int segments) {
  std::vector<PhVector3f> points;
  points.reserve(segments);
  for (int i = 0; i < segments; ++i) {
    float a = i * 2.0f * std::numbers::pi_v<float> / segments;
    points.push_back(center + ax0 * (std::cos(a) * radius) +
                     ax1 * (std::sin(a) * radius));
  }
  addPolyline(points.data(), points.size(), widthPx, color, true);
}

void PhPrimitiveBatch::addWireBox(const PhVector3f &center,
                                  const PhVector3f &halfExtents, float widthPx,
                                  const PhColor &color) {
  const float x = halfExtents.x(), y = halfExtents.y(), z = halfExtents.z();
  const PhVector3f c[8] = {
      center + PhVector3f(-x, -y, -z), center + PhVector3f(x, -y, -z),
      center + PhVector3f(x, y, -z),   center + PhVector3f(-x, y, -z),
      center + PhVector3f(-x, -y, z),  center + PhVector3f(x, -y, z),
      center + PhVector3f(x, y, z),    center + PhVector3f(-x, y, z),
  };
  const int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                            {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
  for (auto &e : edges)
    addLine(c[e[0]], c[e[1]], widthPx, color);
}

void PhPrimitiveBatch::addWireSphere(const PhVector3f &center, float radius,
                                     float widthPx, const PhColor &color,
                                     int segments) {
  addCircle(center, {1, 0, 0}, {0, 1, 0}, radius, widthPx, color, segments);
  addCircle(center, {1, 0, 0}, {0, 0, 1}, radius, widthPx, color, segments);
  addCircle(center, {0, 1, 0}, {0, 0, 1}, radius, widthPx, color, segments);
}

void PhPrimitiveBatch::addFrustum(const PhVector3f &origin,
                                  const PhVector3f corners[4], float widthPx,
                                  const PhColor &color) {
  for (int i = 0; i < 4; ++i)
    addLine(origin, corners[i], widthPx, color);
  for (int i = 0; i < 4; ++i)
    addLine(corners[i], corners[(i + 1) % 4], widthPx, color);
}

void PhPrimitiveBatch::addRect2d(float x, float y, float w, float h,
                                 float widthPx, const PhColor &color) {
  const PhVector3f points[4] = {
      {x, y, 0}, {x + w, y, 0}, {x + w, y + h, 0}, {x, y + h, 0}};
  addPolyline(points, 4, widthPx, color, true);
}

void PhPrimitiveBatch::addCircle2d(float cx, float cy, float radius,
                                   float widthPx, const PhColor &color,
                                   int segments) {
  addCircle({cx, cy, 0.0f}, {1, 0, 0}, {0, 1, 0}, radius, widthPx, color,
            segments);
}

// ---------------------------------------------------------------------------
// Fills
// ---------------------------------------------------------------------------

void PhPrimitiveBatch::addTriangles(const PhVector3f *vertices,
                                    size_t vertexCount, const uint16_t *indices,
                                    size_t indexCount, const PhColor &color) {
  if (!vertices || !indices || vertexCount == 0 || indexCount == 0)
    return;
  const uint32_t base = static_cast<uint32_t>(_impl->fillVertices.size());
  for (size_t i = 0; i < vertexCount; ++i) {
    FillVertex v;
    v.position[0] = vertices[i].x();
    v.position[1] = vertices[i].y();
    v.position[2] = vertices[i].z();
    v.color[0] = color.r;
    v.color[1] = color.g;
    v.color[2] = color.b;
    v.color[3] = color.a;
    _impl->fillVertices.push_back(v);
  }
  for (size_t i = 0; i < indexCount; ++i)
    _impl->fillIndices.push_back(base + indices[i]);
}

void PhPrimitiveBatch::addBox(const PhVector3f &center,
                              const PhVector3f &halfExtents,
                              const PhColor &color) {
  const float x = halfExtents.x(), y = halfExtents.y(), z = halfExtents.z();
  const PhVector3f v[8] = {
      center + PhVector3f(-x, -y, -z), center + PhVector3f(x, -y, -z),
      center + PhVector3f(x, y, -z),   center + PhVector3f(-x, y, -z),
      center + PhVector3f(-x, -y, z),  center + PhVector3f(x, -y, z),
      center + PhVector3f(x, y, z),    center + PhVector3f(-x, y, z),
  };
  const uint16_t indices[36] = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6,
                                0, 4, 5, 0, 5, 1, 2, 6, 7, 2, 7, 3,
                                0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
  addTriangles(v, 8, indices, 36, color);
}

void PhPrimitiveBatch::addCone(const PhVector3f &base, const PhVector3f &dir,
                               float length, float radius, const PhColor &color,
                               int segments) {
  PhVector3f d = dir.normalized();
  PhVector3f u, v;
  perpBasis(d, u, v);

  std::vector<PhVector3f> verts;
  std::vector<uint16_t> indices;
  verts.reserve(segments + 2);
  for (int i = 0; i < segments; ++i) {
    float a = i * 2.0f * std::numbers::pi_v<float> / segments;
    verts.push_back(base + u * (std::cos(a) * radius) +
                    v * (std::sin(a) * radius));
  }
  const uint16_t tip = static_cast<uint16_t>(verts.size());
  verts.push_back(base + d * length);
  const uint16_t center = static_cast<uint16_t>(verts.size());
  verts.push_back(base);
  for (int i = 0; i < segments; ++i) {
    auto i0 = static_cast<uint16_t>(i);
    auto i1 = static_cast<uint16_t>((i + 1) % segments);
    indices.insert(indices.end(), {i0, tip, i1});
    indices.insert(indices.end(), {center, i1, i0});
  }
  addTriangles(verts.data(), verts.size(), indices.data(), indices.size(),
               color);
}

void PhPrimitiveBatch::addSphere(const PhVector3f &center, float radius,
                                 const PhColor &color, int segments) {
  const int rings = std::max(segments / 2, 2);
  std::vector<PhVector3f> verts;
  std::vector<uint16_t> indices;
  verts.reserve((rings + 1) * (segments + 1));
  for (int r = 0; r <= rings; ++r) {
    float phi = r * std::numbers::pi_v<float> / rings;
    float y = std::cos(phi), s = std::sin(phi);
    for (int i = 0; i <= segments; ++i) {
      float a = i * 2.0f * std::numbers::pi_v<float> / segments;
      verts.push_back(center +
                      PhVector3f(std::cos(a) * s, y, std::sin(a) * s) * radius);
    }
  }
  for (int r = 0; r < rings; ++r) {
    for (int i = 0; i < segments; ++i) {
      auto i0 = static_cast<uint16_t>(r * (segments + 1) + i);
      auto i1 = static_cast<uint16_t>(i0 + segments + 1);
      indices.insert(indices.end(), {i0, static_cast<uint16_t>(i0 + 1), i1,
                                     static_cast<uint16_t>(i0 + 1),
                                     static_cast<uint16_t>(i1 + 1), i1});
    }
  }
  addTriangles(verts.data(), verts.size(), indices.data(), indices.size(),
               color);
}

// ---------------------------------------------------------------------------
// GPU
// ---------------------------------------------------------------------------

bool PhPrimitiveBatch::ensurePipelines() {
  if (_impl->linePipeline && _impl->fillPipeline)
    return true;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  auto setBlendAndTarget = [&](PhGpuGraphicsPipelineDesc &desc) {
    desc.colorAttachmentFormats = {PhGpuTextureFormat::RGBA8};
    desc.sampleCount = _impl->sampleCount.value_or(gs->msaaSampleCount());
    desc.depthTestEnable = _impl->depthTest;
    desc.depthWriteEnable = false;
    desc.depthAttachmentFormat = _impl->depthFormat;
    desc.cullMode = PhGpuCullMode::None;
    desc.blendEnable = true;
    desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
    desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    desc.colorBlendOp = PhGpuBlendOp::Add;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    desc.alphaBlendOp = PhGpuBlendOp::Add;
  };

  {
    auto shader = device->newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/primitive_line.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(
            "exe://shader/primitive_line.frag.spv")) {
      PH_LOG_ERROR("PhPrimitiveBatch: failed to load line shaders");
      return false;
    }
    shader->setVertexUniformBufferCount(1);
    shader->setFragmentSamplerCount(0);
    shader->setFragmentUniformBufferCount(0);
    if (!shader->create() || !shader->isValid())
      return false;

    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shader.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleStrip;
    desc.vertexBindings = {
        {0, sizeof(LineInstance), PhGpuVertexInputRate::Instance}};
    desc.vertexAttributes = {
        {0, 0, PhGpuVertexFormat::Float3, offsetof(LineInstance, p0)},
        {1, 0, PhGpuVertexFormat::Float3, offsetof(LineInstance, p1)},
        {2, 0, PhGpuVertexFormat::Float, offsetof(LineInstance, width)},
        {3, 0, PhGpuVertexFormat::Float4, offsetof(LineInstance, color)},
        {4, 0, PhGpuVertexFormat::Float, offsetof(LineInstance, cap)},
    };
    setBlendAndTarget(desc);

    auto pipeline = device->newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create()) {
      PH_LOG_ERROR("PhPrimitiveBatch: line pipeline create failed");
      return false;
    }
    _impl->lineShader = std::move(shader);
    _impl->linePipeline = std::move(pipeline);
  }

  {
    auto shader = device->newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/primitive_fill.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(
            "exe://shader/primitive_fill.frag.spv")) {
      PH_LOG_ERROR("PhPrimitiveBatch: failed to load fill shaders");
      return false;
    }
    shader->setVertexUniformBufferCount(1);
    shader->setFragmentSamplerCount(0);
    shader->setFragmentUniformBufferCount(0);
    if (!shader->create() || !shader->isValid())
      return false;

    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shader.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleList;
    desc.vertexBindings = {
        {0, sizeof(FillVertex), PhGpuVertexInputRate::Vertex}};
    desc.vertexAttributes = {
        {0, 0, PhGpuVertexFormat::Float3, offsetof(FillVertex, position)},
        {1, 0, PhGpuVertexFormat::Float4, offsetof(FillVertex, color)},
    };
    setBlendAndTarget(desc);

    auto pipeline = device->newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create()) {
      PH_LOG_ERROR("PhPrimitiveBatch: fill pipeline create failed");
      return false;
    }
    _impl->fillShader = std::move(shader);
    _impl->fillPipeline = std::move(pipeline);
  }

  return true;
}

bool PhPrimitiveBatch::flush(PhGpuCommandBuffer &cb,
                             const PhMatrix4f &viewProjection,
                             float viewportWidth, float viewportHeight,
                             const PhGpuScissor *scissors,
                             size_t scissorCount) {
  if (isEmpty())
    return true;
  if (!ensurePipelines())
    return false;

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  const PhGpuViewport &target = cb.viewport();
  const bool isKnown = target.w > 0.0f && target.h > 0.0f &&
                       viewportWidth > 0.0f && viewportHeight > 0.0f;
  const float ratioX = isKnown ? target.w / viewportWidth : 1.0f;
  const float ratioY = isKnown ? target.h / viewportHeight : 1.0f;

  const bool hasFills = !_impl->fillIndices.empty();
  const bool hasLines = !_impl->lines.empty();

  if (hasFills) {
    if (!uploadStream(_impl->fillVertexBuffer, device, PhGpuBufferType::Vertex,
                      _impl->fillVertices.data(),
                      static_cast<uint32_t>(_impl->fillVertices.size() *
                                            sizeof(FillVertex))) ||
        !uploadStream(_impl->fillIndexBuffer, device, PhGpuBufferType::Index,
                      _impl->fillIndices.data(),
                      static_cast<uint32_t>(_impl->fillIndices.size() *
                                            sizeof(uint32_t))))
      return false;
  }
  if (hasLines) {
    if (!uploadStream(
            _impl->lineBuffer, device, PhGpuBufferType::Vertex,
            _impl->lines.data(),
            static_cast<uint32_t>(_impl->lines.size() * sizeof(LineInstance))))
      return false;
  }

  auto drawAll = [&]() {
    if (hasFills) {
      FillFrameUniform uniform{};
      std::memcpy(uniform.viewProjection, viewProjection.data(),
                  sizeof(float) * 16);

      cb.bindGraphicsPipeline(*_impl->fillPipeline);
      cb.pushVertexUniformData(
          0, PhByteArray(reinterpret_cast<const uint8_t *>(&uniform),
                         sizeof(uniform)));
      cb.bindVertexBuffer(0, *_impl->fillVertexBuffer);
      cb.bindIndexBuffer(*_impl->fillIndexBuffer, 0, false);
      cb.drawIndexed(static_cast<uint32_t>(_impl->fillIndices.size()));
    }
    if (hasLines) {
      LineFrameUniform uniform{};
      std::memcpy(uniform.viewProjection, viewProjection.data(),
                  sizeof(float) * 16);
      uniform.viewportSize[0] = viewportWidth * ratioX;
      uniform.viewportSize[1] = viewportHeight * ratioY;
      uniform.pixelRatio = ratioY;

      cb.bindGraphicsPipeline(*_impl->linePipeline);
      cb.pushVertexUniformData(
          0, PhByteArray(reinterpret_cast<const uint8_t *>(&uniform),
                         sizeof(uniform)));
      cb.bindVertexBuffer(0, *_impl->lineBuffer);
      cb.draw(4, static_cast<uint32_t>(_impl->lines.size()));
    }
  };

  // By its edges, so that neighbours still meet.
  const auto scaled = [&](const PhGpuScissor &area) {
    const auto at = [](int32_t edge, float ratio) {
      return static_cast<int32_t>(
          std::lround(static_cast<float>(edge) * ratio));
    };
    const int32_t x = at(area.x, ratioX), y = at(area.y, ratioY);
    return PhGpuScissor{x, y, at(area.x + area.w, ratioX) - x,
                        at(area.y + area.h, ratioY) - y};
  };

  if (!scissors || scissorCount == 0) {
    drawAll();
  } else {
    for (size_t i = 0; i < scissorCount; ++i) {
      if (scissors[i].w <= 0 || scissors[i].h <= 0)
        continue;
      cb.setScissor(scaled(scissors[i]));
      drawAll();
    }
    cb.setScissor(scaled({0, 0, static_cast<int32_t>(viewportWidth),
                          static_cast<int32_t>(viewportHeight)}));
  }

  return true;
}

void PhPrimitiveBatch::invalidate() {
  _impl->linePipeline.reset();
  _impl->fillPipeline.reset();
  _impl->lineShader.reset();
  _impl->fillShader.reset();
  _impl->lineBuffer.reset();
  _impl->fillVertexBuffer.reset();
  _impl->fillIndexBuffer.reset();
}
