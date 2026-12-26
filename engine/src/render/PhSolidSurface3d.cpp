#include "render/PhSolidSurface3d.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhHash.hpp"
#include "core/PhMesh3d.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "graph/PhShaderGraphCompiler.hpp"
#include "render/PhMeshDepth.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>

#include <Eigen/Dense>

namespace {

using Program = PhShaderGraphProgram;

// The start of the shader's block (PhShaderGraphProgram); the values follow.
struct SolidBlock {
  float camera[4] = {};
  float params[4] = {};
  int32_t textures[4] = {};
  float eye[4] = {};
  float size[4] = {};
  float march[4] = {};
  float fromWorld[16] = {};
  float toWorld[16] = {};
  float toClip[16] = {};
};
static_assert(sizeof(SolidBlock) == 288, "SolidBlock must be 288 bytes");

// Where a view is seen from: the place all its rays go through (w 0), or, where
// they are side by side, the way they go (w 1). It is what a matrix takes to
// the middle of the picture at no distance.
std::array<float, 4> eyeOf(const PhMatrix4f &viewProjection) {
  const Eigen::Vector4d eye =
      viewProjection.toEigen().cast<double>().inverse().col(2);
  const Eigen::Vector3d at = eye.head<3>();
  const bool parallel = std::abs(eye.w()) < 1e-9 * at.norm();
  const Eigen::Vector3f from = (parallel ? Eigen::Vector3d(at.normalized())
                                         : Eigen::Vector3d(at / eye.w()))
                                   .cast<float>();
  return {from.x(), from.y(), from.z(), parallel ? 1.0f : 0.0f};
}

struct DepthPipeline {
  std::unique_ptr<PhGpuShader> shader;
  std::unique_ptr<PhGpuPipeline> pipeline;
};

struct PipelineCache {
  // By the graph's shader; [the cube's faces are turned over, and 2 more for
  // motion]
  std::map<std::string, std::array<std::optional<DepthPipeline>, 4>> made;
  std::map<std::string, std::unique_ptr<PhGpuComputePipeline>> fields;
  // The server whose teardown this cache is hooked into; null once torn down.
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

DepthPipeline makeDepthPipeline(PhGpuDevice &device, const Program &program,
                                bool turned, bool motion) {
  DepthPipeline made;
  made.shader = device.newShader();
  if (!made.shader->loadVertexBytecodeFromFile(
          "exe://shader/surface.vert.spv") ||
      !made.shader->loadFragmentBytecodeFromFile(
          program.shader + Program::SolidForms[1].name + ".frag.spv"))
    return {};
  made.shader->setVertexUniformBufferCount(1);
  made.shader->setFragmentSamplerCount(
      static_cast<uint32_t>(program.textures.size()));
  made.shader->setFragmentUniformBufferCount(2);
  if (!made.shader->create() || !made.shader->isValid())
    return {};

  // As every other mesh is drawn into a depth map (PhMeshDepth), but for the
  // faces.
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = made.shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  if (motion)
    desc.colorAttachmentFormats = {PhMotionFormat};
  else
    phLeaveMark(desc);
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.cullMode = turned ? PhGpuCullMode::Back : PhGpuCullMode::Front;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = true;
  desc.depthCompareOp = PhGpuCompareOp::Less;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

  PhGpuVertexBinding vertices;
  vertices.binding = 0;
  vertices.stride = sizeof(PhMesh3d::Vertex);
  vertices.inputRate = PhGpuVertexInputRate::Vertex;
  desc.vertexBindings.push_back(vertices);
  const auto add = [&](PhGpuVertexFormat format, size_t offset) {
    PhGpuVertexAttribute attribute;
    attribute.location = static_cast<uint32_t>(desc.vertexAttributes.size());
    attribute.binding = 0;
    attribute.format = format;
    attribute.offset = static_cast<uint32_t>(offset);
    desc.vertexAttributes.push_back(attribute);
  };
  add(PhGpuVertexFormat::Float3, offsetof(PhMesh3d::Vertex, position));
  add(PhGpuVertexFormat::Float3, offsetof(PhMesh3d::Vertex, normal));
  add(PhGpuVertexFormat::Float4, offsetof(PhMesh3d::Vertex, color));
  add(PhGpuVertexFormat::Float2, offsetof(PhMesh3d::Vertex, texCoord));

  made.pipeline = device.newPipeline();
  made.pipeline->setDescriptor(desc);
  if (!made.pipeline->create())
    return {};
  return made;
}

// The cache while there is a device, whose its pipelines are.
PipelineCache *cacheOf(PhGpuServer *server) {
  if (!server || !server->device())
    return nullptr;
  PipelineCache &cache = pipelineCache();
  // The cache outlives the server, whose device its pipelines belong to.
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      pipelineCache().made.clear();
      pipelineCache().fields.clear();
      pipelineCache().teardownServer = nullptr;
    });
  }
  return &cache;
}

PhGpuPipeline *depthPipeline(const Program &program, bool turned, bool motion) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  PipelineCache *const cache = cacheOf(server);
  if (!cache)
    return nullptr;
  // One that would not is kept too, not to be tried every frame.
  auto &made = cache->made[program.shader][(turned ? 1 : 0) + (motion ? 2 : 0)];
  if (!made)
    made = makeDepthPipeline(*server->device(), program, turned, motion);
  return made->pipeline.get();
}

constexpr uint32_t kGridThreads = 4; // each way

PhGpuComputePipeline *fieldPipeline(PhGpuDevice &device,
                                    const Program &program) {
  PipelineCache *const cache =
      cacheOf(PhEngine::instance().findSubsystem<PhGpuServer>());
  if (!cache)
    return nullptr;
  const auto [found, isNew] = cache->fields.try_emplace(program.shader);
  if (isNew) {
    PhGpuComputePipeline::Desc desc;
    desc.path = program.shader + Program::SolidField.name + ".comp.spv";
    desc.samplers = static_cast<uint32_t>(program.textures.size());
    desc.readWriteStorageBuffers = 1;
    desc.uniformBuffers = 1;
    desc.threadsX = desc.threadsY = desc.threadsZ = kGridThreads;
    auto made = device.newComputePipeline();
    if (made->create(desc))
      found->second = std::move(made);
  }
  return found->second.get();
}

std::shared_ptr<const Program>
programOf(const PhShaderGraphInputs::Given &given) {
  auto program = given.program();
  return program && program->shading == Program::Shading::Solid ? program
                                                                : nullptr;
}

} // namespace

PhMatrix4f PhSolidSurface3d::Place::box() const {
  Eigen::Matrix4f matrix = world.toEigen();
  for (int axis = 0; axis < 3; ++axis)
    matrix.col(axis) *= size[axis];
  return PhMatrix4f(matrix);
}

bool PhSolidSurface3d::Place::isFlat() const {
  const float inside = box().determinant();
  return !std::isfinite(inside) || inside == 0.0f ||
         !world.inverse().toEigen().allFinite();
}

PhSolidSurface3d::PhSolidSurface3d() { setDoubleSided(false); }

bool PhSolidSurface3d::isReady() const {
  return programOf(*inputs.given()) != nullptr;
}

// ⚠️ Whoever draws asks isReady() first. The graph never goes back to having
// none once it has one; it may get another, and that one is this draw's.
void PhSolidSurface3d::beginDraw() { _program = programOf(*inputs.given()); }

const char *PhSolidSurface3d::fragmentShaderName() const {
  return _program ? _program->shader.c_str() : "";
}

uint32_t PhSolidSurface3d::environmentSamplerSlot() const {
  return _program ? static_cast<uint32_t>(_program->textures.size()) : 0u;
}

uint32_t PhSolidSurface3d::fragmentSamplerCount() const {
  // Irradiance, reflection, shadows, cookies and the view's occlusion.
  return environmentSamplerSlot() + 5u;
}

void PhSolidSurface3d::bindParameters(PhGpuCommandBuffer &commands,
                                      const PhMaterialRenderContext &context) {
  if (!_program)
    return;
  const auto given = inputs.given();
  for (uint32_t slot = 0; slot < _program->textures.size(); ++slot)
    bindTexture(commands, slot, given->texture(_program->textures[slot].name));
  const auto block = blockOf(*_program, *given, context.viewProjection,
                             context.cameraPosition, context.time);
  commands.pushFragmentUniformData(0, PhByteArray(block.data(), block.size()));
}

bool PhSolidSurface3d::bindDepth(PhGpuCommandBuffer &commands,
                                 const PhMatrix4f &viewProjection,
                                 double time) {
  PhMotionView view;
  view.viewProjection = view.previous = viewProjection;
  // One to the left all over, for the shader to give one (phLeaveMark).
  for (int column = 0; column < 4; ++column)
    view.previous(0, column) -= viewProjection(3, column);
  return bindRays(commands, view, place.world, time, false);
}

bool PhSolidSurface3d::bindMotion(PhGpuCommandBuffer &commands,
                                  const PhMotionView &view,
                                  const PhMatrix4f &previousWorld,
                                  double time) {
  return bindRays(commands, view, previousWorld, time, true);
}

bool PhSolidSurface3d::bindRays(PhGpuCommandBuffer &commands,
                                const PhMotionView &view,
                                const PhMatrix4f &previousWorld, double time,
                                bool motion) {
  const auto given = inputs.given();
  const auto program = programOf(*given);
  if (!program)
    return false;
  const PhMatrix4f box = place.box();
  const PhMatrix4f mvp = view.viewProjection * box;
  // By both: a view may be mirrored, too.
  auto *pipeline = depthPipeline(*program, mvp.determinant() < 0.0f, motion);
  if (!pipeline)
    return false;
  commands.bindGraphicsPipeline(*pipeline);

  float transforms[32];
  std::memcpy(transforms, mvp.data(), 16 * sizeof(float));
  std::memcpy(transforms + 16, box.data(), 16 * sizeof(float));
  commands.pushVertexUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(transforms),
                     sizeof(transforms)));
  for (uint32_t slot = 0; slot < program->textures.size(); ++slot) {
    auto texture = given->texture(program->textures[slot].name);
    if (!texture || !texture->isGpuReady())
      texture = whiteTexture();
    if (!texture || !texture->gpuTexture() || !texture->gpuSampler())
      return false;
    commands.bindFragmentSampler(slot, *texture->gpuTexture(),
                                 *texture->gpuSampler());
  }
  // A view's camera, and not a light: what the graph reads of it would have a
  // shadow unlike what casts it.
  const auto block =
      blockOf(*program, *given, view.viewProjection, PhVector3f::Zero(), time);
  commands.pushFragmentUniformData(0, PhByteArray(block.data(), block.size()));

  // shader_graph_solid.hlsli's PhSolidWas.
  float moved[20];
  const PhMatrix4f before = view.previous * previousWorld;
  std::memcpy(moved, before.data(), 16 * sizeof(float));
  const Eigen::Vector3f ahead = view.ahead.toEigen();
  Eigen::RowVector4f metres;
  metres << ahead.transpose(), -ahead.dot(view.eye.toEigen());
  metres = metres * place.world.toEigen();
  std::memcpy(moved + 16, metres.data(), 4 * sizeof(float));
  commands.pushFragmentUniformData(
      1, PhByteArray(reinterpret_cast<const uint8_t *>(moved), sizeof(moved)));
  return true;
}

uint64_t PhSolidSurface3d::depthSignature(double time) const {
  const auto given = inputs.given();
  const auto program = programOf(*given);
  if (!program || place.isFlat())
    return 0;
  // No time where it reads none: nobody has to draw it again as that goes by.
  const auto block =
      blockOf(*program, *given, PhMatrix4f::Identity(), PhVector3f::Zero(),
              program->usesTime ? time : 0.0);
  return signatureOf(*program, *given, block);
}

uint64_t
PhSolidSurface3d::signatureOf(const Program &program,
                              const PhShaderGraphInputs::Given &given,
                              const std::vector<uint8_t> &block) const {
  PhHash::Stream stream;
  stream << program.shader
         << std::string_view(reinterpret_cast<const char *>(block.data()),
                             block.size());
  for (const auto &parameter : program.textures) {
    const auto texture = given.texture(parameter.name);
    stream << static_cast<const void *>(texture.get());
    if (!texture)
      continue;
    stream << texture->isGpuReady() << texture->version();
    // Another picture each time, which nothing else tells.
    static std::atomic<uint64_t> moment = 0;
    if (texture->isLive())
      stream << ++moment;
  }
  return stream.value();
}

uint64_t PhSolidSurface3d::gridSignature(const Grid &grid, double time) const {
  const auto given = inputs.given();
  const auto program = programOf(*given);
  return program ? signatureOf(*program, *given,
                               blockOf(*program, *given, grid,
                                       program->usesTime ? time : 0.0))
                 : 0;
}

bool PhSolidSurface3d::measure(PhGpuDevice &device,
                               PhGpuCommandBuffer &commands, const Grid &grid,
                               double time, PhGpuBuffer &to) const {
  const auto given = inputs.given();
  const auto program = programOf(*given);
  auto *pipeline = program ? fieldPipeline(device, *program) : nullptr;
  if (!pipeline)
    return false;
  std::vector<std::shared_ptr<PhTextureResource>> textures;
  for (const auto &parameter : program->textures) {
    auto texture = given->texture(parameter.name);
    if (!texture || !texture->isGpuReady())
      texture = whiteTexture();
    if (!texture || !texture->gpuTexture() || !texture->gpuSampler())
      return false;
    textures.push_back(std::move(texture));
  }
  PhGpuBuffer *const written[] = {&to};
  if (!commands.beginComputePass(written))
    return false;
  commands.bindComputePipeline(*pipeline);
  for (uint32_t slot = 0; slot < textures.size(); ++slot)
    commands.bindComputeSampler(slot, *textures[slot]->gpuTexture(),
                                *textures[slot]->gpuSampler());
  const auto block = blockOf(*program, *given, grid, time);
  commands.pushComputeUniformData(0, PhByteArray(block.data(), block.size()));
  const auto groups = [](uint32_t count) {
    return (count + kGridThreads - 1) / kGridThreads;
  };
  commands.dispatch(groups(grid.corners[0]), groups(grid.corners[1]),
                    groups(grid.corners[2]));
  commands.endComputePass();
  return true;
}

std::vector<uint8_t>
PhSolidSurface3d::blockOf(const Program &program,
                          const PhShaderGraphInputs::Given &given,
                          const Grid &grid, double time) const {
  auto block =
      blockOf(program, given, PhMatrix4f::Identity(), PhVector3f::Zero(), time);
  SolidBlock head;
  std::memcpy(&head, block.data(), sizeof(head));
  for (int axis = 0; axis < 3; ++axis) {
    head.eye[axis] = grid.origin[axis];
    head.march[axis] = static_cast<float>(grid.corners[size_t(axis)]);
  }
  head.eye[3] = grid.cell;
  head.march[3] = grid.scale.toEigen().minCoeff();
  Eigen::Map<Eigen::Matrix4f> from(head.fromWorld), to(head.toWorld),
      clip(head.toClip);
  to = Eigen::Affine3f(Eigen::Scaling(grid.scale.toEigen())).matrix();
  from = to.inverse();
  clip.setIdentity();
  std::memcpy(block.data(), &head, sizeof(head));
  return block;
}

std::vector<uint8_t>
PhSolidSurface3d::blockOf(const Program &program,
                          const PhShaderGraphInputs::Given &given,
                          const PhMatrix4f &viewProjection,
                          const PhVector3f &camera, double time) const {
  SolidBlock head;
  head.camera[0] = camera.x();
  head.camera[1] = camera.y();
  head.camera[2] = camera.z();
  head.camera[3] = PhShaderGraphInputs::shaderTime(time);
  for (uint32_t slot = 0; slot < program.textures.size(); ++slot) {
    const auto texture = given.texture(program.textures[slot].name);
    if (texture && texture->isGpuReady())
      head.textures[0] |= 1 << slot;
    if (bindsLinearLight(texture))
      head.textures[1] |= 1 << slot;
  }
  std::ranges::copy(eyeOf(viewProjection), head.eye);
  for (int axis = 0; axis < 3; ++axis)
    head.size[axis] = place.size[axis] * 0.5f;
  head.march[0] = static_cast<float>(place.steps);
  head.march[1] = place.tolerance;
  head.march[2] = place.stride;
  const auto put = [](float (&to)[16], const PhMatrix4f &matrix) {
    std::memcpy(to, matrix.data(), sizeof(to));
  };
  put(head.fromWorld, place.world.inverse());
  put(head.toWorld, place.world);
  put(head.toClip, viewProjection * place.world);

  const auto values = given.valuesFor(program);
  const size_t valueBytes = values.size() * sizeof(values[0]);
  std::vector<uint8_t> block(sizeof(head) + valueBytes);
  std::memcpy(block.data(), &head, sizeof(head));
  if (valueBytes > 0)
    std::memcpy(block.data() + sizeof(head), values.data(), valueBytes);
  return block;
}

void PhSolidSurface3d::dropShader(const std::string &name) {
  PhSurfaceMaterial3dResource::dropShader(name);
  const std::lock_guard render(PhGpuServer::renderMutex());
  pipelineCache().made.erase(name);
  pipelineCache().fields.erase(name);
}
