#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>

class PhMesh3d;

// The shape of `mesh` for colliding with: its positions only, welded where
// they coincide, and simplified while no surface moves more than `error`
// (in the mesh's units, metres in a scene). A CAD part carries hundreds of
// thousands of triangles where a solver needs a few thousand, and every
// backend builds its hull or tree from all of them.
//
// Still too many after that (a part whose detail is all larger than `error`),
// it is reduced to about `maxTriangles` regardless, giving up its topology:
// a collider has no seams or UVs to keep. Returns the mesh itself when there
// is nothing to gain -- lines, or already small enough -- so a caller can
// tell by comparing.
PH_API std::shared_ptr<const PhMesh3d>
phSimplifyCollisionMesh(const std::shared_ptr<const PhMesh3d> &mesh,
                        float error, size_t maxTriangles = 4096);

// The same mesh with fewer triangles to draw, none of its surface moved more
// than `error`. Each sub-mesh keeps its material slot, and where two meet
// stays sealed.
//
// Corners are welded by position, texture coordinate and colour first: a
// flat-shaded export (STL) repeats every corner once per face, which leaves
// no edge to collapse. Normals are therefore made again: smooth across edges
// that bend less than `creaseDegrees`, sharp across the rest -- what a CAD
// part looks like, curved faces round and its edges crisp.
//
// `keep` is the share of its triangles that is enough: it stops there, whatever
// the error still allows. 0 goes as far as that does.
//
// Returns the mesh itself when that would not make it smaller, or for lines.
PH_API std::shared_ptr<PhMesh3d>
phSimplifyRenderMesh(const std::shared_ptr<PhMesh3d> &mesh, float error,
                     float creaseDegrees = 30.0f, float keep = 0.0f);
