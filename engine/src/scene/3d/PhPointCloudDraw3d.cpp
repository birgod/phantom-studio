#include "PhPointCloudDraw3d.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhPointCloudResource.hpp"
#include "PhPostProcessChain.hpp"
#include <cstddef>
#include <cstring>

namespace {

struct PointCloudUniform {
  float mvp[16];
  float constantColor[4];
  float heightRange[4];
  float pointSize = 1.0f;
  int32_t colorMode = 0;
  float minIntensity = 0.0f;
  float maxIntensity = 1.0f;
};
static_assert(sizeof(PointCloudUniform) == 112);

} // namespace

struct PhPointCloudDraw3d::Impl {
  std::unique_ptr<PhGpuShader> gpuShader;
  // One per sample count of the pass drawn in, indexed by PhGpuSampleCount.
  std::shared_ptr<PhGpuPipeline> pipelines[4];

  PhGpuPipeline *ensurePipeline(PhGpuSampleCount sampleCount) {
    auto &slot = pipelines[static_cast<size_t>(sampleCount)];
    if (slot)
      return slot.get();

    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    if (!gs || !gs->getDevice())
      return nullptr;
    auto *device = gs->getDevice();

    if (!gpuShader) {
      auto shader = device->newShader();
      if (!shader->loadVertexBytecodeFromFile(
              "exe://shader/point_cloud.vert.spv") ||
          !shader->loadFragmentBytecodeFromFile(
              "exe://shader/point_cloud.frag.spv"))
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
    desc.topology = PhGpuPrimitiveTopology::PointList;
    desc.vertexBindings.push_back(
        {0, sizeof(GpuPoint), PhGpuVertexInputRate::Vertex});
    desc.vertexAttributes.push_back(
        {0, 0, PhGpuVertexFormat::Float3,
         static_cast<uint32_t>(offsetof(GpuPoint, position))});
    desc.vertexAttributes.push_back(
        {1, 0, PhGpuVertexFormat::Float4,
         static_cast<uint32_t>(offsetof(GpuPoint, color))});
    desc.vertexAttributes.push_back(
        {2, 0, PhGpuVertexFormat::Float,
         static_cast<uint32_t>(offsetof(GpuPoint, intensity))});

    desc.colorAttachmentFormats.push_back(PhPostProcessChain::HdrFormat);
    desc.sampleCount = sampleCount;
    desc.depthTestEnable = true;
    desc.depthWriteEnable = true;
    desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
    desc.blendEnable = true;
    desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
    desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;

    auto pipeline = device->newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create())
      return nullptr;
    slot = std::move(pipeline);
    return slot.get();
  }
};

PhPointCloudDraw3d::PhPointCloudDraw3d() : _impl(std::make_unique<Impl>()) {}

PhPointCloudDraw3d::~PhPointCloudDraw3d() = default;

void PhPointCloudDraw3d::draw(const PhRender3dContext &context,
                              PhPointCloudResource &cloud,
                              const PhMatrix4f &model, const Style &style) {
  if (cloud.getPointCount() == 0)
    return;
  PhGpuPipeline *pipeline = _impl->ensurePipeline(context.sampleCount);
  if (!pipeline)
    return;
  auto *pointBuffer = cloud.getPointBuffer();
  if (!pointBuffer)
    return;

  const PhMatrix4f mvp = context.viewProjection * model;

  PointCloudUniform uniform{};
  std::memcpy(uniform.mvp, mvp.data(), sizeof(uniform.mvp));
  uniform.constantColor[0] = style.constantColor.r;
  uniform.constantColor[1] = style.constantColor.g;
  uniform.constantColor[2] = style.constantColor.b;
  uniform.constantColor[3] = style.constantColor.a;
  const PhAABB &bounds = cloud.getLocalBounds();
  uniform.heightRange[0] = bounds.isValid() ? bounds.min.y() : 0.0f;
  uniform.heightRange[1] = bounds.isValid() ? bounds.max.y() : 1.0f;
  uniform.pointSize = style.pointSize;
  uniform.colorMode = static_cast<int32_t>(style.colorMode);
  uniform.minIntensity = style.minIntensity;
  uniform.maxIntensity = style.maxIntensity;

  auto &cb = context.commandBuffer;
  cb.bindGraphicsPipeline(*pipeline);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&uniform),
                     sizeof(uniform)));
  cb.bindVertexBuffer(0, *pointBuffer, 0);
  cb.draw(cloud.getPointCount());
}

void PhPointCloudDraw3d::release() {
  for (auto &pipeline : _impl->pipelines)
    pipeline.reset();
  _impl->gpuShader.reset();
}
