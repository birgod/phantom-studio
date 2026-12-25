#include "PhShaderObjectNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <format>

PhShaderObjectNode::PhShaderObjectNode() {
  setName("Object");
  addOutput("position", "float3");
  addOutput("scale", "float3");
  addOutput("local", "float3");
}
void PhShaderObjectNode::write(PhShaderWriter &out) const {
  out.usesObject();
  out.set("position", 3, "phGraphObjectOrigin(at)");
  out.set("scale", 3, "phGraphObjectScale(at)");
  out.set("local", 3,
          "phGraphToObject(at, at.position - phGraphObjectOrigin(at))");
}

PhShaderSideNode::PhShaderSideNode() {
  setName("Side");
  addInput("normal", "float3");
  addOutput("front", "float");
  addOutput("normal", "float3");
}
void PhShaderSideNode::write(PhShaderWriter &out) const {
  if (!out.usesSide())
    return;
  out.set("front", 1, "(at.front ? 1.0 : 0.0)");
  const std::string normal =
      out.wired("normal") ? std::format("phGraphNormalize({}, at.normal)",
                                        out.input("normal", 3))
                          : "at.normal";
  // ⚠️ Not times 1 or -1: DXC makes code that is not valid of a constant vector
  // times a number that is chosen.
  out.set("normal", 3, std::format("(at.front ? {0} : -{0})", normal));
}

PhShaderTangentNode::PhShaderTangentNode() {
  setName("Tangent");
  addOutput("tangent", "float3");
  addOutput("bitangent", "float3");
}
void PhShaderTangentNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the pixels beside the one it is at");
  const std::string ways = out.local("ways");
  out.line(std::format("const float3x3 {} = phGraphAlongTexture(at);", ways));
  out.set("tangent", 3, ways + "[0]");
  out.set("bitangent", 3, ways + "[1]");
}

PhShaderBlendNormalsNode::PhShaderBlendNormalsNode() {
  setName("Blend Normals");
  addInput("base", "float3");
  addInput("detail", "float3");
  addOutput("normal", "float3");
}
void PhShaderBlendNormalsNode::write(PhShaderWriter &out) const {
  const auto normal = [&](const char *name) -> std::string {
    return out.wired(name) ? std::format("phGraphNormalize({}, at.normal)",
                                         out.input(name, 3))
                           : "at.normal";
  };
  out.set("normal", 3,
          std::format("phGraphBlendNormals(at.normal, {}, {})", normal("base"),
                      normal("detail")));
}

PhShaderHeightNormalNode::PhShaderHeightNormalNode() {
  setName("Normal From Height");
  addInput("height", "float");
  addInput("strength", "float");
  addOutput("normal", "float3");
}
void PhShaderHeightNormalNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the pixels beside the one it is at");
  out.set("normal", 3,
          std::format("phGraphHeightNormal(at, {} * {})",
                      out.input("height", 1), out.input("strength", 1)));
}

PhShaderTransformNode::PhShaderTransformNode() {
  setName("Transform");
  addInput("in", "float3");
  addOutput("out", "float3");
}
void PhShaderTransformNode::write(PhShaderWriter &out) const {
  if (_from == _to)
    return out.set("out", 3, out.input("in", 3));
  const auto either = [&](Space space) {
    return _from == space || _to == space;
  };
  if (either(Space::Object))
    out.usesObject();
  const std::string ways = out.local("ways");
  if (either(Space::Surface)) {
    if (out.inOffset())
      return out.failInOffset("the pixels beside the one it is at");
    out.line(std::format("const float3x3 {} = phGraphAlongTexture(at);", ways));
  }
  // By way of the world. A place on the surface is told from the pixel.
  const std::string way = out.local("way");
  out.line(std::format("float3 {} = {};", way, out.input("in", 3)));
  const bool place = _kind == Kind::Position;
  const bool normal = _kind == Kind::Normal;
  switch (_from) {
  case Space::World:
    break;
  case Space::Object:
    out.line(
        std::format("{0} = {1}(at, {0}){2};", way,
                    normal ? "phGraphNormalFromObject" : "phGraphFromObject",
                    place ? " + phGraphObjectOrigin(at)" : ""));
    break;
  case Space::Surface:
    out.line(std::format("{0} = mul({0}, {1}){2};", way, ways,
                         place ? " + at.position" : ""));
    break;
  }
  switch (_to) {
  case Space::World:
    break;
  case Space::Object:
    out.line(std::format("{0} = {1}(at, {0}{2});", way,
                         normal ? "phGraphNormalToObject" : "phGraphToObject",
                         place ? " - phGraphObjectOrigin(at)" : ""));
    break;
  case Space::Surface:
    out.line(std::format("{0} = mul({1}, {0}{2});", way, ways,
                         place ? " - at.position" : ""));
    break;
  }
  out.set("out", 3,
          normal ? std::format("phGraphNormalize({}, (float3)0.0)", way) : way);
}

PH_REGISTRATION {
  PhType<PhShaderObjectNode>("ShaderObjectNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "The thing the surface is of: where it stands in the world, "
                "in metres (position), and how it is scaled. local is where on "
                "it the pixel is, in the mesh's own measures: a pattern made "
                "of that goes along as the thing moves, turns and grows. Each "
                "copy of a Mesh Copies is a thing of its own, so a pattern or "
                "a colour made of the position is another for each.");
  PhType<PhShaderSideNode>("ShaderSideNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "Which side of the surface is seen, on a material that is "
                "double sided: front is 1 on the outer one and 0 on the inner "
                "one, for a Choose or a Mix. normal is the surface's, or the "
                "one wired in, turned to the side that is seen: wired into "
                "the Surface, the inner side is lit as one of its own.");
  PhType<PhShaderTangentNode>("ShaderTangentNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "The ways a texture's picture goes on the surface, by its UV: "
                "to the right (tangent) and up (bitangent), as directions in "
                "the world. For brushed metal, hair, or a normal made by "
                "hand.");
  PhType<PhShaderBlendNormalsNode>("ShaderBlendNormalsNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Vector")
      .typeMeta(PhMeta::Description,
                "Puts the bumps of one normal on another: the pores of a skin "
                "on its folds, scratches on dents. Each as steep as it was, "
                "which a Mix of the two makes flatter.");
  PhType<PhShaderHeightNormalNode>("ShaderHeightNormalNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Vector")
      .typeMeta(PhMeta::Description,
                "Makes bumps of a height that is worked out in the graph: a "
                "noise, a pattern, waves. It goes by how the height changes "
                "from a pixel to the next, so what jumps gets an edge one "
                "pixel wide, and a picture seen from near shows its texels: a "
                "normal map is smoother there. The outline stays as it is; "
                "the offset moves that.")
      .property("height", &PhShaderHeightNormalNode::height,
                &PhShaderHeightNormalNode::setHeight)
      .property("strength", &PhShaderHeightNormalNode::strength,
                &PhShaderHeightNormalNode::setStrength)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Description,
            "How many metres a height of 1 is; below 0 it goes in.");
  PhType<PhShaderTransformNode>("ShaderTransformNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Vector")
      .typeMeta(PhMeta::Description,
                "Tells a place or a direction in another space. World is what "
                "the other nodes speak in. Object is the thing's own, as its "
                "mesh was made. Surface lies on the surface at the pixel: x to "
                "the right in its texture, y up in it, z out of it, as in a "
                "normal map.")
      .beginEnum<PhShaderTransformNode::Space>("ShaderTransformSpace")
      .value("World", PhShaderTransformNode::Space::World)
      .value("Object", PhShaderTransformNode::Space::Object)
      .value("Surface", PhShaderTransformNode::Space::Surface)
      .endEnum()
      .beginEnum<PhShaderTransformNode::Kind>("ShaderTransformKind")
      .value("Position", PhShaderTransformNode::Kind::Position)
      .value("Direction", PhShaderTransformNode::Kind::Direction)
      .value("Normal", PhShaderTransformNode::Kind::Normal)
      .endEnum()
      .property("in", &PhShaderTransformNode::in, &PhShaderTransformNode::setIn)
      .property("kind", &PhShaderTransformNode::kind,
                &PhShaderTransformNode::setKind)
      .meta(PhMeta::Description,
            "A direction does not go by where the thing is, but is as much "
            "longer as it is larger. A normal stays at a right angle to its "
            "surface on a thing scaled unevenly, and is 1 long.")
      .property("from", &PhShaderTransformNode::from,
                &PhShaderTransformNode::setFrom)
      .property("to", &PhShaderTransformNode::to,
                &PhShaderTransformNode::setTo);
}
