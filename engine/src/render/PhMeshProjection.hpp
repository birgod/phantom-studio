#pragma once

#include "core/PhImage.hpp"
#include "math/PhAABB.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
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
  struct Result;

  enum class Shading {
    Shaded, // grey clay lit from the upper left, edges outlined
    Depth,  // near is bright, far is dark
    Normal, // surface normal as RGB
  };

  struct View {
    PhVector3f direction = PhVector3f(0.0f, 0.0f, -1.0f); // the way it looks
    // Up in the picture. When it is parallel to direction (looking straight
    // down or up) -Z or +Z is up instead, as a top or bottom view has it.
    PhVector3f up = PhVector3f(0.0f, 1.0f, 0.0f);
    // The part of the mesh to show, in local coordinates. An invalid box shows
    // all of it. Surfaces outside the box are cut away, so a box also makes
    // sections.
    PhAABB region;
    int size = 768; // longest side of the image, px
    Shading shading = Shading::Shaded;
    bool grid = true; // a line every tenth of the width and height
  };

  struct Hit {
    PhVector2f pixel = PhVector2f::Zero(); // what was probed
    bool hit = false;
    PhVector3f position = PhVector3f::Zero(); // local
    PhVector3f normal = PhVector3f::Zero();   // local, facing the view
  };

  // False when the mesh has no triangles in the region or the view has no
  // direction.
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

  // The picture, its mapping, and the surface under each of `probes`.
  Result result(const std::vector<PhVector2f> &probes = {}) const;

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

// What a caller outside the process gets: everything needed to read the
// picture back into local coordinates.
struct PhMeshProjection::Result {
  std::shared_ptr<PhImage> image;
  float pixelSize = 0.0f;
  PhVector3f origin = PhVector3f::Zero();
  PhVector3f right = PhVector3f::Zero();
  PhVector3f down = PhVector3f::Zero();
  PhVector3f forward = PhVector3f::Zero();
  PhAABB region;
  std::vector<Hit> probes;
};
