#include "PhShaderTextureKindNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <algorithm>
#include <format>

namespace {

// How `uv`, a variable, goes from pixel to pixel, for phGraphRead.
std::string waysOf(const PhShaderWriter &out, const std::string &uv) {
  return out.hasPixels() ? std::format("float4(ddx({0}), ddy({0}))", uv)
                         : std::string("(float4)0.0");
}

} // namespace

PhShaderTriplanarNode::PhShaderTriplanarNode() {
  setName("Triplanar");
  addInput("position", "float3");
  addInput("normal", "float3");
  addInput("scale", "float");
  addInput("sharpness", "float");
  addOutputs();
}
void PhShaderTriplanarNode::write(PhShaderWriter &out) const {
  const int from = slot(out);
  if (from < 0)
    return;
  const std::string place = out.local("place");
  const std::string normal = out.local("normal");
  const std::string sides = out.local("sides");
  out.line(std::format("const float3 {} = ({}) * ({});", place,
                       out.wired("position") ? out.input("position", 3)
                                             : "at.position",
                       out.input("scale", 1)));
  out.line(
      std::format("const float3 {} = {};", normal,
                  out.wired("normal") ? out.input("normal", 3) : "at.normal"));
  out.line(std::format("const float3 {} = phGraphSides({}, {});", sides, normal,
                       out.input("sharpness", 1)));
  std::string sum;
  for (int axis = 0; axis < 3; ++axis)
    sum += std::format("{}{} * {}[{}]", axis > 0 ? " + " : "",
                       out.texel(from, std::format("phGraphSide({}, {}, {})",
                                                   place, normal, axis)),
                       sides, axis);
  give(out, from, sum);
}

PhShaderPanoramaNode::PhShaderPanoramaNode() {
  setName("Panorama");
  addInput("direction", "float3");
  addInput("level", "float");
  addOutputs();
}
void PhShaderPanoramaNode::write(PhShaderWriter &out) const {
  const bool given = out.wired("direction");
  if (!given && out.inOffset())
    return out.failInOffset("the camera, with no direction wired in");
  const int from = slot(out);
  if (from < 0)
    return;
  const std::string direction = out.local("direction");
  out.line(std::format("const float3 {} = {};", direction,
                       given ? std::format("phGraphNormalize({}, float3(0.0, "
                                           "0.0, 1.0))",
                                           out.input("direction", 3))
                             : "reflect(-at.view, at.normal)"));
  const int layout = static_cast<int>(_layout);
  const std::string uv = std::format("phGraphAroundUv({}, {}, phTexture{})",
                                     direction, layout, from);
  if (out.wired("level"))
    return give(out, from,
                out.texel(from, uv, {.level = out.input("level", 1)}));
  give(out, from,
       std::format("phGraphRead({}, {}, {})", PhShaderWriter::names(from), uv,
                   out.hasPixels() ? std::format("phGraphAroundWays({}, {})",
                                                 direction, layout)
                                   : "(float4)0.0"));
}

void PhShaderSheetNode::setColumns(int v) {
  change(_columns, std::clamp(v, 1, 256), "columns");
}
void PhShaderSheetNode::setRows(int v) {
  change(_rows, std::clamp(v, 1, 256), "rows");
}
void PhShaderSheetNode::setCount(int v) {
  change(_count, std::max(v, 0), "count");
}
std::string PhShaderSheetNode::sheet() const {
  const int all = _columns * _rows;
  return std::format("int2({}, {}), {}", _columns, _rows,
                     _count > 0 ? std::min(_count, all) : all);
}

PhShaderFlipbookNode::PhShaderFlipbookNode() {
  setName("Flipbook");
  addInput("uv", "float2");
  addInput("frame", "float");
  addOutputs();
}
void PhShaderFlipbookNode::write(PhShaderWriter &out) const {
  const int from = slot(out);
  if (from < 0)
    return;
  const std::string uv = out.local("uv");
  out.line(std::format("const float2 {} = {};", uv, out.uv()));
  give(out, from,
       std::format("phGraphFlipbook({}, {}, {}, {}, {}, {})",
                   PhShaderWriter::names(from), uv, sheet(),
                   out.input("frame", 1), _blended ? "true" : "false",
                   waysOf(out, uv)));
}

PhShaderVolumeNode::PhShaderVolumeNode() {
  setName("Volume");
  addInput("position", "float3");
  addInput("scale", "float");
  addOutputs();
}
void PhShaderVolumeNode::write(PhShaderWriter &out) const {
  const int from = slot(out);
  if (from < 0)
    return;
  const std::string place = out.local("place");
  out.line(std::format("const float3 {} = ({}) * ({});", place,
                       out.wired("position") ? out.input("position", 3)
                                             : "at.position",
                       out.input("scale", 1)));
  give(out, from,
       std::format("phGraphVolume({}, {}, {}, {}, {})",
                   PhShaderWriter::names(from), place, sheet(),
                   _repeats ? "true" : "false", waysOf(out, place + ".xy")));
}

PhShaderParallaxNode::PhShaderParallaxNode() {
  setName("Parallax");
  addInput("uv", "float2");
  addInput("depth", "float");
  addOutput("uv", "float2");
}
void PhShaderParallaxNode::setSteps(int v) {
  change(_steps, std::clamp(v, 1, 128), "steps");
}
void PhShaderParallaxNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the camera");
  const int slot = out.texture(_texture, _description);
  if (slot < 0)
    return;
  // By who looks: at.view, for the writer to see (PhShaderWriter::writeCutout).
  out.set("uv", 2,
          std::format("phGraphParallax(at, at.view, {}, {}, {}, {})",
                      PhShaderWriter::names(slot), out.uv(),
                      out.input("depth", 1), _steps));
}

PH_REGISTRATION {
  constexpr const char *kName = "The name materials and layers set the texture "
                                "by. Nodes of the same name read the "
                                "same texture.";
  PhType<PhShaderTriplanarNode>("ShaderTriplanarNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderTexturedNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "A texture on a surface without a UV map: from the front, the "
                "side and above, each where the surface faces that way. Reads "
                "it three times.")
      .property("scale", &PhShaderTriplanarNode::scale,
                &PhShaderTriplanarNode::setScale)
      .meta(PhMeta::Description, "How many times it is there in a metre.")
      .property("sharpness", &PhShaderTriplanarNode::sharpness,
                &PhShaderTriplanarNode::setSharpness)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 32.0)
      .meta(PhMeta::Description,
            "How quickly one gives way to another where the surface turns.");
  PhType<PhShaderPanoramaNode>("ShaderPanoramaNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderTexturedNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "What a picture of all that is around has in a direction, as a "
                "cube map does: a sky, a room behind a window, a reflection "
                "that is not the scene's. With no direction wired in, the one "
                "the surface mirrors. A level wired in blurs it, for a texture "
                "with mipmaps.")
      .beginEnum<PhShaderPanoramaNode::Layout>("ShaderPanoramaLayout")
      .value("Equirectangular", PhShaderPanoramaNode::Layout::Equirectangular)
      .value("CubemapCross", PhShaderPanoramaNode::Layout::CubemapCross)
      .value("Domemaster", PhShaderPanoramaNode::Layout::Domemaster)
      .endEnum()
      .property("layout", &PhShaderPanoramaNode::layout,
                &PhShaderPanoramaNode::setLayout)
      .meta(PhMeta::Description,
            "How it is laid out, as an environment's picture is: "
            "Equirectangular is twice as wide as high, CubemapCross the six "
            "sides of a cube in four columns and three rows, Domemaster the "
            "upper half in a circle.");
  PhType<PhShaderSheetNode>("ShaderSheetNode")
      .module("ShaderGraph")
      .base<PhShaderTexturedNode>()
      .property("columns", &PhShaderSheetNode::columns,
                &PhShaderSheetNode::setColumns)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 256.0)
      .property("rows", &PhShaderSheetNode::rows, &PhShaderSheetNode::setRows)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 256.0)
      .property("count", &PhShaderSheetNode::count,
                &PhShaderSheetNode::setCount)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How many there are, when the last places are empty; 0 is as many "
            "as there are places.");
  PhType<PhShaderFlipbookNode>("ShaderFlipbookNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderSheetNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "One picture of a sheet of them, in rows from the top left: an "
                "explosion, a set of tiles. Time times so many a second plays "
                "it, and it begins again after the last.")
      .property("frame", &PhShaderFlipbookNode::frame,
                &PhShaderFlipbookNode::setFrame)
      .meta(PhMeta::Description, "Which one, from 0.")
      .property("blended", &PhShaderFlipbookNode::isBlended,
                &PhShaderFlipbookNode::setBlended)
      .meta(PhMeta::Description,
            "Between two of them, some of both. Reads it twice.");
  PhType<PhShaderVolumeNode>("ShaderVolumeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderSheetNode>()
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "A solid, as a 3D texture is: a sheet of its slices, from "
                "front to back in rows from the top left. At the position "
                "wired in, or else the pixel's or the particle's; it is 1 in "
                "size. Reads it twice.")
      .property("scale", &PhShaderVolumeNode::scale,
                &PhShaderVolumeNode::setScale)
      .meta(PhMeta::Description, "How many of it there are to 1.")
      .property("repeats", &PhShaderVolumeNode::repeats,
                &PhShaderVolumeNode::setRepeats)
      .meta(PhMeta::Description,
            "Over and over, or its outermost on and on from 0 and 1.");
  PhType<PhShaderParallaxNode>("ShaderParallaxNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "A UV to read other textures at, so that a flat surface looks "
                "as deep as a height map says: bricks, cobbles. White is level "
                "with the surface, black the lowest. The outline of the mesh "
                "and its shadow stay flat; a Surface's offset moves those.")
      .property("texture", &PhShaderParallaxNode::texture,
                &PhShaderParallaxNode::setTexture)
      .meta(PhMeta::Description, kName)
      .property("description", &PhShaderParallaxNode::description,
                &PhShaderParallaxNode::setDescription)
      .property("depth", &PhShaderParallaxNode::depth,
                &PhShaderParallaxNode::setDepth)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "Of the lowest, in metres.")
      .property("steps", &PhShaderParallaxNode::steps,
                &PhShaderParallaxNode::setSteps)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 128.0)
      .meta(PhMeta::Description,
            "How often it looks, at most: more for what is deep or seen at a "
            "slant. Each reads the texture.");
}
