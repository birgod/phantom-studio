#pragma once

#include "reflection/PhApi.hpp"
#include "resource/graph/PhCompiledGraphResource.hpp"

#include <string>

// A shape made of nodes. It may end in either of two outputs, or in both:
//
// A Geometry Output has points, faces and copies, each node making some of
// those that come into it. It is worked out on the CPU, once for every change,
// and is a mesh then (PhGeometryMaker, PhGeometryGraphComponent3d).
//
// A Solid Output has how far each place is from the shape, and what it is made
// of there. Shapes flow into one another, are cut out of one another and repeat
// without end, with no mesh of any of it: made into a shader that goes along
// the ray of each pixel until it is there (PhSolidComponent3d). There is a
// program() only for this one.
//
// Lengths are metres in the shape's own space, +Y up. Its colours are linear
// light, as a surface's are.
class PH_API PhGeometryGraphResource : public PhCompiledGraphResource {
public:
  PhGeometryGraphResource();
  ~PhGeometryGraphResource() override;

  static constexpr const char *kFamily = "geometryGraph";
  std::string graphFamily() const override { return kFamily; }

  // Whether a graph of this model is one that shows a solid.
  static bool hasSolid(const PhArchive &model);
  // Whether it is one that comes to a geometry.
  static bool hasGeometry(const PhArchive &model);
  // What of it is made into a shader: where it has no Solid Output, what is
  // wired into a Solid to Mesh is measured by the shader of one.
  static PhArchive asShader(const PhArchive &model);
  // Whether that is made of the mesh of the node it is used on.
  static bool startsFromMesh(const PhArchive &model);
  // What its Graph Input declares, for whoever makes the geometry, as
  // parameters() lists it for the solid.
  PhVariant declared() const;

  // What a new one's file holds (PhMeta::NewFile): a box with holes in it, or,
  // as "Solid", a ball that flows into a box.
  static std::string newFile(const std::string &variant);
};
