#pragma once

#include "core/PhMesh3d.hpp"
#include "reflection/PhApi.hpp"

#include <string>

// A mesh as a binary glTF (.glb): one node, one mesh of triangles with
// positions, normals and vertex colours, one plain material that shows the
// colours. What a mesh made in the engine (a scanned room) is kept as, and
// opened by Blender, a viewer, or the engine again.
//
// glTF is right handed with Y up: the inverse of ph3dMirrorDepth goes out
// (depth negated, triangles wound the other way), so the engine's own glTF
// reading brings back the mesh as it was.
//
// `path` takes virtual prefixes; the file is replaced whole
// (phWriteFileAtomically). False with the reason in `error`.
PH_API bool phWriteGlb(const PhMesh3d &mesh, const std::string &path,
                       std::string &error);
