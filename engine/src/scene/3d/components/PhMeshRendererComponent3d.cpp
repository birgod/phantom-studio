#include "scene/3d/components/PhMeshRendererComponent3d.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhHash.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhMeshMotion.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhVertexOffset.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPlacedMesh3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <format>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

// Projectors are shaded in one pass over a batch of up to MAX_PROJECTORS,
// rather than one additive draw each. Must match MAX_PROJECTORS in
// projector.vert.hlsl / projector.frag.hlsl.
static constexpr size_t MAX_PROJECTORS = 4;

struct ProjectorTransformBlock {
  float mvp[16];
  float model[16];
  float projectorViewProjection[MAX_PROJECTORS][16];
};
static_assert(sizeof(ProjectorTransformBlock) == 384,
              "ProjectorTransformBlock must be 384 bytes");

struct ProjectorSlot {
  float color[4];
  float params[4];
  float position[4];
  // x = bias, yzw = this projector's first tile in the shared shadow atlas.
  float occlusion[4];
  // x = shape (0 frustum, 1 panoramic), y = layout, z = range,
  // w = atlas tiles per side
  float shape[4];
  float bendFrame[4];
  float bendPixel[4];
  float bendRadial[4];
  float bendRational[4];
};
static_assert(sizeof(ProjectorSlot) == 144, "ProjectorSlot must be 144 bytes");

struct ProjectorBlock {
  ProjectorSlot projectors[MAX_PROJECTORS];
  // x = how many slots are in use, y = how the batch folds (PhProjector's
  // BlendMode). Every projector in a batch shares the mode, since one draw has
  // one blend state.
  int32_t projectorCount[4];
  // What projector_moved.frag takes besides; the other has it from its
  // vertices.
  float projectorViewProjection[MAX_PROJECTORS][16];
};
static_assert(sizeof(ProjectorBlock) == 848,
              "ProjectorBlock must be 848 bytes");

// Normal, Additive, Multiply -- mirrors PhProjectorComponent3d::BlendMode.
constexpr size_t BLEND_MODE_COUNT = 3;
// Count1 to Count8 -- PhGpuSampleCount's values index it.
constexpr size_t SAMPLE_COUNT_COUNT = 4;

namespace {

struct ProjectorPipelineCache {
  std::unique_ptr<PhGpuShader> shader;
  // One per blend mode: the fold happens in the shader, but how the result
  // meets what is already on the surface is blend state, which belongs to the
  // pipeline. And one per sample count of the pass it draws in, and per
  // PhMeshVertexLayout.
  using Modes = std::array<std::shared_ptr<PhGpuPipeline>, BLEND_MODE_COUNT>;
  std::array<std::array<Modes, SAMPLE_COUNT_COUNT>, 2> pipelines;
  // The server whose teardown this cache is hooked into. Null once that server
  // has torn down, so a later one re-registers.
  PhGpuServer *teardownServer = nullptr;
};

ProjectorPipelineCache &projectorPipelineCache() {
  static ProjectorPipelineCache cache;
  return cache;
}

// The cache is shared by every mesh renderer and outlives the GPU server, so
// its pipelines must be dropped before the device they belong to is destroyed.
void ensureTeardownRegistered(PhGpuServer &server) {
  auto &cache = projectorPipelineCache();
  if (cache.teardownServer == &server)
    return;

  cache.teardownServer = &server;
  server.addDeviceTeardownHandler([] {
    auto &cache = projectorPipelineCache();
    cache.pipelines = {};
    cache.shader.reset();
    cache.teardownServer = nullptr;
  });
}

// `shader` with both halves loaded.
std::unique_ptr<PhGpuPipeline>
makeProjectorPipeline(PhGpuDevice &device, PhGpuShader &shader,
                      PhGpuSampleCount sampleCount, size_t mode,
                      PhMeshVertexLayout vertices,
                      std::optional<bool> second = std::nullopt) {
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = &shader;
  desc.topology = PhGpuPrimitiveTopology::TriangleList;

  phTakeMeshVertices(desc, vertices);
  if (second)
    phTakeSecondTexCoords(desc, *second);

  desc.colorAttachmentFormats.push_back(PhPostProcessChain::HdrFormat);
  desc.sampleCount = sampleCount;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = false;
  desc.depthCompareOp = PhGpuCompareOp::LessOrEqual;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;
  desc.blendEnable = true;

  switch (mode) {
  case 1: // Additive: what the batch accumulated is simply added.
    desc.srcColorBlendFactor = PhGpuBlendFactor::One;
    desc.dstColorBlendFactor = PhGpuBlendFactor::One;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
    break;
  case 2: // Multiply: the batch folds to a factor the surface is scaled by.
    desc.srcColorBlendFactor = PhGpuBlendFactor::DstColor;
    desc.dstColorBlendFactor = PhGpuBlendFactor::Zero;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::DstAlpha;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::Zero;
    break;
  default: // Normal: a premultiplied over, as derived in projector.frag.
    desc.srcColorBlendFactor = PhGpuBlendFactor::One;
    desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::One;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
    break;
  }
  auto pipeline = device.newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return nullptr;
  return pipeline;
}

// Per projector slot the image, plus the one shadow atlas they all read their
// occlusion out of.
void declareProjectorFragment(PhGpuShader &shader) {
  shader.setFragmentSamplerCount(MAX_PROJECTORS + 1);
  shader.setFragmentUniformBufferCount(1);
}

PhGpuPipeline *projectorPipeline(PhGpuSampleCount sampleCount, size_t mode,
                                 PhMeshVertexLayout vertices) {
  auto &cache = projectorPipelineCache();
  auto &pipeline = cache.pipelines[static_cast<size_t>(vertices)]
                                  [static_cast<size_t>(sampleCount)][mode];
  if (pipeline && pipeline->isValid())
    return pipeline.get();

  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  auto *device = gs->device();
  ensureTeardownRegistered(*gs);

  if (!cache.shader || !cache.shader->isValid()) {
    auto shader = device->newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/projector.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(
            "exe://shader/projector.frag.spv"))
      return nullptr;

    shader->setVertexUniformBufferCount(1);
    declareProjectorFragment(*shader);
    if (!shader->create() || !shader->isValid())
      return nullptr;
    cache.shader = std::move(shader);
  }

  pipeline = makeProjectorPipeline(*device, *cache.shader, sampleCount, mode,
                                   vertices);
  return pipeline.get();
}

// The same on vertices a material moves.
PhGpuPipeline *movedProjectorPipeline(const PhVertexOffset &offset,
                                      PhGpuSampleCount sampleCount, size_t mode,
                                      PhMeshVertexLayout vertices,
                                      bool hasSecond) {
  const std::optional<bool> second =
      offset.secondTexCoords ? std::optional(hasSecond) : std::nullopt;
  const std::string name = std::format(
      "projector {} {} {}{}", static_cast<int>(sampleCount), mode,
      static_cast<int>(vertices), second.value_or(false) ? " second" : "");
  return offset.pipeline(name, [&] {
    auto &device = *PhEngine::instance().getSubsystem<PhGpuServer>().device();
    PhVertexOffset::Made made;
    made.shader = device.newShader();
    declareProjectorFragment(*made.shader);
    if (offset.load(*made.shader, false) &&
        made.shader->loadFragmentBytecodeFromFile(
            "exe://shader/projector_moved.frag.spv") &&
        made.shader->create())
      made.pipeline = makeProjectorPipeline(device, *made.shader, sampleCount,
                                            mode, vertices, second);
    return made;
  });
}

// `offset`: how what the batch falls on moves its vertices, if it does.
bool bindProjectorBatch(PhGpuCommandBuffer &commandBuffer,
                        const PhMaterialRenderContext &materialContext,
                        std::span<const PhProjectorRenderData *const> batch,
                        const PhVertexOffset *offset) {
  // Every projector in the batch shares a blend mode -- the caller split them
  // on it -- so the first one names the pipeline.
  const auto mode = static_cast<size_t>(std::clamp(
      batch.front()->blendMode, 0, static_cast<int>(BLEND_MODE_COUNT) - 1));
  PhGpuPipeline *pipeline =
      offset
          ? movedProjectorPipeline(*offset, materialContext.sampleCount, mode,
                                   materialContext.vertexLayout,
                                   materialContext.secondTexCoords != nullptr)
          : projectorPipeline(materialContext.sampleCount, mode,
                              materialContext.vertexLayout);
  if (!pipeline)
    return false;
  commandBuffer.bindGraphicsPipeline(*pipeline);
  if (offset && offset->secondTexCoords && materialContext.secondTexCoords)
    commandBuffer.bindVertexBuffer(1, *materialContext.secondTexCoords, 0);

  ProjectorTransformBlock tb{};
  std::memcpy(tb.mvp, materialContext.mvp.data(), sizeof(tb.mvp));
  std::memcpy(tb.model, materialContext.modelMatrix.data(), sizeof(tb.model));

  ProjectorBlock pb{};
  pb.projectorCount[0] = static_cast<int32_t>(batch.size());
  pb.projectorCount[1] = static_cast<int32_t>(mode);

  for (size_t i = 0; i < batch.size(); ++i) {
    const PhProjectorRenderData &projector = *batch[i];
    std::memcpy(tb.projectorViewProjection[i], projector.viewProjection.data(),
                sizeof(tb.projectorViewProjection[i]));
    std::memcpy(pb.projectorViewProjection[i], projector.viewProjection.data(),
                sizeof(pb.projectorViewProjection[i]));

    ProjectorSlot &slot = pb.projectors[i];
    slot.color[0] = projector.color.r;
    slot.color[1] = projector.color.g;
    slot.color[2] = projector.color.b;
    slot.color[3] = projector.color.a;
    slot.params[0] = projector.intensity;
    slot.params[1] = projector.opacity;
    slot.params[2] = projector.angleFadeStart;
    slot.params[3] = projector.angleFadeEnd;
    slot.position[0] = projector.position.x();
    slot.position[1] = projector.position.y();
    slot.position[2] = projector.position.z();
    slot.position[3] = 1.0f;
    slot.occlusion[0] = projector.occlusionBias;
    slot.occlusion[1] = projector.occlusionTile.x();
    slot.occlusion[2] = projector.occlusionTile.y();
    slot.occlusion[3] = projector.occlusionTile.z();
    slot.shape[0] = projector.panoramic ? 1.0f : 0.0f;
    slot.shape[1] = static_cast<float>(projector.layout);
    slot.shape[2] = projector.range;
    if (projector.lensBend.bends) {
      std::memcpy(slot.bendFrame, projector.lensBend.frame,
                  sizeof(slot.bendFrame));
      std::memcpy(slot.bendPixel, projector.lensBend.pixel,
                  sizeof(slot.bendPixel));
      std::memcpy(slot.bendRadial, projector.lensBend.coeffs,
                  sizeof(slot.bendRadial));
      std::memcpy(slot.bendRational, projector.lensBend.coeffs + 4,
                  sizeof(slot.bendRational));
    }
  }

  if (offset)
    offset->bind(commandBuffer, materialContext.viewProjection,
                 materialContext.modelMatrix);
  else
    commandBuffer.pushVertexUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(&tb), sizeof(tb)));
  PhByteArray pbData(reinterpret_cast<const uint8_t *>(&pb), sizeof(pb));
  commandBuffer.pushFragmentUniformData(0, pbData);

  for (size_t i = 0; i < MAX_PROJECTORS; ++i) {
    // The shader stops at projectorCount, so slots past the batch are never
    // sampled, but every declared sampler still has to be bound. Repeat the
    // last one to fill them.
    const PhProjectorRenderData &projector =
        *batch[std::min(i, batch.size() - 1)];
    commandBuffer.bindFragmentSampler(static_cast<uint32_t>(i),
                                      *projector.texture, *projector.sampler);
  }

  // One occlusion map for the whole batch: every projector's is a tile of the
  // scene's shadow atlas, which the lighting carries because the lights read
  // their shadows out of the same texture.
  commandBuffer.bindFragmentSampler(MAX_PROJECTORS,
                                    *materialContext.lighting->shadowAtlas,
                                    *materialContext.lighting->shadowSampler);
  return true;
}

// What of a mesh to draw by `transform` into `context`'s picture, that big.
// What is moved may need every vertex there is.
template <typename Context>
PhMesh3dResource::Pieces
piecesOf(const PhMesh3dResource &mesh, bool staysOnMesh,
         const PhMatrix4f &transform, float width, float height,
         const Context &context, bool forEdges = false) {
  if (!staysOnMesh)
    return {{mesh.view(), {}}, {}};
  if (!context.cutsMeshes)
    return {
        {mesh.viewSeen(transform, width, height, context.meshError, forEdges),
         {}},
        {}};
  return mesh.piecesSeen(transform, width, height, context.meshError,
                         context.occluders, forEdges);
}
PhMesh3dResource::Pieces piecesOf(const PhMesh3dResource &mesh,
                                  bool staysOnMesh, const PhMatrix4f &transform,
                                  const PhRender3dContext &context) {
  return piecesOf(mesh, staysOnMesh, transform, context.viewportWidth,
                  context.viewportHeight, context,
                  context.shadingMode == PhShadingMode::Wireframe);
}

// What of a mesh is drawn.
struct Part {
  uint32_t indexCount = 0;
  uint32_t firstIndex = 0;
  int32_t vertexOffset = 0;
};
// All of it with the first material; none where it takes more than that.
std::optional<Part> wholeOf(const PhMesh3d &mesh) {
  const auto &subMeshes = mesh.subMeshes();
  if (subMeshes.empty())
    return Part{mesh.indexCount(), 0, 0};
  const auto &first = subMeshes.front();
  if (subMeshes.size() > 1 || first.materialSlotIndex != 0)
    return std::nullopt;
  return Part{first.indexCount, first.firstIndex, first.vertexOffset};
}

// A sub-mesh, or all of a mesh that has none.
PhMesh3d::PhSubMesh3d partOf(const PhMesh3d &mesh, size_t subMesh) {
  const auto &subMeshes = mesh.subMeshes();
  return subMesh < subMeshes.size()
             ? subMeshes[subMesh]
             : PhMesh3d::PhSubMesh3d{0, mesh.indexCount(), 0, 0};
}

} // namespace

struct PhMeshRendererComponent3d::Impl {
  std::vector<std::shared_ptr<PhMaterial3dResource>> materials;
  // By slot; null where the saved one draws.
  std::vector<std::shared_ptr<PhMaterial3dResource>> live;

  PhMaterial3dResource *drawnAt(size_t slot) const {
    if (slot < live.size() && live[slot])
      return live[slot].get();
    return slot < materials.size() ? materials[slot].get() : nullptr;
  }

  PhMotionTrack motion;
  PhBendTrack bend;
  bool isBent = false; // by the last takeMotion3d

  bool castShadows = true;
  bool receiveShadows = true;
  float shadowStrength = 1.0f;
  bool receiveProjectors = true;

  // The geometry lives on the sibling PhMeshComponent3d. Resolve it per draw so
  // adding/removing/swapping the mesh component is picked up with no wiring.
  PhMesh3dResource *resolveMesh(const PhComponent3d &self) const {
    auto *node = self.node();
    if (!node)
      return nullptr;
    auto *meshComp = node->getComponent<PhMeshComponent3d>();
    return meshComp ? meshComp->renderMesh() : nullptr;
  }

  // Whether each point of it is drawn where the mesh has it.
  bool staysOnMesh() const {
    for (size_t slot = 0; slot < materials.size(); ++slot)
      if (const auto *material = drawnAt(slot);
          material && !material->staysOnMesh())
        return false;
    return true;
  }
};

struct PhMeshRenderBatch3d::Impl {
  struct Key {
    // PhMesh3dResource::View::shape
    const void *shape = nullptr;
    PhSurfaceMaterial3dResource *material = nullptr;
    // Mirrored instances cull the other faces, so they cannot share a draw.
    bool mirrored = false;
    // Nor can those with something else round them.
    const PhFrameLighting *lighting = nullptr;

    bool operator==(const Key &) const = default;
  };

  struct KeyHash {
    size_t operator()(const Key &key) const {
      size_t result = std::hash<const void *>{}(key.shape);
      result ^= std::hash<PhSurfaceMaterial3dResource *>{}(key.material) +
                0x9e3779b9 + (result << 6) + (result >> 2);
      result ^= std::hash<const PhFrameLighting *>{}(key.lighting) +
                0x9e3779b9 + (result << 6) + (result >> 2);
      return result ^ static_cast<size_t>(key.mirrored);
    }
  };

  struct Group {
    Key key;
    // Held until it is drawn: a geometry replaced meanwhile (a skin bends one
    // every frame) cannot pair these buffers with its counts.
    PhMesh3dResource::View view;
    Part part;
    // The first group it is drawn right after, as the pipeline, the textures
    // and the lights stay bound then.
    size_t with = 0;
    std::vector<PhMatrix4f> modelMatrices;
    // And those of which only a part is drawn, one by one.
    struct Cut {
      PhMatrix4f modelMatrix;
      PhMeshCut cut;
    };
    std::vector<Cut> cuts;
  };
  struct Bound {
    const PhSurfaceMaterial3dResource *material = nullptr;
    const PhFrameLighting *lighting = nullptr;
    bool mirrored = false;
    PhMesh3d::Topology topology{};
    PhMeshVertexLayout vertexLayout{};
    bool hasSecondTexCoords = false;
    bool isInstanced = false;

    bool operator==(const Bound &) const = default;
    // PhMaterialRenderContext::after, for what is asked next.
    static const PhSurfaceMaterial3dResource *
    before(const std::optional<Bound> &bound, const Bound &asked) {
      if (!bound)
        return nullptr;
      Bound alike = asked;
      alike.material = bound->material;
      return alike == *bound ? bound->material : nullptr;
    }
  };
  static PhMaterialRenderContext materialContext(const PhRender3dContext &of) {
    PhMaterialRenderContext context;
    context.mvp = PhMatrix4f::Identity();
    context.modelMatrix = PhMatrix4f::Identity();
    context.viewProjection = of.viewProjection;
    context.cameraPosition = of.cameraPosition;
    context.time = of.time;
    context.fog = of.fog;
    context.shadingMode = of.shadingMode;
    context.sampleCount = of.sampleCount;
    context.viewport = of.viewport();
    context.given = of.given;
    return context;
  }

  static Bound boundBy(const Group &group, bool isInstanced) {
    return {group.key.material,
            group.key.lighting,
            group.key.mirrored,
            group.view.mesh().topology(),
            group.view.vertexLayout(),
            group.view.secondTexCoordBuffer() != nullptr,
            isInstanced};
  }

  std::vector<Group> groups;
  std::unordered_map<Key, size_t, KeyHash> groupByKey;
  size_t last = 0; // the group of the one before
  // What drawNow() left bound.
  std::optional<Bound> bound;
};

PhMeshRenderBatch3d::PhMeshRenderBatch3d() : _impl(std::make_unique<Impl>()) {}

PhMeshRenderBatch3d::~PhMeshRenderBatch3d() = default;

bool PhMeshRenderBatch3d::add(PhMeshRendererComponent3d &renderer,
                              const PhRender3dContext &context) {
  if (context.pass != PhRender3dPass::Opaque ||
      renderer._impl->materials.size() != 1)
    return false;
  PhPlacedMesh3d placed;
  placed.mesh = renderer._impl->resolveMesh(renderer);
  placed.material =
      dynamic_cast<PhSurfaceMaterial3dResource *>(renderer._impl->drawnAt(0));
  placed.staysOnMesh = renderer._impl->staysOnMesh();
  if (const auto *node = renderer.node())
    placed.world = node->worldMatrix();
  return add(placed, context);
}

bool PhMeshRenderBatch3d::add(const PhPlacedMesh3d &placed,
                              const PhRender3dContext &context) {
  auto *const material = placed.material;
  if (context.pass != PhRender3dPass::Opaque ||
      (context.projectors && !context.projectors->empty()) || !placed.mesh ||
      !material || material->isTransparent())
    return false;
  const PhMatrix4f &world = placed.world;
  PhMesh3dResource::Pieces pieces =
      piecesOf(*placed.mesh, placed.staysOnMesh, context.viewProjection * world,
               context);
  // Of all of them, as each is of the same sub-meshes.
  if (!wholeOf(pieces.first.view.mesh()))
    return false;
  if (pieces.isNothing())
    return true;

  const bool mirrored = world.determinant() < 0.0f;
  pieces.eachFinestFirst([&](PhMesh3dResource::Piece &piece) {
    const auto part = wholeOf(piece.view.mesh());
    if (!part)
      return;
    const Impl::Key key{piece.view.shape(), material, mirrored,
                        context.lighting};
    if (_impl->last >= _impl->groups.size() ||
        !(_impl->groups[_impl->last].key == key)) {
      const auto [group, inserted] =
          _impl->groupByKey.emplace(key, _impl->groups.size());
      if (inserted)
        _impl->groups.push_back({key, std::move(piece.view), *part, 0, {}, {}});
      _impl->last = group->second;
    }
    Impl::Group &into = _impl->groups[_impl->last];
    if (piece.cut.isWhole())
      into.modelMatrices.push_back(world);
    else
      into.cuts.push_back({world, std::move(piece.cut)});
  });
  return true;
}

void PhMeshRenderBatch3d::flush(const PhRender3dContext &context) {
  PhMaterialRenderContext materialContext = Impl::materialContext(context);

  // Those of one material one after another, where the first of them was.
  std::unordered_map<const PhSurfaceMaterial3dResource *, size_t> firsts;
  for (size_t i = 0; i < _impl->groups.size(); ++i)
    _impl->groups[i].with =
        firsts.try_emplace(_impl->groups[i].key.material, i).first->second;
  std::ranges::stable_sort(_impl->groups, {}, &Impl::Group::with);

  // What the draw before left bound; none where it left something else.
  std::optional<Impl::Bound> bound;
  for (const auto &group : _impl->groups) {
    auto *material = group.key.material;
    const PhMesh3dResource::View &view = group.view;
    const PhMesh3d &geometry = view.mesh();
    auto *vertexBuffer = view.vertexBuffer();
    auto *indexBuffer = view.indexBuffer();
    if (!vertexBuffer || !indexBuffer)
      continue;

    context.commandBuffer.bindVertexBuffer(0, *vertexBuffer, 0);
    context.commandBuffer.bindIndexBuffer(*indexBuffer, 0, false);
    materialContext.topology = geometry.topology();
    materialContext.vertexLayout = view.vertexLayout();
    materialContext.secondTexCoords = view.secondTexCoordBuffer();
    materialContext.mirrored = group.key.mirrored;
    materialContext.lighting = group.key.lighting;
    const auto &[indexCount, firstIndex, vertexOffset] = group.part;
    const auto drawOne = [&](const PhMatrix4f &modelMatrix,
                             const PhMeshCut &cut) {
      const Impl::Bound asked = Impl::boundBy(group, false);
      materialContext.after = Impl::Bound::before(bound, asked);
      materialContext.modelMatrix = modelMatrix;
      materialContext.mvp = context.viewProjection * modelMatrix;
      if (bound == asked)
        material->bindNext(context.commandBuffer, materialContext);
      else if (material->bind(context.commandBuffer, materialContext))
        bound = asked;
      else
        bound.reset();
      if (bound)
        cut.each(0, group.part.firstIndex, group.part.indexCount,
                 [&](uint32_t first, uint32_t count) {
                   context.commandBuffer.drawIndexed(
                       count, 1, first, group.part.vertexOffset, 0);
                 });
    };
    for (const Impl::Group::Cut &each : group.cuts)
      drawOne(each.modelMatrix, each.cut);
    if (group.modelMatrices.size() == 1)
      drawOne(group.modelMatrices.front(), {});
    if (group.modelMatrices.size() <= 1)
      continue;
    const Impl::Bound asked = Impl::boundBy(group, true);
    materialContext.after = Impl::Bound::before(bound, asked);
    for (size_t first = 0; first < group.modelMatrices.size();
         first += PhSurfaceMaterial3dResource::MaxInstancesPerDraw) {
      const size_t count =
          std::min(PhSurfaceMaterial3dResource::MaxInstancesPerDraw,
                   group.modelMatrices.size() - first);
      const std::span<const PhMatrix4f> instances(
          group.modelMatrices.data() + first, count);
      if (bound == asked) {
        material->bindNextInstanced(context.commandBuffer, materialContext,
                                    instances);
      } else if (material->bindInstanced(context.commandBuffer, materialContext,
                                         instances)) {
        bound = asked;
      } else {
        bound.reset();
        continue;
      }
      context.commandBuffer.drawIndexed(indexCount,
                                        static_cast<uint32_t>(count),
                                        firstIndex, vertexOffset, 0);
    }
  }

  _impl->groups.clear();
  _impl->groupByKey.clear();
}

bool PhMeshRenderBatch3d::drawNow(const PhPlacedMesh3d &placed,
                                  const PhRender3dContext &context) {
  auto *const material = placed.material;
  if (context.pass != PhRender3dPass::Transparent || !placed.mesh ||
      !material || !material->isTransparent())
    return false;
  PhMaterialRenderContext materialContext = Impl::materialContext(context);
  materialContext.modelMatrix = placed.world;
  materialContext.mvp = context.viewProjection * placed.world;
  materialContext.sceneDepth = context.sceneDepth;
  materialContext.sceneColor = context.sceneColor;
  materialContext.lighting = context.lighting;
  // Held for the whole draw (see PhMesh3dResource::View).
  PhMesh3dResource::Pieces pieces =
      piecesOf(*placed.mesh, placed.staysOnMesh, materialContext.mvp, context);
  if (!wholeOf(pieces.first.view.mesh()))
    return false;
  if (pieces.isNothing())
    return true;

  materialContext.mirrored = placed.world.determinant() < 0.0f;
  pieces.each([&](const PhMesh3dResource::Piece &piece) {
    const auto part = wholeOf(piece.view.mesh());
    auto *vertices = piece.view.vertexBuffer();
    auto *indices = piece.view.indexBuffer();
    if (!part || !vertices || !indices)
      return;
    materialContext.topology = piece.view.mesh().topology();
    materialContext.vertexLayout = piece.view.vertexLayout();
    materialContext.secondTexCoords = piece.view.secondTexCoordBuffer();
    const Impl::Bound asked{material,
                            context.lighting,
                            materialContext.mirrored,
                            materialContext.topology,
                            materialContext.vertexLayout,
                            materialContext.secondTexCoords != nullptr,
                            false};
    context.commandBuffer.bindVertexBuffer(0, *vertices, 0);
    context.commandBuffer.bindIndexBuffer(*indices, 0, false);
    material->eachTurn(materialContext, [&] {
      const bool isWhole = materialContext.turn < 0;
      materialContext.after =
          isWhole ? Impl::Bound::before(_impl->bound, asked) : nullptr;
      if (isWhole && _impl->bound == asked)
        material->bindNext(context.commandBuffer, materialContext);
      else if (material->bind(context.commandBuffer, materialContext))
        _impl->bound = asked;
      else
        _impl->bound.reset();
      if (_impl->bound)
        piece.cut.each(0, part->firstIndex, part->indexCount,
                       [&](uint32_t first, uint32_t count) {
                         context.commandBuffer.drawIndexed(
                             count, 1, first, part->vertexOffset, 0);
                       });
      // The next is not drawn as this turn is.
      if (!isWhole)
        _impl->bound.reset();
    });
  });
  return true;
}

void PhMeshRenderBatch3d::forget() { _impl->bound.reset(); }

struct PhMeshDepthBatch3d::Impl {
  // PhMesh3dResource::View::shape, and the material where it shows.
  using Key = std::pair<const void *, const PhMaterial3dResource *>;
  struct KeyHash {
    size_t operator()(const Key &key) const {
      uint64_t seed = reinterpret_cast<uintptr_t>(key.first);
      PhHash::combine(seed, reinterpret_cast<uintptr_t>(key.second));
      return static_cast<size_t>(seed);
    }
  };
  struct Group {
    Key key;
    PhMesh3dResource::View view; // held until it is drawn
    std::vector<PhMatrix4f> modelMatrices;
  };
  std::vector<Group> groups;
  std::unordered_map<Key, size_t, KeyHash> groupByKey;
  size_t last = 0; // the group of the one before
  std::unordered_map<const PhMaterial3dResource *, bool> isPlain;

  Group &groupOf(const Key &key, const PhMesh3dResource::View &view) {
    if (last < groups.size() && groups[last].key == key)
      return groups[last];
    const auto [found, isNew] = groupByKey.try_emplace(key, groups.size());
    if (isNew)
      groups.push_back({key, view, {}});
    last = found->second;
    return groups[last];
  }
};

PhMeshDepthBatch3d::PhMeshDepthBatch3d() : _impl(std::make_unique<Impl>()) {}
PhMeshDepthBatch3d::~PhMeshDepthBatch3d() = default;

bool PhMeshDepthBatch3d::add(const PhPlacedMesh3d &placed,
                             const PhDepthRender3dContext &context) {
  const PhMaterial3dResource *const material = placed.material;
  if (!placed.mesh || !material || context.mark)
    return false;
  if (context.forView && material->isTransparent())
    return true;
  const auto [plain, isNew] = _impl->isPlain.try_emplace(material);
  if (isNew)
    plain->second = phIsPlainInDepth(*material, context.time);
  const Impl::Key::second_type shows = plain->second ? nullptr : material;
  PhMesh3dResource::Pieces pieces = piecesOf(
      *placed.mesh, placed.staysOnMesh, context.viewProjection * placed.world,
      context.width, context.height, context);
  if (pieces.isNothing())
    return true;
  pieces.each([&](const PhMesh3dResource::Piece &piece) {
    if (piece.cut.isWhole() && wholeOf(piece.view.mesh()))
      _impl->groupOf({piece.view.shape(), shows}, piece.view)
          .modelMatrices.push_back(placed.world);
    else
      phDrawMeshDepth(
          context.commandBuffer, piece.view, context.viewProjection,
          placed.world,
          [&](size_t slot) { return slot == 0 ? material : nullptr; },
          context.time, context.forView, {}, piece.cut);
  });
  return true;
}

void PhMeshDepthBatch3d::flush(const PhDepthRender3dContext &context) {
  for (const Impl::Group &each : _impl->groups)
    phDrawMeshDepth(context.commandBuffer, each.view, context.viewProjection,
                    each.modelMatrices, each.key.second, context.time);
  _impl->groups.clear();
  _impl->groupByKey.clear();
}

PhMeshRendererComponent3d::PhMeshRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhMeshRendererComponent3d::~PhMeshRendererComponent3d() = default;

void PhMeshRendererComponent3d::onMadeNew() {
  if (!_impl->materials.empty())
    return;
  if (auto plain = PhPbrMaterial3dResource::plain())
    setMaterials({std::move(plain)});
}

void PhMeshRendererComponent3d::setMaterials(
    std::vector<std::shared_ptr<PhMaterial3dResource>> materials) {
  _impl->materials = std::move(materials);
  notifyPropertyChanged("materials");
}

std::vector<std::shared_ptr<PhMaterial3dResource>>
PhMeshRendererComponent3d::materials() const {
  return _impl->materials;
}

void PhMeshRendererComponent3d::setMaterialAt(
    uint32_t slotIndex, std::shared_ptr<PhMaterial3dResource> material) {
  if (slotIndex >= _impl->materials.size()) {
    _impl->materials.resize(slotIndex + 1);
  }
  _impl->materials[slotIndex] = std::move(material);
  notifyPropertyChanged("materials");
}

std::shared_ptr<PhMaterial3dResource>
PhMeshRendererComponent3d::getMaterialAt(uint32_t slotIndex) const {
  if (slotIndex >= _impl->materials.size()) {
    return nullptr;
  }
  return _impl->materials[slotIndex];
}

void PhMeshRendererComponent3d::setLiveMaterialAt(
    uint32_t slotIndex, std::shared_ptr<PhMaterial3dResource> material) {
  if (getLiveMaterialAt(slotIndex) == material)
    return;
  if (slotIndex >= _impl->live.size()) {
    if (!material)
      return;
    _impl->live.resize(slotIndex + 1);
  }
  _impl->live[slotIndex] = std::move(material);
  while (!_impl->live.empty() && !_impl->live.back())
    _impl->live.pop_back();
  noteChange();
}

std::shared_ptr<PhMaterial3dResource>
PhMeshRendererComponent3d::getLiveMaterialAt(uint32_t slotIndex) const {
  return slotIndex < _impl->live.size() ? _impl->live[slotIndex] : nullptr;
}

void PhMeshRendererComponent3d::drawnMaterials(
    std::vector<std::shared_ptr<PhMaterial3dResource>> &out) const {
  out.assign(_impl->materials.begin(), _impl->materials.end());
  for (size_t slot = 0; slot < out.size() && slot < _impl->live.size(); ++slot)
    if (_impl->live[slot])
      out[slot] = _impl->live[slot];
}

void PhMeshRendererComponent3d::render3d(const PhRender3dContext &context) {
  if (context.meshBatch && context.meshBatch->add(*this, context))
    return;

  PhMesh3dResource *mesh = _impl->resolveMesh(*this);
  if (!mesh) {
    return;
  }
  PhGpuCommandBuffer &commandBuffer = context.commandBuffer;

  PhMatrix4f modelMatrix =
      node() ? node()->worldMatrix() : PhMatrix4f::Identity();

  PhMaterialRenderContext ctx;
  ctx.mvp = context.viewProjection * modelMatrix;
  // Held for the whole draw (see PhMesh3dResource::View).
  PhMesh3dResource::Pieces pieces =
      piecesOf(*mesh, _impl->staysOnMesh(), ctx.mvp, context);
  if (pieces.isNothing())
    return;
  // Each is of the same sub-meshes.
  const PhMesh3d &geometry = pieces.first.view.mesh();

  ctx.modelMatrix = modelMatrix;
  ctx.viewProjection = context.viewProjection;
  ctx.cameraPosition = context.cameraPosition;
  ctx.time = context.time;
  ctx.fog = context.fog;
  ctx.lighting = context.lighting;
  ctx.shadingMode = context.shadingMode;
  ctx.topology = geometry.topology();
  ctx.sampleCount = context.sampleCount;
  ctx.mirrored = modelMatrix.determinant() < 0.0f;
  ctx.viewport = context.viewport();
  ctx.sceneDepth = context.sceneDepth;
  ctx.sceneColor = context.sceneColor;
  ctx.given = context.given;

  const PhMesh3dResource::Piece *boundPiece = nullptr;
  const auto bindPiece = [&](const PhMesh3dResource::Piece &piece) {
    if (boundPiece == &piece)
      return true;
    auto *vb = piece.view.vertexBuffer();
    auto *ib = piece.view.indexBuffer();
    if (!vb || !ib)
      return false;
    commandBuffer.bindVertexBuffer(0, *vb, 0);
    commandBuffer.bindIndexBuffer(*ib, 0, false);
    ctx.vertexLayout = piece.view.vertexLayout();
    ctx.secondTexCoords = piece.view.secondTexCoordBuffer();
    boundPiece = &piece;
    return true;
  };
  const auto drawPiece = [&](const PhMesh3dResource::Piece &piece,
                             size_t subMesh) {
    const auto part = partOf(piece.view.mesh(), subMesh);
    piece.cut.each(subMesh, part.firstIndex, part.indexCount,
                   [&](uint32_t first, uint32_t count) {
                     commandBuffer.drawIndexed(count, 1, first,
                                               part.vertexOffset, 0);
                   });
  };

  // A material draws only in its own pass: opaque materials in the opaque pass,
  // transparent ones in the transparent pass, so alpha surfaces composite over
  // the opaque depth laid down first.
  const bool wantTransparent = context.pass == PhRender3dPass::Transparent;
  auto matchesPass = [&](PhMaterial3dResource *mat) {
    return mat && mat->isTransparent() == wantTransparent &&
           (!context.onlyScattering || mat->scattersLight());
  };

  // What this pass draws: each slot over the whole mesh when it has no
  // submeshes (Unity-style layers, e.g. base + outline), else each submesh
  // with its slot's material.
  struct Draw {
    PhMaterial3dResource *material = nullptr;
    size_t subMesh = 0;
  };
  std::vector<Draw> draws;
  const auto &subMeshes = geometry.subMeshes();
  if (subMeshes.empty()) {
    for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
      if (auto *mat = _impl->drawnAt(slot); matchesPass(mat))
        draws.push_back({mat, 0});
  } else {
    for (size_t i = 0; i < subMeshes.size(); ++i)
      if (auto *mat = _impl->drawnAt(subMeshes[i].materialSlotIndex);
          matchesPass(mat))
        draws.push_back({mat, i});
  }
  if (wantTransparent)
    std::ranges::stable_sort(draws, {}, [](const Draw &draw) {
      return std::pair(draw.material->renderOrder(),
                       !draw.material->replacesWhatIsBehind());
    });
  for (const Draw &draw : draws)
    pieces.each([&](const PhMesh3dResource::Piece &piece) {
      // Skip the draw when the pipeline is not ready, else SDL_GPU asserts on
      // an indexed draw with no pipeline bound.
      if (bindPiece(piece))
        draw.material->eachTurn(ctx, [&] {
          if (draw.material->bind(commandBuffer, ctx))
            drawPiece(piece, draw.subMesh);
        });
    });

  // Projector overlays composite onto the opaque surfaces only; a translucent
  // material's blended pass does not receive them, and lines are no surface.
  if (wantTransparent || context.onlyScattering ||
      ctx.topology != PhMesh3d::Topology::Triangles)
    return;
  if (!_impl->receiveProjectors || !context.projectors ||
      context.projectors->empty())
    return;
  // Every projector reads its occlusion out of the shared atlas, so without one
  // there is nothing to sample and the pass is skipped rather than binding
  // whatever happens to be lying around.
  if (!context.lighting || !context.lighting->shadowAtlas ||
      !context.lighting->shadowSampler)
    return;

  std::vector<const PhProjectorRenderData *> active;
  active.reserve(context.projectors->size());
  const uint32_t layers = node() ? node()->shownLayers() : 1u;
  for (const auto &projector : *context.projectors)
    if (projector.texture && projector.sampler && (projector.affects & layers))
      active.push_back(&projector);

  // The mesh as it was drawn above: where a slot's material moves its vertices
  // the picture falls on them there, or it would be behind them.
  struct Part {
    size_t subMesh = 0;
    std::unique_ptr<const PhVertexOffset> offset;
  };
  std::vector<Part> parts;
  const auto offsetAt = [&](size_t slot) {
    const auto *material = _impl->drawnAt(slot);
    return material ? material->vertexOffset(ctx.time) : nullptr;
  };
  if (subMeshes.empty())
    parts.push_back({0, offsetAt(0)});
  for (size_t i = 0; i < subMeshes.size(); ++i)
    parts.push_back({i, offsetAt(subMeshes[i].materialSlotIndex)});

  // One pass shades a whole batch, so the mesh is drawn once for every
  // MAX_PROJECTORS projectors instead of once per projector. Batches composite
  // in order, exactly as the per-projector passes did.
  //
  // A batch is also cut where the blend mode changes: one draw has one blend
  // state, and the order projectors composite in is what makes the result
  // defined, so they cannot be regrouped by mode.
  for (size_t first = 0; first < active.size();) {
    size_t count = 1;
    while (count < MAX_PROJECTORS && first + count < active.size() &&
           active[first + count]->blendMode == active[first]->blendMode)
      ++count;
    const auto batch = std::span(active).subspan(first, count);
    first += count;
    // Bound again only where the vertices go, or lie, elsewhere.
    std::optional<std::pair<const PhVertexOffset *, PhMeshVertexLayout>> bound;
    bool ready = false;
    pieces.each([&](const PhMesh3dResource::Piece &piece) {
      if (!bindPiece(piece))
        return;
      for (const Part &part : parts) {
        const std::pair asked(part.offset.get(), ctx.vertexLayout);
        if (bound != asked || part.offset) {
          bound = asked;
          ready = bindProjectorBatch(commandBuffer, ctx, batch, asked.first);
        }
        if (ready)
          drawPiece(piece, part.subMesh);
      }
    });
  }
}

bool PhMeshRendererComponent3d::hasLiveContent() const {
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot); mat && mat->hasLiveTexture())
      return true;
  return false;
}

void PhMeshRendererComponent3d::onUpdateContent() {
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot))
      mat->updateTextures();
}

bool PhMeshRendererComponent3d::drawsInPass(PhRender3dPass pass) const {
  // Scene geometry is lit, so it belongs before tone mapping, never in the
  // overlay pass.
  if (pass == PhRender3dPass::Overlay)
    return false;

  bool anyOpaque = false;
  bool anyTransparent = false;
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot)) {
      if (mat->isTransparent())
        anyTransparent = true;
      else
        anyOpaque = true;
    }
  if (pass == PhRender3dPass::Transparent)
    return anyTransparent;
  // Opaque pass draws every opaque material; a renderer with no material at all
  // keeps its default (harmless) opaque traversal.
  return anyOpaque || !anyTransparent;
}

int PhMeshRendererComponent3d::transparentOrder() const {
  std::optional<int> lowest;
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot); mat && mat->isTransparent())
      lowest =
          std::min(lowest.value_or(mat->renderOrder()), mat->renderOrder());
  return lowest.value_or(0);
}

bool PhMeshRendererComponent3d::readsSceneDepth() const {
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot);
        mat && mat->isTransparent() && mat->readsSceneDepth())
      return true;
  return false;
}

bool PhMeshRendererComponent3d::readsSceneColor() const {
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot);
        mat && mat->isTransparent() && mat->readsSceneColor())
      return true;
  return false;
}

bool PhMeshRendererComponent3d::replacesWhatIsBehind() const {
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot);
        mat && mat->isTransparent() && mat->replacesWhatIsBehind())
      return true;
  return false;
}

bool PhMeshRendererComponent3d::scattersLight() const {
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (auto *mat = _impl->drawnAt(slot);
        mat && !mat->isTransparent() && mat->scattersLight())
      return true;
  return false;
}

uint64_t PhMeshRendererComponent3d::depthSignature() const {
  // Not in the depth pass: one that stops casting has to clear what is cached.
  if (!_impl->castShadows)
    return 0;
  PhMesh3dResource *mesh = _impl->resolveMesh(*this);
  if (!mesh || mesh->topology() != PhMesh3d::Topology::Triangles)
    return 0;

  // Which mesh, which revision of its data, and where it sits: exactly the
  // inputs renderDepth3d rasterizes.
  uint64_t signature = 0;
  PhHash::combine(signature, reinterpret_cast<uintptr_t>(mesh));
  PhHash::combine(signature, mesh->version());
  const PhMatrix4f model =
      node() ? node()->worldMatrix() : PhMatrix4f::Identity();
  PhHash::combineFloats(signature, model.data(), 16);
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (const auto *material = _impl->drawnAt(slot))
      phCombineMeshDepth(signature, *material, contentTime());
  return signature;
}

bool PhMeshRendererComponent3d::takeMotion3d(PhGpuCommandBuffer &commandBuffer,
                                             double time, double previousTime) {
  if (!node())
    return false;
  const bool isMoved =
      _impl->motion.step(time, previousTime, node()->worldMatrix());
  _impl->isBent = _impl->bend.step(commandBuffer, time, previousTime,
                                   _impl->resolveMesh(*this));
  return isMoved || _impl->isBent;
}

void PhMeshRendererComponent3d::renderMotion3d(
    PhGpuCommandBuffer &commandBuffer, const PhMotionView &view) {
  const PhMesh3dResource *mesh = node() ? _impl->resolveMesh(*this) : nullptr;
  if (!mesh)
    return;
  const PhMatrix4f world = node()->worldMatrix();
  const bool isBent = _impl->isBent;
  PhMesh3dResource::Pieces pieces =
      isBent || !_impl->staysOnMesh()
          ? PhMesh3dResource::Pieces{{mesh->view(), {}}, {}}
          : mesh->piecesSeen(view.viewProjection * world, view.width,
                             view.height, view.meshError);
  pieces.each([&](const PhMesh3dResource::Piece &piece) {
    phDrawMeshMotion(commandBuffer, piece.view, view, world,
                     _impl->motion.previous(),
                     isBent ? _impl->bend.previous() : nullptr, piece.cut);
  });
}

void PhMeshRendererComponent3d::renderDepth3d(
    const PhDepthRender3dContext &context) {
  if (!_impl->castShadows && !context.forView)
    return;
  if (PhMesh3dResource *mesh = _impl->resolveMesh(*this)) {
    const PhMatrix4f world =
        node() ? node()->worldMatrix() : PhMatrix4f::Identity();
    PhMesh3dResource::Pieces pieces =
        piecesOf(*mesh, _impl->staysOnMesh(), context.viewProjection * world,
                 context.width, context.height, context);
    pieces.each([&](const PhMesh3dResource::Piece &piece) {
      phDrawMeshDepth(
          context.commandBuffer, piece.view, context.viewProjection, world,
          [&](size_t slot) { return _impl->drawnAt(slot); }, context.time,
          context.forView, context.mark, piece.cut);
    });
  }
}

PhAABB PhMeshRendererComponent3d::worldBounds() const {
  float reach = 0.0f;
  for (size_t slot = 0; slot < _impl->materials.size(); ++slot)
    if (const auto *material = _impl->drawnAt(slot))
      reach = std::max(reach, material->vertexReach());
  PhMesh3dResource *mesh =
      _impl->castShadows && reach > 0.0f ? _impl->resolveMesh(*this) : nullptr;
  if (!mesh || !mesh->localBounds().isValid())
    return {};
  PhAABB bounds = mesh->localBounds().transformed(node()->worldMatrix());
  const PhVector3f out(reach, reach, reach);
  bounds.expand(bounds.min - out);
  bounds.expand(bounds.max + out);
  return bounds;
}

PhAABB PhMeshRendererComponent3d::drawnBounds() const {
  if (!_impl->staysOnMesh())
    return {};
  const PhMesh3dResource *mesh = _impl->resolveMesh(*this);
  return mesh ? mesh->localBounds().transformed(node()->worldMatrix())
              : PhAABB{};
}

size_t PhMeshRendererComponent3d::depthTriangles() const {
  const PhMesh3dResource *mesh = _impl->resolveMesh(*this);
  return mesh ? mesh->indexCount() / 3 : 0;
}

void PhMeshRendererComponent3d::setCastShadows(bool castShadows) {
  if (_impl->castShadows == castShadows) {
    return;
  }
  _impl->castShadows = castShadows;
  notifyPropertyChanged("castShadows");
}

bool PhMeshRendererComponent3d::castShadows() const {
  return _impl->castShadows;
}

void PhMeshRendererComponent3d::setReceiveShadows(bool receiveShadows) {
  if (_impl->receiveShadows == receiveShadows) {
    return;
  }
  _impl->receiveShadows = receiveShadows;
  notifyPropertyChanged("receiveShadows");
}

bool PhMeshRendererComponent3d::receiveShadows() const {
  return _impl->receiveShadows;
}

void PhMeshRendererComponent3d::setShadowStrength(float strength) {
  strength = std::clamp(strength, 0.0f, 1.0f);
  if (_impl->shadowStrength == strength)
    return;
  _impl->shadowStrength = strength;
  notifyPropertyChanged("shadowStrength");
}

float PhMeshRendererComponent3d::shadowStrength() const {
  return _impl->shadowStrength;
}

float PhMeshRendererComponent3d::shadowStrengthTaken() const {
  return _impl->receiveShadows ? _impl->shadowStrength : 0.0f;
}

void PhMeshRendererComponent3d::setReceiveProjectors(bool receiveProjectors) {
  if (_impl->receiveProjectors == receiveProjectors) {
    return;
  }
  _impl->receiveProjectors = receiveProjectors;
  notifyPropertyChanged("receiveProjectors");
}

bool PhMeshRendererComponent3d::receiveProjectors() const {
  return _impl->receiveProjectors;
}

PH_REGISTRATION {
  // No nodePreset: the "Mesh" preset lives on PhMeshComponent3d, which pulls
  // this renderer in as a companion so a mesh node is drawable by default.
  PhType<PhMeshRendererComponent3d>("MeshRendererComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::TellsChanges)
      .property("castShadows", &PhMeshRendererComponent3d::castShadows,
                &PhMeshRendererComponent3d::setCastShadows)
      .property("receiveShadows", &PhMeshRendererComponent3d::receiveShadows,
                &PhMeshRendererComponent3d::setReceiveShadows)
      .property("shadowStrength", &PhMeshRendererComponent3d::shadowStrength,
                &PhMeshRendererComponent3d::setShadowStrength)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How dark the shadows on it are: 0 is as if there were none")
      .property("receiveProjectors",
                &PhMeshRendererComponent3d::receiveProjectors,
                &PhMeshRendererComponent3d::setReceiveProjectors)
      // Materials are stored as resource references (ids), resolved on load.
      // Imported model parts are published into the ResourceServer with stable
      // ids, so these edit as an ordinary object reference list in the
      // inspector. The mesh lives on the sibling PhMeshComponent3d.
      .property("materials", &PhMeshRendererComponent3d::materials,
                &PhMeshRendererComponent3d::setMaterials);
}

void PhMeshRendererComponent3d::onStart() {}

void PhMeshRendererComponent3d::onStop() {}
