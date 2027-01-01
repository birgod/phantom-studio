#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "core/PhColor.hpp"
#include "core/PhUvPlacement.hpp"

#include <memory>
#include <optional>

class PhMesh3d;

// A colour a file gives as light, as an unlit material and the vertex colours
// of what wears one are given: as it is seen.
PhColor phColorAsSeen(const PhColor &light);

// How the one map of an unlit material lies, of what `worn` has.
PhUvPlacement phDecodedMeshPlacement(const Ph3dDecodeMaterial &worn);

// A primitive's geometry as the engine holds it. What is `unlit` has its
// colours as seen, and its one map lies as its coordinates say: as that.
std::shared_ptr<PhMesh3d>
phMeshFromDecoded(const Ph3dDecodeMesh &decoded,
                  const std::optional<PhUvPlacement> &unlit);
