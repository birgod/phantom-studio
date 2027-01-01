#include "scene/3d/PhPointCloudDraw3d.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhHash.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhGpuPoints.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhPostProcessChain.hpp"
#include "resource/3d/PhPointCloudResource.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <optional>

namespace {

struct PointCloudUniform {
  float mvp[16];
  float constantColor[4];
  float heightRange[4];
  float pointSize = 1.0f;
  int32_t colorMode = 0;
  float minIntensity = 0.0f;
  float maxIntensity = 1.0f;
  float shape[4];
};
static_assert(sizeof(PointCloudUniform) == 128);

} // namespace

struct PhPointCloudDraw3d::Impl {
  // One per layout of the points (PhPointLayout), as all below: of the colours,
  // of the depth alone.
  std::unique_ptr<PhGpuShader> gpuShaders[2][2];
  // How one point is drawn: a vertex of a point list, the four of a square's
  // strip, or the 36 of a cube's triangles.
  enum Form { Points, Squares, Cubes };

  // One per sample count of the pass drawn in (indexed by PhGpuSampleCount)
  // and form; the last ones into a depth map.
  static constexpr size_t kDepth = 4;
  std::shared_ptr<PhGpuPipeline> pipelines[2][kDepth + 1][3];

  // Of no sample count, into a depth map.
  PhGpuPipeline *ensurePipeline(PhPointLayout layout,
                                std::optional<PhGpuSampleCount> sampleCount,
                                Form form) {
    const bool full = layout == PhPointLayout::Full;
    auto &gpuShader = gpuShaders[full][!sampleCount];
    auto &slot = pipelines[full][sampleCount ? static_cast<size_t>(*sampleCount)
                                             : kDepth][form];
    if (slot)
      return slot.get();

    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gs || !gs->device())
      return nullptr;
    auto *device = gs->device();

    if (!gpuShader) {
      auto shader = device->newShader();
      if (!shader->loadVertexBytecodeFromFile(
              full ? "exe://shader/point_cloud_full.vert.spv"
                   : "exe://shader/point_cloud.vert.spv") ||
          !shader->loadFragmentBytecodeFromFile(
              sampleCount ? "exe://shader/point_cloud.frag.spv"
                          : "exe://shader/point_cloud_depth.frag.spv"))
        return nullptr;
      shader->setVertexUniformBufferCount(1);
      shader->setFragmentUniformBufferCount(0);
      shader->setFragmentSamplerCount(0);
      if (!shader->create() || !shader->isValid())
        return nullptr;
      gpuShader = std::move(shader);
    }

    using GpuPoint = PhPointCloudResource::GpuPoint;
    PhGpuGraphicsPipelineDesc desc;
    desc.shader = gpuShader.get();
    // A point per instance whatever its form (see point_cloud.vert.hlsl).
    desc.topology = form == Cubes     ? PhGpuPrimitiveTopology::TriangleList
                    : form == Squares ? PhGpuPrimitiveTopology::TriangleStrip
                                      : PhGpuPrimitiveTopology::PointList;
    desc.vertexBindings.push_back(
        {0,
         full ? static_cast<uint32_t>(sizeof(PhGpuPoint))
              : static_cast<uint32_t>(sizeof(GpuPoint)),
         PhGpuVertexInputRate::Instance});
    const auto attribute = [&](PhGpuVertexFormat format, size_t offset) {
      desc.vertexAttributes.push_back(
          {static_cast<uint32_t>(desc.vertexAttributes.size()), 0, format,
           static_cast<uint32_t>(offset)});
    };
    if (full) {
      attribute(PhGpuVertexFormat::Float3, offsetof(PhGpuPoint, position));
      attribute(PhGpuVertexFormat::Float4, offsetof(PhGpuPoint, color));
      attribute(PhGpuVertexFormat::Float, offsetof(PhGpuPoint, intensity));
      attribute(PhGpuVertexFormat::Float, offsetof(PhGpuPoint, size));
      attribute(PhGpuVertexFormat::Float4, offsetof(PhGpuPoint, rotation));
    } else {
      attribute(PhGpuVertexFormat::Float3, offsetof(GpuPoint, position));
      attribute(PhGpuVertexFormat::UByte4Norm, offsetof(GpuPoint, color));
      attribute(PhGpuVertexFormat::Float, offsetof(GpuPoint, intensity));
    }

    desc.sampleCount = sampleCount.value_or(PhGpuSampleCount::Count1);
    desc.depthTestEnable = true;
    desc.depthWriteEnable = true;
    desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
    if (sampleCount) {
      desc.colorAttachmentFormats.push_back(PhPostProcessChain::HdrFormat);
      desc.blendEnable = true;
      desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
      desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
      desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
      desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    } else {
      phLeaveMark(desc);
    }

    auto pipeline = device->newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create())
      return nullptr;
    slot = std::move(pipeline);
    return slot.get();
  }

  // Into the pass that is open, `width` by `height`. False when there is
  // nothing to draw.
  bool draw(PhGpuCommandBuffer &commands, PhPointCloudResource &cloud,
            const PhMatrix4f &mvp, float width, float height,
            const Style &style, std::optional<PhGpuSampleCount> sampleCount);
};

PhPointCloudDraw3d::PhPointCloudDraw3d() : _impl(std::make_unique<Impl>()) {}

PhPointCloudDraw3d::~PhPointCloudDraw3d() = default;

bool PhPointCloudDraw3d::Impl::draw(
    PhGpuCommandBuffer &commands, PhPointCloudResource &cloud,
    const PhMatrix4f &mvp, float width, float height, const Style &style,
    std::optional<PhGpuSampleCount> sampleCount) {
  // All of one cloud, held to the end of the draw: one replaced meanwhile (a
  // sensor's next frame) cannot take the buffer away or change its count.
  const PhPointCloudResource::Draw taken = cloud.takeDraw();
  if (taken.count == 0)
    return false;
  // Squares need the viewport to size them in pixels; without one, or at a
  // pixel, a point is a point. A size in metres is pixels only per point.
  const bool cubes = style.shape == PhPointShape::Cube;
  const bool metres = style.sizeUnit == PhPointSizeUnit::Metres;
  // Points in full have a size each, times the style's.
  const bool sized = taken.layout == PhPointLayout::Full;
  const bool squares = !cubes && (metres || sized || style.pointSize > 1.0f) &&
                       width > 0.0f && height > 0.0f;
  const Form form = cubes ? Cubes : squares ? Squares : Points;
  PhGpuPipeline *pipeline = ensurePipeline(taken.layout, sampleCount, form);
  if (!pipeline)
    return false;

  PointCloudUniform uniform{};
  std::memcpy(uniform.mvp, mvp.data(), sizeof(uniform.mvp));
  uniform.constantColor[0] = style.constantColor.r;
  uniform.constantColor[1] = style.constantColor.g;
  uniform.constantColor[2] = style.constantColor.b;
  uniform.constantColor[3] = style.constantColor.a;
  const PhAABB &bounds = taken.bounds;
  uniform.heightRange[0] = bounds.isValid() ? bounds.min.y() : 0.0f;
  uniform.heightRange[1] = bounds.isValid() ? bounds.max.y() : 1.0f;
  if (squares) {
    uniform.heightRange[2] = 2.0f / width;
    uniform.heightRange[3] = 2.0f / height;
  }
  uniform.pointSize = squares || cubes ? style.pointSize : 1.0f;
  uniform.shape[0] = cubes                                ? 2.0f
                     : style.shape == PhPointShape::Round ? 1.0f
                                                          : 0.0f;
  uniform.shape[1] = metres ? 1.0f : 0.0f;
  // A metre across the screen at w = 1 is the length of the clip-space x row:
  // the model's scale and the projection's together.
  uniform.shape[2] = mvp.row(0).head<3>().norm();
  uniform.colorMode = static_cast<int32_t>(style.colorMode);
  uniform.minIntensity = style.minIntensity;
  uniform.maxIntensity = style.maxIntensity;

  commands.bindGraphicsPipeline(*pipeline);
  commands.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&uniform),
                     sizeof(uniform)));
  commands.bindVertexBuffer(0, *taken.buffer, 0);
  commands.draw(cubes ? 36 : squares ? 4 : 1, taken.count);
  return true;
}

void PhPointCloudDraw3d::draw(const PhRender3dContext &context,
                              PhPointCloudResource &cloud,
                              const PhMatrix4f &model, const Style &style) {
  Style drawn = style;
  if (style.sizeUnit == PhPointSizeUnit::Pixels &&
      style.shape != PhPointShape::Cube)
    drawn.pointSize *= context.pixelRatio;
  if (!_impl->draw(context.commandBuffer, cloud, context.viewProjection * model,
                   context.viewportWidth, context.viewportHeight, drawn,
                   context.sampleCount))
    return;
  if (context.requests && style.eyeDome > 0.0f) {
    auto &requests = *context.requests;
    requests.eyeDome = std::max(requests.eyeDome, style.eyeDome);
    requests.eyeDomeRadius = std::max(requests.eyeDomeRadius,
                                      style.eyeDomeRadius * context.pixelRatio);
  }
}

void PhPointCloudDraw3d::drawDepth(const PhDepthRender3dContext &context,
                                   PhPointCloudResource &cloud,
                                   const PhMatrix4f &model,
                                   const Style &style) {
  _impl->draw(context.commandBuffer, cloud, context.viewProjection * model,
              context.width, context.height, style, std::nullopt);
}

uint64_t PhPointCloudDraw3d::depthSignature(const PhPointCloudResource &cloud,
                                            const PhMatrix4f &model,
                                            const Style &style) {
  // Taken first: the points that replaced others count as another version once
  // they are on the GPU.
  if (cloud.takeDraw().count == 0)
    return 0;
  uint64_t signature = 0;
  PhHash::combine(signature, reinterpret_cast<uintptr_t>(&cloud));
  PhHash::combine(signature, cloud.version());
  PhHash::combineFloats(signature, model.data(), 16);
  PhHash::combine(signature, static_cast<uint64_t>(style.shape));
  PhHash::combine(signature, static_cast<uint64_t>(style.sizeUnit));
  PhHash::combine(signature, static_cast<uint64_t>(style.colorMode));
  const float values[2] = {style.pointSize, style.constantColor.a};
  PhHash::combineFloats(signature, values, 2);
  return signature;
}

PhAABB PhPointCloudDraw3d::worldBounds(const PhPointCloudResource &cloud,
                                       const PhMatrix4f &model,
                                       const Style &style) {
  const PhPointCloudResource::Draw taken = cloud.takeDraw();
  PhAABB box = taken.bounds;
  if (taken.count == 0 || !box.isValid())
    return {};
  // A size in pixels is none in the world.
  if (style.shape == PhPointShape::Cube ||
      style.sizeUnit == PhPointSizeUnit::Metres) {
    const float beyond = style.pointSize * taken.largest;
    const PhVector3f margin(beyond, beyond, beyond);
    box.min = PhVector3f(box.min - margin);
    box.max = PhVector3f(box.max + margin);
  }
  return box.transformed(model);
}

void PhPointCloudDraw3d::release() {
  for (auto &perLayout : _impl->pipelines)
    for (auto &perSampleCount : perLayout)
      for (auto &pipeline : perSampleCount)
        pipeline.reset();
  for (auto &perLayout : _impl->gpuShaders)
    for (auto &shader : perLayout)
      shader.reset();
}

PH_REGISTRATION {
  PhEnum<PhPointShape>("PointShape")
      .module("Scene3d")
      .value("Square", PhPointShape::Square)
      .value("Round", PhPointShape::Round)
      .value("Cube", PhPointShape::Cube);
  PhEnum<PhPointSizeUnit>("PointSizeUnit")
      .module("Scene3d")
      .value("Pixels", PhPointSizeUnit::Pixels)
      .value("Metres", PhPointSizeUnit::Metres);
}
