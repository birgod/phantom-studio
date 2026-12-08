#include "render/PhSkyboxRenderer.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhPostProcessChain.hpp"

#include <cstring>

// Fragment uniform block — must match skybox.frag.hlsl SkyboxBlock.
struct SkyboxBlock {
  float inverseViewProjection[16];
  float cameraPos[4];
  float tint[4];
  float params[4]; // x=intensity, y=layout, z=rotation (radians),
                   // w=1 when the source holds linear light
};
static_assert(sizeof(SkyboxBlock) == 112, "SkyboxBlock must be 112 bytes");

struct PhSkyboxRenderer::Impl {
  std::unique_ptr<PhGpuShader> shader;
  // One per sample count of the pass drawn in, indexed by PhGpuSampleCount.
  std::shared_ptr<PhGpuPipeline> pipelines[4];

  PhGpuPipeline *ensurePipeline(PhGpuSampleCount sampleCount);
};

PhGpuPipeline *
PhSkyboxRenderer::Impl::ensurePipeline(PhGpuSampleCount sampleCount) {
  auto &pipeline = pipelines[static_cast<size_t>(sampleCount)];
  if (pipeline && pipeline->isValid())
    return pipeline.get();

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return nullptr;
  auto *device = gs->getDevice();

  if (!shader || !shader->isValid()) {
    auto gpuShader = device->newShader();
    if (!gpuShader->loadVertexBytecodeFromFile(
            "exe://shader/fullscreen.vert.spv") ||
        !gpuShader->loadFragmentBytecodeFromFile(
            "exe://shader/skybox.frag.spv")) {
      PH_LOG_ERROR("PhSkyboxRenderer: failed to load shaders");
      return nullptr;
    }
    gpuShader->setVertexUniformBufferCount(0);
    gpuShader->setFragmentSamplerCount(1);
    gpuShader->setFragmentUniformBufferCount(1);
    if (!gpuShader->create() || !gpuShader->isValid())
      return nullptr;
    shader = std::move(gpuShader);
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats = {PhPostProcessChain::HdrFormat};
  desc.sampleCount = sampleCount;
  // Covers the frame and never occludes anything: the geometry that follows
  // draws over it, so there is nothing to test or write.
  desc.depthTestEnable = false;
  desc.depthWriteEnable = false;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

  auto created = device->newPipeline();
  created->setDescriptor(desc);
  if (!created->create()) {
    PH_LOG_ERROR("PhSkyboxRenderer: pipeline create failed");
    return nullptr;
  }

  pipeline = std::move(created);
  return pipeline.get();
}

PhSkyboxRenderer::PhSkyboxRenderer() : _impl(std::make_unique<Impl>()) {}
PhSkyboxRenderer::~PhSkyboxRenderer() = default;

bool PhSkyboxRenderer::render(PhGpuCommandBuffer &cb,
                              const PhEnvironmentRenderData &environment,
                              const PhMatrix4f &viewProjection,
                              const PhVector3f &cameraPosition,
                              PhGpuSampleCount sampleCount) {
  if (!environment.source || !environment.sourceSampler)
    return false;
  PhGpuPipeline *pipeline = _impl->ensurePipeline(sampleCount);
  if (!pipeline)
    return false;

  cb.bindGraphicsPipeline(*pipeline);
  cb.bindFragmentSampler(0, *environment.source, *environment.sourceSampler);

  SkyboxBlock block{};
  const PhMatrix4f inverse = viewProjection.inverse();
  std::memcpy(block.inverseViewProjection, inverse.data(),
              sizeof(block.inverseViewProjection));
  block.cameraPos[0] = cameraPosition.x();
  block.cameraPos[1] = cameraPosition.y();
  block.cameraPos[2] = cameraPosition.z();
  block.tint[0] = environment.tint.r;
  block.tint[1] = environment.tint.g;
  block.tint[2] = environment.tint.b;
  block.tint[3] = 1.0f;
  block.params[0] = environment.intensity;
  block.params[1] =
      static_cast<float>(static_cast<int32_t>(environment.layout));
  block.params[2] = environment.rotation;
  block.params[3] =
      phHoldsLinearLight(environment.source->format()) ? 1.0f : 0.0f;

  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
  cb.draw(3);
  return true;
}

void PhSkyboxRenderer::invalidate() {
  for (auto &pipeline : _impl->pipelines)
    pipeline.reset();
  _impl->shader.reset();
}
