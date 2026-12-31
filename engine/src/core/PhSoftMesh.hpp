#pragma once

#include "core/PhMesh3d.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

// A mesh as something soft: points for a solver to move, few enough for it, and
// the mesh itself hung on them, to be drawn as they went.
class PH_API PhSoftMesh {
public:
  using Mesh = std::shared_ptr<PhMesh3d>;

  // What joins its points.
  enum class Form : uint8_t {
    Sheet, // triangles: its surface, open or closed
    Solid, // tetrahedra: all that is within it
    Rope,  // a line, from one end of it to the other
  };

  // Of about `points` points, and no more. A mesh that has fewer gets more
  // triangles to bend by, which look the same; one that has more is worked out
  // coarser than it is drawn. Vertices in one place are one point, so what is
  // cut along a seam or a hard edge does not come apart. Null where there is
  // nothing to make one of: no triangles, or no size.
  static std::shared_ptr<const PhSoftMesh> make(const PhMesh3d &mesh, Form form,
                                                int points);

  Form form() const { return _form; }
  const std::vector<PhVector3f> &points() const { return _points; }
  // Two, three or four of the points for each, by the form.
  const std::vector<uint32_t> &elements() const { return _elements; }
  // Where a picture on the mesh is at each point.
  const std::vector<PhVector2f> &texCoords() const { return _texCoords; }
  // How much there is of it: the area of a sheet, the volume of a solid and the
  // length of a rope.
  float extent() const { return _extent; }
  // Of a rope, half as thick as it is.
  float radius() const { return _radius; }
  // It is worked out coarser than it is drawn.
  bool isCoarser() const { return _isCoarser; }

  // The mesh with its points there, as many as points(). Its normals turn as
  // the surface does, so that a hard edge stays one; texture coordinates,
  // colours and material slots are the mesh's.
  Mesh drawn(std::span<const PhVector3f> points) const;
  // The vertices alone, in the place of `out`.
  void place(std::span<const PhVector3f> points,
             std::vector<PhMesh3d::Vertex> &out) const;
  const std::vector<uint32_t> &indices() const { return _indices; }
  const std::vector<PhMesh3d::PhSubMesh3d> &ranges() const { return _ranges; }

private:
  // What a place of the mesh hangs on: so much of each of these points, and so
  // far from there. Of a sheet that is along its normal, of a rope across it.
  struct Hold {
    std::array<uint32_t, 4> of{0, 0, 0, 0};
    std::array<float, 4> share{1.0f, 0.0f, 0.0f, 0.0f};
    PhVector3f away{0.0f, 0.0f, 0.0f};
  };

  bool makeSheet(int points);
  bool makeSolid(int points);
  bool makeRope(int points);
  std::vector<PhVector3f> normalsOf(std::span<const PhVector3f> places) const;

  Form _form = Form::Sheet;
  std::vector<PhVector3f> _points;
  std::vector<uint32_t> _elements;
  std::vector<PhVector2f> _texCoords;
  float _extent = 0.0f;
  float _radius = 0.0f;
  bool _isCoarser = false;

  // As it is drawn.
  std::vector<PhMesh3d::Vertex> _vertices;
  std::vector<uint32_t> _indices;
  std::vector<PhMesh3d::PhSubMesh3d> _ranges;
  std::vector<uint32_t> _placeOf; // by vertex
  std::vector<PhVector3f> _places;
  std::vector<PhVector3f> _normals; // of the places, at rest
  std::vector<Hold> _holds;         // of the places; empty: they are the points
};
