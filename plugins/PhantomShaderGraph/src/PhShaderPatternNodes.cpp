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
  addInput("turn", "float");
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
      "PhGraphCells {} = phGraphVoronoi(({}) * ({}), {}, {}, {});", cells,
      wired ? out.input("position", 3) : std::string("at.position"),
      out.input("scale", 1), out.input("irregularity", 1), out.input("turn", 1),
      flat ? 0 : 1));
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
  addInput("inner", "float");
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
  case Shape::Star:
    distance =
        std::format("phGraphStar({}, {}, {}, {})", place, out.input("sides", 1),
                    out.input("inner", 1), out.input("rounding", 1));
    break;
  }
  out.set("distance", 1, distance);
  out.set("mask", 1,
          std::format("{}({}, {})",
                      out.hasPixels() ? "phGraphFill" : "phGraphHardFill",
                      out.local("out_distance"), out.input("softness", 1)));
}

PhShaderTilesNode::PhShaderTilesNode() {
  setName("Tiles");
  addInput("uv", "float2");
  addInput("count", "float");
  addInput("ratio", "float");
  addInput("gap", "float");
  addOutput("mask", "float");
  addOutput("uv", "float2");
  addOutput("edge", "float");
  addOutput("cell", "float");
}
void PhShaderTilesNode::write(PhShaderWriter &out) const {
  const std::string tile = out.local("tile");
  out.line(std::format(
      "PhGraphTile {} = {};", tile,
      _layout == Layout::Hexagons
          ? std::format("phGraphHexagons({}, {})", out.uv(),
                        out.input("count", 1))
          : std::format("phGraphBricks({}, {}, {}, {})", out.uv(),
                        out.input("count", 1), out.input("ratio", 1),
                        _layout == Layout::Bricks ? "0.5" : "0.0")));
  out.set("uv", 2, tile + ".uv");
  out.set("edge", 1, tile + ".edge");
  out.set("cell", 1, tile + ".cell");
  out.set("mask", 1,
          std::format("{}({} * 0.5 - {}.edge, 0.0)",
                      out.hasPixels() ? "phGraphFill" : "phGraphHardFill",
                      out.input("gap", 1), tile));
}

PhShaderTruchetNode::PhShaderTruchetNode() {
  setName("Truchet");
  addInput("uv", "float2");
  addInput("count", "float");
  addInput("lineWidth", "float");
  addOutput("mask", "float");
  addOutput("distance", "float");
}
void PhShaderTruchetNode::write(PhShaderWriter &out) const {
  out.set("distance", 1,
          std::format("phGraphTruchet({}, {}, {})", out.uv(),
                      out.input("count", 1), _seed));
  out.set("mask", 1,
          std::format("{}({} - {} * 0.5, 0.0)",
                      out.hasPixels() ? "phGraphFill" : "phGraphHardFill",
                      out.local("out_distance"), out.input("lineWidth", 1)));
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
                "numbers they fill space, which costs three times as much.")
      .property("scale", &PhShaderVoronoiNode::scale,
                &PhShaderVoronoiNode::setScale)
      .meta(PhMeta::Description,
            "How many cells there are to a metre, or to a layer's height.")
      .property("irregularity", &PhShaderVoronoiNode::irregularity,
                &PhShaderVoronoiNode::setIrregularity)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "0 is a grid of squares.")
      .property("turn", &PhShaderVoronoiNode::turn,
                &PhShaderVoronoiNode::setTurn)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far the middles have gone round, each about its place: a Time "
            "wired in has the cells move, and after 1 they are all back where "
            "they were.");
  PhType<PhShaderShapeNode>("ShaderShapeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(
          PhMeta::Description,
          "An ellipse, a rectangle, a polygon or a star on the UV map or "
          "the layer: a mask, 1 inside it with a smooth edge, and how far "
          "outside it the pixel is, below 0 inside. An outline is where "
          "the size of that distance is small.")
      .beginEnum<Shape>("ShaderShape")
      .value("Ellipse", Shape::Ellipse)
      .value("Rectangle", Shape::Rectangle)
      .value("Polygon", Shape::Polygon)
      .value("Star", Shape::Star)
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
            "size. A polygon and a star have their corners on the ellipse "
            "that wide and high.")
      .property("angle", &PhShaderShapeNode::angle,
                &PhShaderShapeNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Counterclockwise, as a layer turns.")
      .property("sides", &PhShaderShapeNode::sides,
                &PhShaderShapeNode::setSides)
      .meta(PhMeta::Min, 3.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "Of a polygon, or how many points a star has. One of them is on "
            "top.")
      .property("inner", &PhShaderShapeNode::inner,
                &PhShaderShapeNode::setInner)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far from the middle a star's corners between its points are, "
            "as a part of how far the points are: 0.38 has five points drawn "
            "in one line.")
      .property("rounding", &PhShaderShapeNode::rounding,
                &PhShaderShapeNode::setRounding)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Of the corners of a rectangle, a polygon or a star: 0 is sharp, "
            "1 as round as they get.")
      .property("softness", &PhShaderShapeNode::softness,
                &PhShaderShapeNode::setSoftness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How wide the mask's edge is, in the same heights. At 0 it is a "
            "pixel.");
  using Layout = PhShaderTilesNode::Layout;
  PhType<PhShaderTilesNode>("ShaderTilesNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "Tiles, bricks or a honeycomb on the UV map or the layer: a "
                "mask, 1 on a tile and 0 between them, a UV of each tile's "
                "own, how far its edge is, and a random number of its own, 0 "
                "to 1.")
      .beginEnum<Layout>("ShaderTileLayout")
      .value("Grid", Layout::Grid)
      .value("Bricks", Layout::Bricks)
      .value("Hexagons", Layout::Hexagons)
      .endEnum()
      .property("layout", &PhShaderTilesNode::layout,
                &PhShaderTilesNode::setLayout)
      .property("count", &PhShaderTilesNode::count,
                &PhShaderTilesNode::setCount)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "How many rows there are to the height of the layer or the UV "
            "map. Of hexagons, how many go beside one another over as much.")
      .property("ratio", &PhShaderTilesNode::ratio,
                &PhShaderTilesNode::setRatio)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How many times as wide as high a tile is. Not for hexagons.")
      .property("gap", &PhShaderTilesNode::gap, &PhShaderTilesNode::setGap)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How wide the joint between two is, 1 being as wide as a row.");
  PhType<PhShaderTruchetNode>("ShaderTruchetNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "Lines that wind and meet without an end, on the UV map or the "
                "layer: a mask, 1 on a line, and how far the middle of the "
                "nearest one is, 1 being a row.")
      .property("count", &PhShaderTruchetNode::count,
                &PhShaderTruchetNode::setCount)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "How many rows there are to the height of the layer or the UV "
            "map.")
      .property("lineWidth", &PhShaderTruchetNode::lineWidth,
                &PhShaderTruchetNode::setLineWidth)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How wide a line is, 1 being a row.")
      .property("seed", &PhShaderTruchetNode::seed,
                &PhShaderTruchetNode::setSeed)
      .meta(PhMeta::Description, "Another number has them wind another way.");
}
