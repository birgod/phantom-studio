#pragma once

#include "render/PhMeshPlacements.hpp"
#include "resource/3d/PhMesh3dResource.hpp"

#include <cstddef>
#include <functional>

class PhSurfaceMaterial3dResource;
struct PhRender3dContext;

// All the copies `placements` says of a mesh, in the pass that is open: those
// of its parts whose material belongs to that pass. A mesh in parts is drawn
// with the material of each part's slot; one without, once with each of the
// first `slots`. `mirrored`: the copies are the other way round.
void phDrawPlacedMesh(
    const PhRender3dContext &context, const PhMesh3dResource::View &mesh,
    const PhMeshPlacements &placements, bool mirrored, size_t slots,
    const std::function<PhSurfaceMaterial3dResource *(size_t slot)>
        &materialAt);
