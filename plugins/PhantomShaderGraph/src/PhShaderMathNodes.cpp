#include "PhShaderMathNodes.hpp"

#include <reflection/PhReflection.hpp>
#include "PhShaderWriter.hpp"

#include <format>

PhShaderMathNode::PhShaderMathNode() {
  setName("Math");
  addInput("a", kAny);
  addInput("b", kAny);
  addOutput("out", kAny);
}
void PhShaderMathNode::write(PhShaderWriter &out) const {
  const int width = out.widest({"a", "b"});
  const std::string a = out.input("a", width);
  const std::string b = out.input("b", width);
  const auto infix = [&](char sign) {
    return std::format("({}) {} ({})", a, sign, b);
  };
  const auto call = [&](const char *function) {
    return std::format("{}({}, {})", function, a, b);
  };
  std::string code;
  switch (_operation) {
  case Operation::Add:
    code = infix('+');
    break;
  case Operation::Subtract:
    code = infix('-');
    break;
  case Operation::Multiply:
    code = infix('*');
    break;
  case Operation::Divide:
    code = infix('/');
    break;
  case Operation::Modulo:
    // As a pattern repeats: on below zero too, where fmod() turns around.
    code = std::format("({0}) - ({1}) * floor(({0}) / ({1}))", a, b);
    break;
  case Operation::Power:
    // Of a number below zero it has no answer.
    code = std::format("pow(max({}, 0.0), {})", a, b);
    break;
  case Operation::Min:
    code = call("min");
    break;
  case Operation::Max:
    code = call("max");
    break;
  case Operation::Step:
    code = call("step");
    break;
  case Operation::ArcTangent2:
    // Of nothing at all it is no number on some GPUs.
    code =
        std::format("atan2({0}, ({1}) + step(abs({0}) + abs({1}), 0.0))", a, b);
    break;
  }
  out.set("out", width, code);
}

PhShaderFunctionNode::PhShaderFunctionNode() {
  setName("Function");
  addInput("in", kAny);
  addOutput("out", kAny);
}
void PhShaderFunctionNode::write(PhShaderWriter &out) const {
  const int width = out.widest({"in"});
  const std::string in = out.input("in", width);
  const auto call = [&](const char *function) {
    return std::format("{}({})", function, in);
  };
  std::string code;
  switch (_function) {
  case Function::OneMinus:
    code = std::format("1.0 - ({})", in);
    break;
  case Function::Negate:
    code = std::format("-({})", in);
    break;
  case Function::Absolute:
    code = call("abs");
    break;
  case Function::Saturate:
    code = call("saturate");
    break;
  case Function::Floor:
    code = call("floor");
    break;
  case Function::Ceiling:
    code = call("ceil");
    break;
  case Function::Round:
    code = call("round");
    break;
  case Function::Fraction:
    code = call("phGraphFraction");
    break;
  case Function::Sign:
    // HLSL's gives whole numbers.
    code =
        std::format("({})sign({})",
                    width == 1 ? "float" : std::format("float{}", width), in);
    break;
  case Function::SquareRoot:
    code = std::format("sqrt(max({}, 0.0))", in);
    break;
  case Function::Sine:
    code = call("sin");
    break;
  case Function::Cosine:
    code = call("cos");
    break;
  case Function::Exponential:
    code = call("exp");
    break;
  case Function::Logarithm:
    code = std::format("log(max({}, 1e-20))", in);
    break;
  case Function::Tangent:
    code = call("tan");
    break;
  case Function::ArcSine:
    // Past 1 it has no answer.
    code = std::format("asin(clamp({}, -1.0, 1.0))", in);
    break;
  case Function::ArcCosine:
    code = std::format("acos(clamp({}, -1.0, 1.0))", in);
    break;
  case Function::ArcTangent:
    code = call("atan");
    break;
  case Function::Truncate:
    code = call("trunc");
    break;
  case Function::Reciprocal:
    code = std::format("1.0 / ({})", in);
    break;
  case Function::ToRadians:
    code = call("radians");
    break;
  case Function::ToDegrees:
    code = call("degrees");
    break;
  }
  out.set("out", width, code);
}

PhShaderMixNode::PhShaderMixNode() {
  setName("Mix");
  addInput("a", kAny);
  addInput("b", kAny);
  addInput("amount", kAny);
  addOutput("out", kAny);
}
void PhShaderMixNode::write(PhShaderWriter &out) const {
  // Not of the amount: a colour's worth of it is for colours to be mixed by.
  const int width = out.widest({"a", "b"});
  out.set("out", width,
          std::format("lerp({}, {}, {})", out.input("a", width),
                      out.input("b", width), out.input("amount", width)));
}

PhShaderClampNode::PhShaderClampNode() {
  setName("Clamp");
  addInput("in", kAny);
  addInput("min", kAny);
  addInput("max", kAny);
  addOutput("out", kAny);
}
void PhShaderClampNode::write(PhShaderWriter &out) const {
  const int width = out.widest({"in"});
  out.set("out", width,
          std::format("clamp({}, {}, {})", out.input("in", width),
                      out.input("min", width), out.input("max", width)));
}

PhShaderSmoothstepNode::PhShaderSmoothstepNode() {
  setName("Smoothstep");
  addInput("in", kAny);
  addInput("from", kAny);
  addInput("to", kAny);
  addOutput("out", kAny);
}
void PhShaderSmoothstepNode::write(PhShaderWriter &out) const {
  const int width = out.widest({"in"});
  out.set("out", width,
          std::format("smoothstep({}, {}, {})", out.input("from", width),
                      out.input("to", width), out.input("in", width)));
}

PhShaderRemapNode::PhShaderRemapNode() {
  setName("Remap");
  addInput("in", kAny);
  addInput("inMin", "float");
  addInput("inMax", "float");
  addInput("outMin", "float");
  addInput("outMax", "float");
  addOutput("out", kAny);
}
void PhShaderRemapNode::write(PhShaderWriter &out) const {
  const int width = out.widest({"in"});
  const std::string inMin = out.input("inMin", 1);
  const std::string outMin = out.input("outMin", 1);
  out.set("out", width,
          std::format("({4}) + (({0}) - ({1})) / (({2}) - ({1})) * "
                      "(({3}) - ({4}))",
                      out.input("in", width), inMin, out.input("inMax", 1),
                      out.input("outMax", 1), outMin));
}

PH_REGISTRATION {
  using Operation = PhShaderMathNode::Operation;
  using Function = PhShaderFunctionNode::Function;
  PhType<PhShaderMathNode>("ShaderMathNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description, "One number or vector with another.")
      .beginEnum<Operation>("ShaderMathOperation")
      .value("Add", Operation::Add)
      .value("Subtract", Operation::Subtract)
      .value("Multiply", Operation::Multiply)
      .value("Divide", Operation::Divide)
      .value("Modulo", Operation::Modulo)
      .value("Power", Operation::Power)
      .value("Min", Operation::Min)
      .value("Max", Operation::Max)
      .value("Step", Operation::Step)
      .value("ArcTangent2", Operation::ArcTangent2)
      .endEnum()
      .property("operation", &PhShaderMathNode::operation,
                &PhShaderMathNode::setOperation)
      .meta(PhMeta::Description,
            "Step is 1 where b is at least a, else 0. ArcTangent2 is the "
            "angle, in radians, of the way that goes a up and b to the right.")
      .property("a", &PhShaderMathNode::a, &PhShaderMathNode::setA)
      .property("b", &PhShaderMathNode::b, &PhShaderMathNode::setB);
  PhType<PhShaderFunctionNode>("ShaderFunctionNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description, "A function of one number or vector.")
      .beginEnum<Function>("ShaderFunction")
      .value("OneMinus", Function::OneMinus)
      .value("Negate", Function::Negate)
      .value("Absolute", Function::Absolute)
      .value("Saturate", Function::Saturate)
      .value("Floor", Function::Floor)
      .value("Ceiling", Function::Ceiling)
      .value("Round", Function::Round)
      .value("Fraction", Function::Fraction)
      .value("Sign", Function::Sign)
      .value("SquareRoot", Function::SquareRoot)
      .value("Sine", Function::Sine)
      .value("Cosine", Function::Cosine)
      .value("Exponential", Function::Exponential)
      .value("Logarithm", Function::Logarithm)
      .value("Tangent", Function::Tangent)
      .value("ArcSine", Function::ArcSine)
      .value("ArcCosine", Function::ArcCosine)
      .value("ArcTangent", Function::ArcTangent)
      .value("Truncate", Function::Truncate)
      .value("Reciprocal", Function::Reciprocal)
      .value("ToRadians", Function::ToRadians)
      .value("ToDegrees", Function::ToDegrees)
      .endEnum()
      .property("function", &PhShaderFunctionNode::function,
                &PhShaderFunctionNode::setFunction)
      .meta(PhMeta::Description,
            "Saturate keeps it from 0 to 1. Sine, cosine and tangent are of "
            "radians, and the arc ones give them. Truncate cuts off what is "
            "after the point; Reciprocal is 1 over it.")
      .property("in", &PhShaderFunctionNode::in, &PhShaderFunctionNode::setIn);
  PhType<PhShaderMixNode>("ShaderMixNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description, "From a, at an amount of 0, to b, at 1.")
      .property("a", &PhShaderMixNode::a, &PhShaderMixNode::setA)
      .property("b", &PhShaderMixNode::b, &PhShaderMixNode::setB)
      .property("amount", &PhShaderMixNode::amount,
                &PhShaderMixNode::setAmount);
  PhType<PhShaderClampNode>("ShaderClampNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description, "Kept no less than min, no more than max.")
      .property("in", &PhShaderClampNode::in, &PhShaderClampNode::setIn)
      .property("min", &PhShaderClampNode::min, &PhShaderClampNode::setMin)
      .property("max", &PhShaderClampNode::max, &PhShaderClampNode::setMax);
  PhType<PhShaderSmoothstepNode>("ShaderSmoothstepNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "0 up to `from`, 1 past `to`, and smoothly between them.")
      .property("in", &PhShaderSmoothstepNode::in,
                &PhShaderSmoothstepNode::setIn)
      .property("from", &PhShaderSmoothstepNode::from,
                &PhShaderSmoothstepNode::setFrom)
      .property("to", &PhShaderSmoothstepNode::to,
                &PhShaderSmoothstepNode::setTo);
  PhType<PhShaderRemapNode>("ShaderRemapNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "From one range to another: inMin comes out as outMin, inMax "
                "as outMax. Nothing is clamped.")
      .property("in", &PhShaderRemapNode::in, &PhShaderRemapNode::setIn)
      .property("inMin", &PhShaderRemapNode::inMin,
                &PhShaderRemapNode::setInMin)
      .property("inMax", &PhShaderRemapNode::inMax,
                &PhShaderRemapNode::setInMax)
      .property("outMin", &PhShaderRemapNode::outMin,
                &PhShaderRemapNode::setOutMin)
      .property("outMax", &PhShaderRemapNode::outMax,
                &PhShaderRemapNode::setOutMax);
}
