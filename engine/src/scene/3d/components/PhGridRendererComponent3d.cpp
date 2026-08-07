#include "PhGridRendererComponent3d.hpp"
#include "PhByteArray.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuServer.hpp"
#include "PhGpuShader.hpp"
#include "PhReflection.hpp"
#include <cstring>

struct VertGridUniform {
  float invVP[16];
};
static_assert(sizeof(VertGridUniform) == 64);

struct FragGridUniform {
  float vp[16];       // offset  0, 64 bytes
  float cameraPos[4]; // offset 64, 16 bytes
  float nearFade;     // offset 80,  4 bytes
  float farFade;      // offset 84,  4 bytes
  float planeMode;    // offset 88,  4 bytes
  float axisAligned;  // offset 92,  4 bytes
};
static_assert(sizeof(FragGridUniform) == 96);

struct PhGridRendererComponent3d::Impl {
  std::unique_ptr<PhGpuShader> gpuShader;
  std::shared_ptr<PhGpuPipeline> pipeline;
  float nearFade = 20.0f;
  float farFade = 200.0f;
  int plane = 0; // 0 = XZ, 1 = XY, 2 = YZ
  bool axisAligned = false;
};

PhGridRendererComponent3d::PhGridRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhGridRendererComponent3d::~PhGridRendererComponent3d() = default;

void PhGridRendererComponent3d::setNearFade(float d) {
  if (_impl->nearFade == d) {
    return;
  }
  _impl->nearFade = d;
  notifyPropertyChanged("nearFade");
}
float PhGridRendererComponent3d::getNearFade() const { return _impl->nearFade; }
void PhGridRendererComponent3d::setFarFade(float d) {
  if (_impl->farFade == d) {
    return;
  }
  _impl->farFade = d;
  notifyPropertyChanged("farFade");
}
float PhGridRendererComponent3d::getFarFade() const { return _impl->farFade; }
void PhGridRendererComponent3d::setPlane(int mode) {
  if (_impl->plane == mode)
    return;
  _impl->plane = mode;
  notifyPropertyChanged("plane");
}
int PhGridRendererComponent3d::getPlane() const { return _impl->plane; }
void PhGridRendererComponent3d::setAxisAligned(bool aligned) {
  if (_impl->axisAligned == aligned)
    return;
  _impl->axisAligned = aligned;
  notifyPropertyChanged("axisAligned");
}
bool PhGridRendererComponent3d::getAxisAligned() const {
  return _impl->axisAligned;
}

bool PhGridRendererComponent3d::ensurePipeline() {
  if (_impl->pipeline)
    return true;

  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  const std::string vertPath = "exe://shader/grid.vert.spv";
  const std::string fragPath = "exe://shader/grid.frag.spv";

  auto gpuShader = device->newShader();
  if (!gpuShader->loadVertexBytecodeFromFile(vertPath) ||
      !gpuShader->loadFragmentBytecodeFromFile(fragPath)) {
    return false;
  }
  gpuShader->setVertexUniformBufferCount(1); // set=1 binding=0: VertGridBlock
  gpuShader->setFragmentSamplerCount(0);
  gpuShader->setFragmentUniformBufferCount(1); // set=3 binding=0: FragGridBlock
  if (!gpuShader->create() || !gpuShader->isValid()) {
    return false;
  }

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = gpuShader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  // No vertex bindings: positions are generated from gl_VertexIndex

  desc.colorAttachmentFormats.push_back(PhGpuTextureFormat::RGBA8);
  // The 3D targets are single-sampled; the post-process chain's FXAA does
  // the anti-aliasing.
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = false; // transparent — don't occlude scene objects
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

  desc.blendEnable = true;
  desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.colorBlendOp = PhGpuBlendOp::Add;
  desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.alphaBlendOp = PhGpuBlendOp::Add;

  auto pipeline = device->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    return false;
  }

  _impl->gpuShader = std::move(gpuShader);
  _impl->pipeline = std::move(pipeline);
  return true;
}

void PhGridRendererComponent3d::render3d(const PhRender3dContext &context) {
  if (!ensurePipeline())
    return;

  PhGpuCommandBuffer &cb = context.commandBuffer;
  const PhMatrix4f &viewProjection = context.viewProjection;
  const PhVector3f &cameraPosition = context.cameraPosition;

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
  frag.nearFade = _impl->nearFade;
  frag.farFade = _impl->farFade;
  frag.planeMode = static_cast<float>(_impl->plane);
  frag.axisAligned = _impl->axisAligned ? 1.0f : 0.0f;
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag)));

  // 6 vertices, 2 triangles — full-screen quad via gl_VertexIndex in shader
  cb.draw(6);
}

void PhGridRendererComponent3d::onStart() {}

void PhGridRendererComponent3d::onStop() {
  _impl->pipeline.reset();
  _impl->gpuShader.reset();
}

PH_REGISTRATION {
  PhType<PhGridRendererComponent3d>("GridRendererComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .property(
          "nearFade",
          [](const PhGridRendererComponent3d &g) { return g.getNearFade(); },
          [](PhGridRendererComponent3d &g, float v) { g.setNearFade(v); })
      .property(
          "farFade",
          [](const PhGridRendererComponent3d &g) { return g.getFarFade(); },
          [](PhGridRendererComponent3d &g, float v) { g.setFarFade(v); })
      .property(
          "plane",
          [](const PhGridRendererComponent3d &g) { return g.getPlane(); },
          [](PhGridRendererComponent3d &g, int v) { g.setPlane(v); })
      .property(
          "axisAligned",
          [](const PhGridRendererComponent3d &g) { return g.getAxisAligned(); },
          [](PhGridRendererComponent3d &g, bool v) { g.setAxisAligned(v); });
}
