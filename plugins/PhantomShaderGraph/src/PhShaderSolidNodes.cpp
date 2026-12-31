#include "PhShaderSolidNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <format>
#include <string>

namespace {

std::string placeOf(PhShaderWriter &out) {
  return out.wired("position") ? out.input("position", 3) : "at.position";
}

} // namespace

PhShaderSolidPlaceNode::PhShaderSolidPlaceNode() {
  setName("Place");
  addOutput("position", "float3");
}
void PhShaderSolidPlaceNode::write(PhShaderWriter &out) const {
  out.set("position", 3, "at.position");
}

PhShaderSolidSphereNode::PhShaderSolidSphereNode() {
  setName("Sphere");
  addInput("position", "float3");
  addInput("radius", "float");
  addOutput("distance", "float");
}
void PhShaderSolidSphereNode::write(PhShaderWriter &out) const {
  out.set("distance", 1,
          std::format("phSolidSphere({}, {})", placeOf(out),
                      out.input("radius", 1)));
}

PhShaderSolidBoxNode::PhShaderSolidBoxNode() {
  setName("Box");
  addInput("position", "float3");
  addInput("size", "float3");
  addInput("rounding", "float");
  addOutput("distance", "float");
}
void PhShaderSolidBoxNode::write(PhShaderWriter &out) const {
  out.set("distance", 1,
          std::format("phSolidBox({}, {}, {})", placeOf(out),
                      out.input("size", 3), out.input("rounding", 1)));
}

PhShaderSolidCombineNode::PhShaderSolidCombineNode() {
  setName("Combine Solids");
  addInput("a", "float");
  addInput("b", "float");
  addInput("blend", "float");
  addOutput("distance", "float");
  addOutput("amount", "float");
}
void PhShaderSolidCombineNode::write(PhShaderWriter &out) const {
  // With one of them there is that one, whatever is to be done with both; but
  // what is cut out of nothing is not there.
  if (!out.wired("a") || !out.wired("b")) {
    const bool cut = _operation == Operation::Subtract;
    const char *only = out.wired("a")           ? "a"
                       : out.wired("b") && !cut ? "b"
                                                : nullptr;
    out.set("distance", 1, only ? out.input(only, 1) : "1e6");
    out.set("amount", 1, only && *only == 'b' ? "1.0" : "0.0");
    return;
  }
  const char *function = "phSolidUnion";
  if (_operation == Operation::Subtract)
    function = "phSolidSubtract";
  else if (_operation == Operation::Intersect)
    function = "phSolidIntersect";
  const std::string both = out.local("both");
  out.line(std::format("const float2 {} = {}({}, {}, {});", both, function,
                       out.input("a", 1), out.input("b", 1),
                       out.input("blend", 1)));
  out.set("distance", 1, both + ".x");
  out.set("amount", 1, both + ".y");
}

PhShaderSolidOutputNode::PhShaderSolidOutputNode() {
  setName("Solid Output");
  addInput("distance", "float");
  addInput("baseColor", "float3");
  addInput("metalness", "float");
  addInput("roughness", "float");
  addInput("emission", "float3");
  addInput("emissionLuminance", "float");
}
void PhShaderSolidOutputNode::write(PhShaderWriter &out) const {
  if (!out.wired("distance"))
    return out.fail("Wire a shape into the distance, such as a Sphere");
  out.line("PhSolid solid;");
  out.line(std::format("solid.distance = {};", out.input("distance", 1)));
  out.line(std::format("solid.baseColor = {};", out.input("baseColor", 3)));
  out.line(std::format("solid.metalness = {};", out.input("metalness", 1)));
  out.line(std::format("solid.roughness = {};", out.input("roughness", 1)));
  out.line(std::format("solid.emission = ({}) * ({});",
                       out.input("emission", 3),
                       out.input("emissionLuminance", 1)));
  out.line("return solid;");
}

PH_REGISTRATION {
  PhType<PhShaderSolidPlaceNode>("ShaderSolidPlaceNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "The place the graph is asked about, in metres in the solid's "
                "own space, +Y up. Move, turn or repeat it, and wire that into "
                "a shape's position: the shape is moved the other way, turned "
                "or repeated.");

  PhType<PhShaderSolidSphereNode>("ShaderSolidSphereNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Shape")
      .typeMeta(PhMeta::Description,
                "A ball: how far the place is from it, below 0 inside.")
      .property("radius", &PhShaderSolidSphereNode::radius,
                &PhShaderSolidSphereNode::setRadius)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m");

  PhType<PhShaderSolidBoxNode>("ShaderSolidBoxNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Shape")
      .typeMeta(PhMeta::Description,
                "A box: how far the place is from it, below 0 inside.")
      .property("size", &PhShaderSolidBoxNode::size,
                &PhShaderSolidBoxNode::setSize)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Its sides, from end to end.")
      .property("rounding", &PhShaderSolidBoxNode::rounding,
                &PhShaderSolidBoxNode::setRounding)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "The radius of its edges. It is as large as without.");

  using Operation = PhShaderSolidCombineNode::Operation;
  PhType<PhShaderSolidCombineNode>("ShaderSolidCombineNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Shape")
      .typeMeta(PhMeta::Description,
                "Two shapes as one: both of them, the first without the "
                "second, or only where both are. Amount is 0 where it is the "
                "first and 1 where it is the second, to mix their colours by.")
      .beginEnum<Operation>("SolidOperation")
      .value("Union", Operation::Union)
      .value("Subtract", Operation::Subtract)
      .value("Intersect", Operation::Intersect)
      .endEnum()
      .property("operation", &PhShaderSolidCombineNode::operation,
                &PhShaderSolidCombineNode::setOperation)
      .property("blend", &PhShaderSolidCombineNode::blend,
                &PhShaderSolidCombineNode::setBlend)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far round where they meet they flow into one another; 0 is a "
            "sharp edge.");

  // A number from none to all of it.
  const auto part = [](auto &&type) -> decltype(auto) {
    return type.meta(PhMeta::Min, 0.0)
        .meta(PhMeta::Max, 1.0)
        .meta(PhMeta::Step, 0.01);
  };
  PhType<PhShaderSolidOutputNode> type("ShaderSolidOutputNode");
  type.module("ShaderGraph")
      .constructor<>()
      .base<PhShaderOutputNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Description,
                "What the graph comes to: a shape, by how far each place is "
                "from it, and what it is made of there. An input with nothing "
                "wired in is the property of its name.")
      .property("baseColor", &PhShaderSolidOutputNode::baseColor,
                &PhShaderSolidOutputNode::setBaseColor)
      .meta(PhMeta::Description, "Linear, as every colour in the graph.");
  part(type.property("metalness", &PhShaderSolidOutputNode::metalness,
                     &PhShaderSolidOutputNode::setMetalness));
  part(type.property("roughness", &PhShaderSolidOutputNode::roughness,
                     &PhShaderSolidOutputNode::setRoughness));
  type.property("emission", &PhShaderSolidOutputNode::emission,
                &PhShaderSolidOutputNode::setEmission)
      .property("emissionLuminance",
                &PhShaderSolidOutputNode::emissionLuminance,
                &PhShaderSolidOutputNode::setEmissionLuminance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How bright the emission is; it multiplies.");
}
