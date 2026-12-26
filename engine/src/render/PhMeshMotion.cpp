#include "render/PhMeshMotion.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"

#include <cstring>
#include <memory>

#include <Eigen/Dense>

namespace {

// Must match mesh_motion.vert.hlsl's MotionBlock.
struct Block {
  float now[16];
  float before[16];
  float metres[4];
};

// For the whole process. Dropped at device teardown, which it outlives.
struct Cache {
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuPipeline> pipeline;
  PhGpuServer *teardownServer = nullptr;
};

Cache &cache() {
  static Cache all;
  return all;
}

PhGpuPipeline *pipeline() {
  Cache &made = cache();
  if (made.pipeline && made.pipeline->isValid())
    return made.pipeline.get();
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  if (made.teardownServer != server) {
    made.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      cache().pipeline.reset();
      cache().shader.reset();
      cache().teardownServer = nullptr;
    });
  }

  auto shader = server->device()->newShader();
  if (!shader->loadVertexBytecodeFromFile(
          "exe://shader/mesh_motion.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(
          "exe://shader/mesh_motion.frag.spv"))
    return nullptr;
  shader->setVertexUniformBufferCount(1);
  shader->setFragmentUniformBufferCount(0);
  if (!shader->create() || !shader->isValid())
    return nullptr;

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  desc.colorAttachmentFormats.push_back(PhMotionFormat);
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = true;
  desc.depthCompareOp = PhGpuCompareOp::Less;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  PhGpuVertexBinding vertices;
  vertices.binding = 0;
  vertices.stride = sizeof(PhMesh3d::Vertex);
  vertices.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vertices);
  PhGpuVertexAttribute position;
  position.location = 0;
  position.binding = 0;
  position.format = PhGpuVertexFormat::Float3;
  position.offset = offsetof(PhMesh3d::Vertex, position);
  desc.vertexAttributes.push_back(position);
  auto pipeline = server->device()->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return nullptr;
  made.shader = std::move(shader);
  made.pipeline = std::move(pipeline);
  return made.pipeline.get();
}

} // namespace

bool PhMotionTrack::step(double time, double before, const PhMatrix4f &now) {
  if (!_isKnown || time < _time) {
    _isKnown = true;
    _hasPrevious = false;
  } else if (time > _time) {
    _previous = _now;
    _previousTime = _time;
    _hasPrevious = true;
  }
  _time = time;
  _now = now;
  // Not drawn at that moment: where it was then nobody knows.
  return _hasPrevious && _previousTime == before &&
         _previous.toEigen() != _now.toEigen();
}

void phDrawMeshMotion(PhGpuCommandBuffer &commands,
                      const PhMesh3dResource::View &mesh,
                      const PhMotionView &view, const PhMatrix4f &model,
                      const PhMatrix4f &previousModel) {
  if (!mesh || mesh.mesh().topology() != PhMesh3d::Topology::Triangles)
    return;
  auto *vertices = mesh.vertexBuffer();
  auto *indices = mesh.indexBuffer();
  PhGpuPipeline *drawing = vertices && indices ? pipeline() : nullptr;
  if (!drawing)
    return;

  Block block;
  const PhMatrix4f now = view.viewProjection * model;
  const PhMatrix4f before = view.previous * previousModel;
  std::memcpy(block.now, now.data(), sizeof(block.now));
  std::memcpy(block.before, before.data(), sizeof(block.before));
  const Eigen::Vector3f ahead = view.ahead.toEigen();
  Eigen::RowVector4f metres;
  metres << ahead.transpose(), -ahead.dot(view.eye.toEigen());
  metres = metres * model.toEigen();
  for (int i = 0; i < 4; ++i)
    block.metres[i] = metres[i];

  commands.bindGraphicsPipeline(*drawing);
  commands.bindVertexBuffer(0, *vertices, 0);
  commands.bindIndexBuffer(*indices, 0, false);
  commands.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
  const auto &subMeshes = mesh.mesh().subMeshes();
  if (subMeshes.empty())
    commands.drawIndexed(mesh.mesh().indexCount(), 1, 0, 0, 0);
  for (const auto &sub : subMeshes)
    commands.drawIndexed(sub.indexCount, 1, sub.firstIndex, sub.vertexOffset,
                         0);
}
