#pragma once

#include "PhAABB.hpp"
#include "PhApi.hpp"
#include "PhImage.hpp"
#include "PhVector.hpp"
#include <optional>
#include <vector>

class PhMesh3d;

// An orthographic picture of a mesh in its own coordinates, drawn on the CPU so
// every pixel maps back to an exact local position. It is how an agent finds a
// feature that has no name in the file -- a projector's lens, a mounting hole:
// it reads where the feature is in the picture, and the mapping (or probe())
// turns that into coordinates.
//
// CPU rather than the GPU renderer because the mapping has to be exact and the
// region arbitrary; a mesh of a million triangles still takes a fraction of a
// second.
class PH_API PhMeshProjection {
public:
  enum class Shading {
    Shaded, // grey clay lit from the upper left, edges outlined
    Depth,  // near is bright, far is dark
    Normal, // surface normal as RGB
  };

  struct View {
    PhVector3f direction = PhVector3f(0.0f, 0.0f, -1.0f); // the way it looks
    PhVector3f up = PhVector3f(0.0f, 1.0f, 0.0f);
    // The part of the mesh to show, in local coordinates. Unset shows all of
    // it. Surfaces outside the box are cut away, so a box also makes sections.
    std::optional<PhAABB> region;
    int size = 768; // longest side of the image, px
    Shading shading = Shading::Shaded;
    bool grid = true; // a line every tenth of the width and height
  };

  struct Hit {
    bool hit = false;
    PhVector3f position = PhVector3f::Zero(); // local
    PhVector3f normal = PhVector3f::Zero();   // local, facing the view
  };

  // False when the mesh has no triangles in the region or the view is
  // degenerate (direction parallel to up).
  bool render(const PhMesh3d &mesh, const View &view);

  const PhImage &image() const { return _image; }

  // local = origin + x * right + y * down + depth * forward, for image
  // coordinates x, y (pixels from the top-left corner) and a depth measured
  // from the front of the region.
  const PhVector3f &origin() const { return _origin; }
  const PhVector3f &right() const { return _right; }
  const PhVector3f &down() const { return _down; }
  const PhVector3f &forward() const { return _forward; }
  float pixelSize() const { return _pixelSize; }
  const PhAABB &region() const { return _region; }

  // The surface under an image position.
  Hit probe(float x, float y) const;

private:
  PhImage _image;
  int _width = 0;
  int _height = 0;
  std::vector<float> _depth; // along forward, from the front; +inf = nothing
  std::vector<PhVector3f> _normals;
  PhVector3f _origin = PhVector3f::Zero();
  PhVector3f _right = PhVector3f::Zero();
  PhVector3f _down = PhVector3f::Zero();
  PhVector3f _forward = PhVector3f::Zero();
  float _pixelSize = 0.0f;
  PhAABB _region;
};
