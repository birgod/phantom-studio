#pragma once

#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMark.hpp"
#include "resource/3d/PhMesh3dResource.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <span>

class PhGpuCommandBuffer;
class PhMaterial3dResource;
struct PhGpuGraphicsPipelineDesc;
struct PhMeshPlacements;

// What a pipeline into a depth map leaves in the colour beside it, an R8: the
// blend constant, by which whoever draws tells things apart (PhViewPasses).
// Its shader gives one.
PH_API void phLeaveMark(PhGpuGraphicsPipelineDesc &pipeline);

// A mesh into a depth map -- a light's, a projector's -- in the pass that is
// open: solid, or with the holes the material of each slot says
// (PhMaterial3dResource::shadowCutout, cutoutShader), and its vertices where
// that moves them
// at `time` (vertexOffset). Lines occlude nothing. `opaqueOnly` leaves out what
// is seen through; with a `mark` that is there by its share, all of a point
// where its material does not say how much (PhMaterial3dResource::share). `cut`
// is what of the mesh is drawn.
PH_API void phDrawMeshDepth(
    PhGpuCommandBuffer &commands, const PhMesh3dResource::View &mesh,
    const PhMatrix4f &viewProjection, const PhMatrix4f &model,
    const std::function<const PhMaterial3dResource *(size_t slot)> &materialAt,
    double time, bool opaqueOnly = false, std::optional<PhMark> mark = {},
    const PhMeshCut &cut = {});

// One copy by each of `models`, of a mesh of one part and with one material:
// many at once, where that has no shader of its own there.
PH_API void phDrawMeshDepth(PhGpuCommandBuffer &commands,
                            const PhMesh3dResource::View &mesh,
                            const PhMatrix4f &viewProjection,
                            std::span<const PhMatrix4f> models,
                            const PhMaterial3dResource *material, double time);

// All the copies `placements` says at once; `mirrored` as phDrawPlacedMesh has
// it.
PH_API void phDrawMeshDepth(
    PhGpuCommandBuffer &commands, const PhMesh3dResource::View &mesh,
    const PhMatrix4f &viewProjection, const PhMeshPlacements &placements,
    const std::function<const PhMaterial3dResource *(size_t slot)> &materialAt,
    double time, bool opaqueOnly = false, std::optional<PhMark> mark = {},
    bool mirrored = false);

// Whether a mesh is there as if it had no material at all: neither holes nor
// vertices that are moved.
PH_API bool phIsPlainInDepth(const PhMaterial3dResource &material, double time);

// Of what `material` does to a mesh there: a texture that comes up, a cutoff
// that moves, an offset that reads the clock.
PH_API void phCombineMeshDepth(uint64_t &signature,
                               const PhMaterial3dResource &material,
                               double time);
