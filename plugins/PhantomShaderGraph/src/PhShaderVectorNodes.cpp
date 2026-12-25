#include "PhShaderVectorNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <format>

PhShaderVectorMathNode::PhShaderVectorMathNode() {
  setName("Vector Math");
  addInput("a", "float3");
  addInput("b", "float3");
  addOutput("out", kAny);
}
void PhShaderVectorMathNode::write(PhShaderWriter &out) const {
  const std::string a = out.input("a", 3);
  const std::string b = out.input("b", 3);
  switch (_operation) {
  case Operation::Dot:
    out.set("out", 1, std::format("dot({}, {})", a, b));
    break;
  case Operation::Cross:
    out.set("out", 3, std::format("cross({}, {})", a, b));
    break;
  case Operation::Distance:
    out.set("out", 1, std::format("distance({}, {})", a, b));
    break;
  case Operation::Reflect:
    out.set("out", 3, std::format("reflect({}, {})", a, b));
    break;
  }
}

PhShaderNormalizeNode::PhShaderNormalizeNode() {
  setName("Normalize");
  addInput("in", "float3");
  addOutput("out", "float3");
  addOutput("length", "float");
}
void PhShaderNormalizeNode::write(PhShaderWriter &out) const {
  const std::string in = out.input("in", 3);
  out.set("out", 3, std::format("phGraphNormalize({}, (float3)0.0)", in));
  out.set("length", 1, std::format("length({})", in));
}

PhShaderTurnNode::PhShaderTurnNode() {
  setName("Rotate About Axis");
  addInput("in", "float3");
  addInput("axis", "float3");
  addInput("center", "float3");
  addInput("angle", "float");
  addOutput("out", "float3");
}
void PhShaderTurnNode::write(PhShaderWriter &out) const {
  const std::string center = out.local("center");
  out.line(
      std::format("const float3 {} = {};", center, out.input("center", 3)));
  out.set("out", 3,
          std::format("{0} + phGraphTurn({1} - {0}, {2}, {3})", center,
                      out.wired("in") ? out.input("in", 3) : "at.position",
                      out.input("axis", 3), out.input("angle", 1)));
}

PhShaderSplitNode::PhShaderSplitNode() {
  setName("Split");
  addInput("in", kAny);
  addOutput("x", "float");
  addOutput("y", "float");
  addOutput("z", "float");
  addOutput("w", "float");
}
void PhShaderSplitNode::write(PhShaderWriter &out) const {
  const std::string in = out.local("in");
  out.line(std::format("float4 {} = {};", in,
                       out.wired("in") ? out.input("in", 4) : "(float4)0.0"));
  for (const char *part : {"x", "y", "z", "w"})
    out.set(part, 1, std::format("{}.{}", in, part));
}

PhShaderCombineNode::PhShaderCombineNode() {
  setName("Combine");
  addInput("x", "float");
  addInput("y", "float");
  addInput("z", "float");
  addInput("w", "float");
  addOutput("xyzw", "float4");
  addOutput("xyz", "float3");
  addOutput("xy", "float2");
}
void PhShaderCombineNode::write(PhShaderWriter &out) const {
  out.set("xyzw", 4,
          std::format("float4({}, {}, {}, {})", out.input("x", 1),
                      out.input("y", 1), out.input("z", 1), out.input("w", 1)));
  out.set("xyz", 3, out.local("out_xyzw") + ".xyz");
  out.set("xy", 2, out.local("out_xyzw") + ".xy");
}

PhShaderFresnelNode::PhShaderFresnelNode() {
  setName("Fresnel");
  addInput("normal", "float3");
  addInput("power", "float");
  addOutput("out", "float");
}
void PhShaderFresnelNode::write(PhShaderWriter &out) const {
  if (out.inOffset())
    return out.failInOffset("the camera");
  const std::string normal =
      out.wired("normal") ? std::format("phGraphNormalize({}, at.normal)",
                                        out.input("normal", 3))
                          : "at.normal";
  // Both faces of a sheet are edges at their edges.
  out.set("out", 1,
          std::format("pow(saturate(1.0 - abs(dot({}, at.view))), {})", normal,
                      out.input("power", 1)));
}

PH_REGISTRATION {
  using Operation = PhShaderVectorMathNode::Operation;
  PhType<PhShaderVectorMathNode>("ShaderVectorMathNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Vector")
      .typeMeta(PhMeta::Description, "One direction or place with another.")
      .beginEnum<Operation>("ShaderVectorOperation")
      .value("Dot", Operation::Dot)
      .value("Cross", Operation::Cross)
      .value("Distance", Operation::Distance)
      .value("Reflect", Operation::Reflect)
      .endEnum()
      .property("operation", &PhShaderVectorMathNode::operation,
                &PhShaderVectorMathNode::setOperation)
      .meta(PhMeta::Description,
            "Dot and Distance give a number, Cross and Reflect (a off a "
            "surface facing b) a vector.")
      .property("a", &PhShaderVectorMathNode::a, &PhShaderVectorMathNode::setA)
      .property("b", &PhShaderVectorMathNode::b, &PhShaderVectorMathNode::setB);
  PhType<PhShaderNormalizeNode>("ShaderNormalizeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Vector")
      .typeMeta(PhMeta::Description,
                "A vector's direction, at length 1, and its length.")
      .property("in", &PhShaderNormalizeNode::in,
                &PhShaderNormalizeNode::setIn);
  PhType<PhShaderTurnNode>("ShaderTurnNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Vector")
      .typeMeta(PhMeta::Description,
                "Turns a direction, or a place about another, around an axis. "
                "With nothing wired in, where the pixel or the particle is. "
                "What comes out less what went in is how far it moved: an "
                "offset that bends grass, or opens a page.")
      .property("axis", &PhShaderTurnNode::axis, &PhShaderTurnNode::setAxis)
      .meta(PhMeta::Description, "The way it points; its length is no matter.")
      .property("center", &PhShaderTurnNode::center,
                &PhShaderTurnNode::setCenter)
      .meta(PhMeta::Description,
            "A place the axis goes through. Leave it at 0 for a direction.")
      .property("angle", &PhShaderTurnNode::angle, &PhShaderTurnNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "As a rotation of the scene's nodes turns.");
  PhType<PhShaderSplitNode>("ShaderSplitNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Vector")
      .typeMeta(PhMeta::Description,
                "The numbers of a vector or a colour (red is x).");
  PhType<PhShaderCombineNode>("ShaderCombineNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Vector")
      .typeMeta(PhMeta::Description, "A vector or a colour of its numbers.")
      .property("x", &PhShaderCombineNode::x, &PhShaderCombineNode::setX)
      .property("y", &PhShaderCombineNode::y, &PhShaderCombineNode::setY)
      .property("z", &PhShaderCombineNode::z, &PhShaderCombineNode::setZ)
      .property("w", &PhShaderCombineNode::w, &PhShaderCombineNode::setW);
  PhType<PhShaderFresnelNode>("ShaderFresnelNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhShaderGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Vector")
      .typeMeta(PhMeta::Description,
                "0 where the surface faces the camera, 1 at its edges.")
      .property("power", &PhShaderFresnelNode::power,
                &PhShaderFresnelNode::setPower)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "The higher, the thinner the edge.");
}
