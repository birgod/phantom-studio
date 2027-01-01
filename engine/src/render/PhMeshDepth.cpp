#include "render/PhMeshDepth.hpp"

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
#include "render/PhCutoutShader.hpp"
#include "render/PhMeshPlacements.hpp"
#include "render/PhMeshVertices.hpp"
#include "render/PhVertexOffset.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <string>

namespace {

// How many of a mesh one draw has.
enum class Copies { One, Several, Placed };

// At once, by projector_depth.vert.hlsl.
constexpr size_t kMostAtOnce = 32;
struct SeveralBlock {
  float viewProjection[16];
  float models[kMostAtOnce][16];
};

struct PipelineCache {
  // [PhMeshVertexLayout][Cut][Copies]
  std::array<std::array<std::array<PhVertexOffset::Made, 3>, 3>, 2> entries;
  // The server whose teardown this cache is hooked into; null once torn down.
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

// What of a vertex the shader takes.
enum class Takes { Position, Uv, SecondUv, All, AllAndFirst, AllAndSecond };

// Whether a mesh is drawn with holes, and by which of its texture coordinates.
enum class Cut { None, ByFirstSet, BySecondSet };

// Must match surface_mark.frag.hlsl's.
struct ShareBlock {
  float uvAxes[4];
  float share[4];
  uint32_t mark[4];
};

// What a shader takes that a material gives, of a mesh that has second texture
// coordinates or has none.
Takes takenBy(const PhVertexOffset &vertices, bool hasSecond) {
  return !vertices.secondTexCoords ? Takes::All
         : hasSecond               ? Takes::AllAndSecond
                                   : Takes::AllAndFirst;
}

std::string pipelineName(bool placed, Takes takes, PhMeshVertexLayout layout) {
  return std::string(placed ? "depth placed" : "depth") +
         (takes == Takes::AllAndSecond ? " second" : "") +
         (layout == PhMeshVertexLayout::Packed ? " packed" : "");
}

// The rest of a pipeline into a depth map, for a shader that is there.
PhVertexOffset::Made depthPipelineOf(std::unique_ptr<PhGpuShader> shader,
                                     Takes takes, PhMeshVertexLayout layout) {
  auto &device = *PhEngine::instance().getSubsystem<PhGpuServer>().device();
  if (!shader->create() || !shader->isValid())
    return {};

  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.topology = PhGpuPrimitiveTopology::TriangleList;
  phLeaveMark(desc);
  desc.sampleCount = PhGpuSampleCount::Count1;
  desc.depthTestEnable = true;
  desc.depthWriteEnable = true;
  desc.depthCompareOp = PhGpuCompareOp::Less;
  desc.depthAttachmentFormat = PhGpuTextureFormat::D32F;

  using Part = PhMeshVertexPart;
  switch (takes) {
  case Takes::Position:
    phTakeMeshVertices(desc, layout, {Part::Position});
    break;
  case Takes::Uv:
    phTakeMeshVertices(desc, layout, {Part::Position, Part::TexCoord});
    break;
  case Takes::SecondUv: {
    phTakeMeshVertices(desc, layout, {Part::Position});
    desc.vertexBindings.push_back(
        {1, sizeof(PhVector2f), PhGpuVertexInputRate::Vertex});
    desc.vertexAttributes.push_back({1, 1, PhGpuVertexFormat::Float2, 0});
    break;
  }
  case Takes::All:
    phTakeMeshVertices(desc, layout);
    break;
  case Takes::AllAndFirst:
  case Takes::AllAndSecond:
    phTakeMeshVertices(desc, layout);
    phTakeSecondTexCoords(desc, takes == Takes::AllAndSecond);
    break;
  }

  auto pipeline = device.newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create())
    return {};
  return {std::move(shader), std::move(pipeline)};
}

PhGpuPipeline *movedDepthPipeline(const PhVertexOffset &offset, bool placed,
                                  Takes takes, PhMeshVertexLayout layout) {
  return offset.pipeline(pipelineName(placed, takes, layout), [&] {
    auto &device = *PhEngine::instance().getSubsystem<PhGpuServer>().device();
    auto shader = device.newShader();
    if (!offset.load(*shader, placed) ||
        !shader->loadFragmentBytecodeFromFile(
            "exe://shader/projector_depth.frag.spv"))
      return PhVertexOffset::Made();
    return depthPipelineOf(std::move(shader), takes, layout);
  });
}

PhGpuPipeline *cutDepthPipeline(const PhCutoutShader &cutout, bool placed,
                                Takes takes, PhMeshVertexLayout layout) {
  return PhVertexOffset::pipelineOf(
      cutout.shader, pipelineName(placed, takes, layout), [&] {
        auto shader = PhEngine::instance()
                          .getSubsystem<PhGpuServer>()
                          .device()
                          ->newShader();
        return cutout.load(*shader, placed)
                   ? depthPipelineOf(std::move(shader), takes, layout)
                   : PhVertexOffset::Made();
      });
}

// For what is seen through, by its share.
PhGpuPipeline *shareDepthPipeline(const PhVertexOffset &vertices, bool placed,
                                  PhMeshVertexLayout layout) {
  const Takes takes = takenBy(vertices, vertices.secondTexCoords);
  return vertices.pipeline("share " + pipelineName(placed, takes, layout), [&] {
    auto shader =
        PhEngine::instance().getSubsystem<PhGpuServer>().device()->newShader();
    shader->setFragmentSamplerCount(1);
    shader->setFragmentUniformBufferCount(1);
    return vertices.load(*shader, placed) &&
                   shader->loadFragmentBytecodeFromFile(
                       vertices.secondTexCoords
                           ? "exe://shader/surface_mark_uv2.frag.spv"
                           : "exe://shader/surface_mark.frag.spv")
               ? depthPipelineOf(std::move(shader), takes, layout)
               : PhVertexOffset::Made();
  });
}

PhGpuPipeline *depthPipeline(Cut cut, Copies copies,
                             PhMeshVertexLayout layout) {
  const bool cutout = cut != Cut::None;
  PipelineCache &cache = pipelineCache();
  auto &entry =
      cache.entries[static_cast<size_t>(layout)][static_cast<size_t>(cut)]
                   [static_cast<size_t>(copies)];
  if (entry.pipeline && entry.pipeline->isValid())
    return entry.pipeline.get();

  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return nullptr;
  // The cache outlives the server, whose device its pipelines belong to.
  if (cache.teardownServer != server) {
    cache.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      pipelineCache().entries = {};
      pipelineCache().teardownServer = nullptr;
    });
  }

  auto shader = server->device()->newShader();
  const std::string name =
      std::string("exe://shader/projector_depth") + (cutout ? "_cutout" : "");
  if (!shader->loadVertexBytecodeFromFile(name +
                                          (copies == Copies::Placed ? "_placed"
                                           : copies == Copies::Several
                                               ? "_instanced"
                                               : "") +
                                          ".vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(name + ".frag.spv"))
    return nullptr;
  shader->setVertexUniformBufferCount(1);
  shader->setVertexStorageBufferCount(copies == Copies::Placed ? 2 : 0);
  shader->setFragmentSamplerCount(cutout ? 1 : 0);
  shader->setFragmentUniformBufferCount(cutout ? 1 : 0);
  entry = depthPipelineOf(std::move(shader),
                          cut == Cut::BySecondSet  ? Takes::SecondUv
                          : cut == Cut::ByFirstSet ? Takes::Uv
                                                   : Takes::Position,
                          layout);
  return entry.pipeline.get();
}

bool fadesShadow(const PhMaterial3dResource *material) {
  return material && material->isTransparent() && material->translucentShadow();
}

// How much light `material` keeps, where `share` is how much of a point it
// covers.
PhMaterial3dResource::Share shareOfLight(const PhMaterial3dResource &material,
                                         PhMaterial3dResource::Share share) {
  // Light goes through it, and its opacity counts for nothing.
  if (share.isWhole && share.cutoff <= 0.0f) {
    share.texture = nullptr;
    share.alpha = 1.0f;
  }
  share.alpha *= 1.0f - std::clamp(material.lightThrough(), 0.0f, 1.0f);
  share.isWhole = false;
  // Either side of it does.
  share.isOneSided = false;
  return share;
}

// Several `models` only of what phDrawMeshDepth draws at once; none with
// `placements`.
void drawMeshDepth(
    PhGpuCommandBuffer &commands, const PhMesh3dResource::View &mesh,
    const PhMatrix4f &viewProjection, std::span<const PhMatrix4f> models,
    const PhMeshPlacements *placements,
    const std::function<const PhMaterial3dResource *(size_t slot)> &materialAt,
    double time, bool opaqueOnly, std::optional<PhMark> mark, bool mirrored,
    const PhMeshCut &cut) {
  if (!mesh || mesh.mesh().topology() != PhMesh3d::Topology::Triangles)
    return;
  auto *vertices = mesh.vertexBuffer();
  auto *indices = mesh.indexBuffer();
  if (!vertices || !indices)
    return;
  const PhMeshVertexLayout layout = mesh.vertexLayout();
  commands.bindVertexBuffer(0, *vertices, 0);
  commands.bindIndexBuffer(*indices, 0, false);

  const Copies copies = placements          ? Copies::Placed
                        : models.size() > 1 ? Copies::Several
                                            : Copies::One;
  const uint32_t count =
      placements ? placements->count : static_cast<uint32_t>(models.size());
  std::optional<Cut> bound; // none after a shader of its own
  const auto draw = [&](size_t subMesh, size_t slot, uint32_t indexCount,
                        uint32_t firstIndex, int32_t vertexOffset) {
    // Cut out by the slot's material where it says so and its texture is up;
    // else solid, as before it is.
    const auto *material = materialAt(slot);
    const bool isSeenThrough = material && material->isTransparent();
    if (opaqueOnly && isSeenThrough && !mark)
      return;
    const auto drawIndexed = [&] {
      cut.each(subMesh, firstIndex, indexCount,
               [&](uint32_t first, uint32_t some) {
                 mesh.draw(commands, some, count, first, vertexOffset);
               });
    };
    auto *const ownSecond = mesh.secondTexCoordBuffer();
    const auto bindVertices = [&](const PhVertexOffset &vertices) {
      if (vertices.secondTexCoords && ownSecond)
        commands.bindVertexBuffer(1, *ownSecond, 0);
      if (placements)
        vertices.bind(commands, viewProjection, *placements);
      else
        vertices.bind(commands, viewProjection, models.front());
    };
    // Into a light's map, one that is not to keep all of the light.
    const bool fades = !mark && !opaqueOnly && fadesShadow(material);
    const PhMark own =
        fades ? PhMark{PhMark::kByPattern} : mark.value_or(PhMark());
    // A number of its own, for what lies over other parts of the same mesh.
    const PhMaterial3dResource::ShareOf shareOf{
        own.picture, own.thing * 256 + static_cast<uint32_t>(slot), mirrored,
        fades};
    if (isSeenThrough && (mark || fades))
      if (auto share = material->share()) {
        if (fades)
          *share = shareOfLight(*material, std::move(*share));
        auto *const second = share->placement.uvSet == 1 ? ownSecond : nullptr;
        // A map that lies by coordinates the mesh does not have is not there.
        const auto map = PhVertexOffset::bound(
            share->placement.uvSet == 1 && !second ? nullptr : share->texture);
        PhVertexOffset still;
        still.shader = second ? PhVertexOffset::kStillObjectSecond
                              : PhVertexOffset::kStillObject;
        still.secondTexCoords = second != nullptr;
        auto *pipeline =
            shareDepthPipeline(still, placements != nullptr, layout);
        if (!pipeline || !map)
          return;
        commands.bindGraphicsPipeline(*pipeline);
        bindVertices(still);
        commands.bindFragmentSampler(0, *map->gpuTexture(), *map->gpuSampler());
        const auto axes = share->placement.axes();
        ShareBlock block;
        std::copy_n(axes.data(), 4, block.uvAxes);
        block.share[0] = share->placement.offset.x();
        block.share[1] = share->placement.offset.y();
        block.share[2] = share->cutoff;
        block.share[3] = share->alpha;
        block.mark[0] = shareOf.picture;
        block.mark[1] = shareOf.number;
        block.mark[2] = !share->isOneSided ? 0 : mirrored ? 2 : 1;
        block.mark[3] = share->isWhole ? 1 : 0;
        commands.pushFragmentUniformData(
            0, PhByteArray(reinterpret_cast<const uint8_t *>(&block),
                           sizeof(block)));
        bound.reset();
        drawIndexed();
        return;
      }
    if (const auto cutout = !material ? nullptr
                            : isSeenThrough && (mark || fades)
                                ? material->shareShader(time, shareOf)
                                : material->cutoutShader(time))
      if (auto *pipeline =
              cutDepthPipeline(*cutout, placements != nullptr,
                               takenBy(cutout->vertices, ownSecond), layout)) {
        commands.bindGraphicsPipeline(*pipeline);
        bindVertices(cutout->vertices);
        cutout->bind(commands);
        bound.reset();
        drawIndexed();
        return;
      }
    if (const auto offset = material ? material->vertexOffset(time) : nullptr) {
      auto *pipeline = movedDepthPipeline(*offset, placements != nullptr,
                                          takenBy(*offset, ownSecond), layout);
      if (!pipeline)
        return;
      commands.bindGraphicsPipeline(*pipeline);
      bindVertices(*offset);
      bound.reset();
      drawIndexed();
      return;
    }
    const auto cutout = material ? material->shadowCutout() : std::nullopt;
    auto *texture = cutout && cutout->texture && cutout->texture->isGpuReady()
                        ? cutout->texture->gpuTexture()
                        : nullptr;
    auto *sampler = texture ? cutout->texture->gpuSampler() : nullptr;
    // A map that lies by coordinates the mesh does not have is not there.
    const bool second = cutout && cutout->placement.uvSet == 1;
    auto *secondTexCoords = second ? ownSecond : nullptr;
    const Cut cut = !texture || !sampler || (second && !secondTexCoords)
                        ? Cut::None
                    : second ? Cut::BySecondSet
                             : Cut::ByFirstSet;
    if (bound != cut) {
      PhGpuPipeline *pipeline = depthPipeline(cut, copies, layout);
      if (!pipeline)
        return;
      commands.bindGraphicsPipeline(*pipeline);
      if (copies == Copies::Several) {
        SeveralBlock block{};
        std::copy_n(viewProjection.data(), 16, block.viewProjection);
        for (size_t i = 0; i < models.size(); ++i)
          std::copy_n(models[i].data(), 16, block.models[i]);
        commands.pushVertexUniformData(
            0, PhByteArray(reinterpret_cast<const uint8_t *>(&block),
                           sizeof(block)));
      } else {
        const PhMatrix4f transform = copies == Copies::Placed
                                         ? viewProjection
                                         : viewProjection * models.front();
        // The second half is of those that are placed.
        struct {
          float viewProjection[16];
          uint32_t posing[4] = {};
        } block;
        std::copy_n(transform.data(), 16, block.viewProjection);
        if (placements) {
          block.posing[0] = placements->joints;
          block.posing[1] = placements->jointsAt;
        }
        commands.pushVertexUniformData(
            0, PhByteArray(reinterpret_cast<const uint8_t *>(&block),
                           placements ? sizeof(block) : 16 * sizeof(float)));
      }
      if (placements)
        commands.bindVertexStorageBuffers(
            0, {{placements->buffer, placements->boundPoses()}});
      if (secondTexCoords)
        commands.bindVertexBuffer(1, *secondTexCoords, 0);
      bound = cut;
    }
    if (cut != Cut::None) {
      commands.bindFragmentSampler(0, *texture, *sampler);
      const auto axes = cutout->placement.axes();
      const PhVector2f &offset = cutout->placement.offset;
      const float block[8] = {axes[0],        axes[1],      axes[2],
                              axes[3],        offset.x(),   offset.y(),
                              cutout->cutoff, cutout->alpha};
      commands.pushFragmentUniformData(
          0,
          PhByteArray(reinterpret_cast<const uint8_t *>(block), sizeof(block)));
    }
    drawIndexed();
  };

  const auto &subMeshes = mesh.mesh().subMeshes();
  // Every slot draws the whole mesh: a hole only where all of them have one
  // would need them together, so the first slot's material says.
  if (subMeshes.empty())
    draw(0, 0, mesh.mesh().indexCount(), 0, 0);
  for (size_t i = 0; i < subMeshes.size(); ++i)
    draw(i, subMeshes[i].materialSlotIndex, subMeshes[i].indexCount,
         subMeshes[i].firstIndex, subMeshes[i].vertexOffset);
}

} // namespace

void phLeaveMark(PhGpuGraphicsPipelineDesc &pipeline) {
  pipeline.colorAttachmentFormats = {PhGpuTextureFormat::R8};
  pipeline.blendEnable = true;
  pipeline.srcColorBlendFactor = pipeline.srcAlphaBlendFactor =
      PhGpuBlendFactor::Constant;
  pipeline.dstColorBlendFactor = pipeline.dstAlphaBlendFactor =
      PhGpuBlendFactor::Zero;
}

void phDrawMeshDepth(
    PhGpuCommandBuffer &commands, const PhMesh3dResource::View &mesh,
    const PhMatrix4f &viewProjection, const PhMatrix4f &model,
    const std::function<const PhMaterial3dResource *(size_t slot)> &materialAt,
    double time, bool opaqueOnly, std::optional<PhMark> mark,
    const PhMeshCut &cut) {
  if (!cut.isNothing())
    drawMeshDepth(commands, mesh, viewProjection, {&model, 1}, nullptr,
                  materialAt, time, opaqueOnly, mark,
                  model.determinant() < 0.0f, cut);
}

void phDrawMeshDepth(PhGpuCommandBuffer &commands,
                     const PhMesh3dResource::View &mesh,
                     const PhMatrix4f &viewProjection,
                     std::span<const PhMatrix4f> models,
                     const PhMaterial3dResource *material, double time) {
  const bool isAlone =
      material && (fadesShadow(material) || material->cutoutShader(time) ||
                   material->vertexOffset(time));
  const size_t most = isAlone ? 1 : kMostAtOnce;
  for (; !models.empty();
       models = models.subspan(std::min(most, models.size())))
    drawMeshDepth(commands, mesh, viewProjection,
                  models.first(std::min(most, models.size())), nullptr,
                  [&](size_t) { return material; }, time, false, {}, false, {});
}

void phDrawMeshDepth(
    PhGpuCommandBuffer &commands, const PhMesh3dResource::View &mesh,
    const PhMatrix4f &viewProjection, const PhMeshPlacements &placements,
    const std::function<const PhMaterial3dResource *(size_t slot)> &materialAt,
    double time, bool opaqueOnly, std::optional<PhMark> mark, bool mirrored) {
  if (placements)
    drawMeshDepth(commands, mesh, viewProjection, {}, &placements, materialAt,
                  time, opaqueOnly, mark, mirrored, {});
}

bool phIsPlainInDepth(const PhMaterial3dResource &material, double time) {
  return !fadesShadow(&material) && !material.cutoutShader(time) &&
         !material.vertexOffset(time) && !material.shadowCutout();
}

void phCombineMeshDepth(uint64_t &signature,
                        const PhMaterial3dResource &material, double time) {
  const bool fades = fadesShadow(&material);
  PhHash::combine(signature, fades);
  if (const auto shader =
          fades ? material.shareShader(time, {PhMark::kByPattern}) : nullptr)
    return shader->combine(signature);
  if (const auto cutout = material.cutoutShader(time))
    return cutout->combine(signature);
  if (const auto offset = material.vertexOffset(time))
    offset->combine(signature);
  auto cutout = material.shadowCutout();
  if (fades)
    if (auto share = material.share())
      cutout = shareOfLight(material, std::move(*share));
  if (!cutout)
    return;
  PhHash::combine(signature,
                  reinterpret_cast<uintptr_t>(cutout->texture.get()));
  PhHash::combine(signature, cutout->texture && cutout->texture->isGpuReady());
  const PhUvPlacement &lies = cutout->placement;
  const float values[8] = {cutout->cutoff,  cutout->alpha,
                           lies.scale.x(),  lies.scale.y(),
                           lies.offset.x(), lies.offset.y(),
                           lies.rotation,   static_cast<float>(lies.uvSet)};
  PhHash::combineFloats(signature, values, 8);
}
