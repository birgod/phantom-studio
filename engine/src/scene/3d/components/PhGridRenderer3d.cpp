#include "PhGridRenderer3d.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuShader.hpp"
#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <cstring>
#include <iostream>

struct VertGridUniform {
  float invVP[16];
};
static_assert(sizeof(VertGridUniform) == 64);

struct FragGridUniform {
  float vp[16];        // offset  0, 64 bytes
  float cameraPos[4];  // offset 64, 16 bytes
  float nearFade;      // offset 80,  4 bytes
  float farFade;       // offset 84,  4 bytes
  float pad[2];        // offset 88,  8 bytes
};
static_assert(sizeof(FragGridUniform) == 96);

struct PhGridRenderer3d::Impl {
  std::unique_ptr<PhGpuShader>   gpuShader;
  std::shared_ptr<PhGpuPipeline> pipeline;
  float nearFade = 20.0f;
  float farFade  = 200.0f;
};

PhGridRenderer3d::PhGridRenderer3d() : _impl(std::make_unique<Impl>()) {}
PhGridRenderer3d::~PhGridRenderer3d() = default;

void  PhGridRenderer3d::setNearFade(float d) { _impl->nearFade = d; }
float PhGridRenderer3d::getNearFade() const   { return _impl->nearFade; }
void  PhGridRenderer3d::setFarFade(float d)  { _impl->farFade = d; }
float PhGridRenderer3d::getFarFade() const    { return _impl->farFade; }

bool PhGridRenderer3d::ensurePipeline() {
  if (_impl->pipeline) return true;

  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  if (!gs || !gs->getDevice()) return false;
  auto *device = gs->getDevice();

  const char *basePath = SDL_GetBasePath();
  std::string base     = basePath ? basePath : "./";
  std::string vertPath = base + "shader/grid.vert.spv";
  std::string fragPath = base + "shader/grid.frag.spv";

  auto gpuShader = device->newShader();
  if (!gpuShader->loadVertexSpirvFromFile(vertPath) ||
      !gpuShader->loadFragmentSpirvFromFile(fragPath)) {
    std::cerr << "PhGridRenderer3d: failed to load grid SPIR-V from "
              << vertPath << "\n";
    return false;
  }
  gpuShader->setVertexUniformBufferCount(1);   // set=1 binding=0: VertGridBlock
  gpuShader->setFragmentSamplerCount(0);
  gpuShader->setFragmentUniformBufferCount(1); // set=3 binding=0: FragGridBlock
  if (!gpuShader->create() || !gpuShader->isValid()) {
    std::cerr << "PhGridRenderer3d: shader creation failed\n";
    return false;
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader   = gpuShader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  // No vertex bindings: positions are generated from gl_VertexIndex

  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
  desc.depthTestEnable       = true;
  desc.depthWriteEnable      = false; // transparent — don't occlude scene objects
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

  desc.blendEnable         = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.colorBlendOp        = PhGpuBlendOp::Add;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.alphaBlendOp        = PhGpuBlendOp::Add;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    std::cerr << "PhGridRenderer3d: pipeline creation failed\n";
    return false;
  }

  _impl->gpuShader = std::move(gpuShader);
  _impl->pipeline  = std::move(pipeline);
  return true;
}

void PhGridRenderer3d::render(PhGpuCommandBuffer &cb,
                               const PhMatrix4f   &viewProjection,
                               const PhVector3f   &cameraPosition) {
  if (!ensurePipeline()) return;

  cb.bindGraphicsPipeline(*_impl->pipeline);

  PhMatrix4f invVP = viewProjection.inverse();

  VertGridUniform vert{};
  std::memcpy(vert.invVP, invVP.data(), sizeof(float) * 16);
  cb.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&vert), sizeof(vert)));

  FragGridUniform frag{};
  std::memcpy(frag.vp, viewProjection.data(), sizeof(float) * 16);
  frag.cameraPos[0] = cameraPosition.x();
  frag.cameraPos[1] = cameraPosition.y();
  frag.cameraPos[2] = cameraPosition.z();
  frag.cameraPos[3] = 0.0f;
  frag.nearFade     = _impl->nearFade;
  frag.farFade      = _impl->farFade;
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag)));

  // 6 vertices, 2 triangles — full-screen quad via gl_VertexIndex in shader
  cb.draw(6);
}

void PhGridRenderer3d::onStart() {}

void PhGridRenderer3d::onStop() {
  _impl->pipeline.reset();
  _impl->gpuShader.reset();
}

PH_REGISTRATION {
  PhType<PhGridRenderer3d>("PhGridRenderer3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .property("nearFade",
                [](const PhGridRenderer3d &g) { return g.getNearFade(); },
                [](PhGridRenderer3d &g, float v) { g.setNearFade(v); })
      .property("farFade",
                [](const PhGridRenderer3d &g) { return g.getFarFade(); },
                [](PhGridRenderer3d &g, float v) { g.setFarFade(v); });
}
