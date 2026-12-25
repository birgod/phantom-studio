#include "PhShaderPatternNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhShaderWriter.hpp"

#include <format>

PhShaderVoronoiNode::PhShaderVoronoiNode() {
  setName("Voronoi");
  addInput("position", kAny);
  addInput("scale", "float");
  addInput("irregularity", "float");
  addOutput("distance", "float");
  addOutput("edge", "float");
  addOutput("cell", "float");
}
void PhShaderVoronoiNode::write(PhShaderWriter &out) const {
  const bool wired = out.wired("position");
  // A layer, or a UV, is flat, and there are a third as many cells to look at.
  const bool flat = wired ? out.widest({"position"}) == 2 : out.hasPictures();
  const std::string cells = out.local("cells");
  out.line(std::format(
      "PhGraphCells {} = phGraphVoronoi(({}) * ({}), {}, {});", cells,
      wired ? out.input("position", 3) : std::string("at.position"),
      out.input("scale", 1), out.input("irregularity", 1), flat ? 0 : 1));
  for (const char *part : {"distance", "edge", "cell"})
    out.set(part, 1, std::format("{}.{}", cells, part));
}

PhShaderShapeNode::PhShaderShapeNode() {
  setName("Shape");
  addInput("uv", "float2");
  addInput("center", "float2");
  addInput("extent", "float2");
  addInput("angle", "float");
  addInput("sides", "float");
  addInput("rounding", "float");
  addInput("softness", "float");
  addOutput("mask", "float");
  addOutput("distance", "float");
}
void PhShaderShapeNode::write(PhShaderWriter &out) const {
  const std::string place = std::format(
      "phGraphShapePlace({}, {}, {}), phGraphShapeReach({})", out.uv(),
      out.input("center", 2), out.input("angle", 1), out.input("extent", 2));
  std::string distance;
  switch (_shape) {
  case Shape::Ellipse:
    distance = std::format("phGraphEllipse({})", place);
    break;
  case Shape::Rectangle:
    distance = std::format("phGraphRectangle({}, {})", place,
                           out.input("rounding", 1));
    break;
  case Shape::Polygon:
    distance = std::format("phGraphPolygon({}, {}, {})", place,
                           out.input("sides", 1), out.input("rounding", 1));
    break;
  }
  out.set("distance", 1, distance);
  out.set("mask", 1,
          std::format("{}({}, {})",
                      out.hasPixels() ? "phGraphFill" : "phGraphHardFill",
                      out.local("out_distance"), out.input("softness", 1)));
}

PH_REGISTRATION {
  using Shape = PhShaderShapeNode::Shape;
  PhType<PhShaderVoronoiNode>("ShaderVoronoiNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "Cells, as of a giraffe, cracked mud or foam, at the position "
                "wired in or else the pixel's or the particle's: how far the "
                "middle of the one it is in is, how far its edge, and a random "
                "number of its own, 0 to 1. Both distances are in cells. On a "
                "layer, or with a UV wired in, they are flat; with three "
                "numbers they fill space, which costs three times as much, "
                "and the third can be the time, for cells that move.")
      .property("scale", &PhShaderVoronoiNode::scale,
                &PhShaderVoronoiNode::setScale)
      .meta(PhMeta::Description,
            "How many cells there are to a metre, or to a layer's height.")
      .property("irregularity", &PhShaderVoronoiNode::irregularity,
                &PhShaderVoronoiNode::setIrregularity)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "0 is a grid of squares.");
  PhType<PhShaderShapeNode>("ShaderShapeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "An ellipse, a rectangle or a polygon on the UV map or the "
                "layer: a mask, 1 inside it with a smooth edge, and how far "
                "outside it the pixel is, below 0 inside. An outline is where "
                "the size of that distance is small.")
      .beginEnum<Shape>("ShaderShape")
      .value("Ellipse", Shape::Ellipse)
      .value("Rectangle", Shape::Rectangle)
      .value("Polygon", Shape::Polygon)
      .endEnum()
      .property("shape", &PhShaderShapeNode::shape,
                &PhShaderShapeNode::setShape)
      .property("center", &PhShaderShapeNode::center,
                &PhShaderShapeNode::setCenter)
      .property("extent", &PhShaderShapeNode::extent,
                &PhShaderShapeNode::setExtent)
      .meta(PhMeta::Description,
            "How wide and how high it is, in heights of the layer or the UV "
            "map: the same twice is a circle or a square on a layer of any "
            "size. A polygon has its corners on the ellipse that wide and "
            "high.")
      .property("angle", &PhShaderShapeNode::angle,
                &PhShaderShapeNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Counterclockwise, as a layer turns.")
      .property("sides", &PhShaderShapeNode::sides,
                &PhShaderShapeNode::setSides)
      .meta(PhMeta::Min, 3.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "Of a polygon, which has a corner on top.")
      .property("rounding", &PhShaderShapeNode::rounding,
                &PhShaderShapeNode::setRounding)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Of the corners of a rectangle or a polygon: 0 is sharp, 1 as "
            "round as they get.")
      .property("softness", &PhShaderShapeNode::softness,
                &PhShaderShapeNode::setSoftness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How wide the mask's edge is, in the same heights. At 0 it is a "
            "pixel.");
}
