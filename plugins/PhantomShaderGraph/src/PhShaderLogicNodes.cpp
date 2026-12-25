#include "PhShaderLogicNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhShaderWriter.hpp"

#include <format>

namespace {

std::string typeOf(int width) {
  return width == 1 ? "float" : std::format("float{}", width);
}

} // namespace

PhShaderCompareNode::PhShaderCompareNode() {
  setName("Compare");
  addInput("a", kAny);
  addInput("b", kAny);
  addOutput("out", kAny);
}
void PhShaderCompareNode::write(PhShaderWriter &out) const {
  const int width = out.widest({"a", "b"});
  const std::string a = out.input("a", width);
  const std::string b = out.input("b", width);
  const auto sign = [&](const char *comparison) {
    return std::format("({}) {} ({})", a, comparison, b);
  };
  const auto apart = [&](const char *comparison) {
    return std::format("abs(({}) - ({})) {} {}", a, b, comparison,
                       phShaderLiteral({_tolerance}, 1));
  };
  std::string code;
  switch (_comparison) {
  case Comparison::Less:
    code = sign("<");
    break;
  case Comparison::LessOrEqual:
    code = sign("<=");
    break;
  case Comparison::Greater:
    code = sign(">");
    break;
  case Comparison::GreaterOrEqual:
    code = sign(">=");
    break;
  case Comparison::Equal:
    code = apart("<=");
    break;
  case Comparison::NotEqual:
    code = apart(">");
    break;
  }
  out.set("out", width, std::format("({})({})", typeOf(width), code));
}

PhShaderLogicNode::PhShaderLogicNode() {
  setName("Logic");
  addInput("a", "float");
  addInput("b", "float");
  addOutput("out", "float");
}
void PhShaderLogicNode::write(PhShaderWriter &out) const {
  const std::string a = std::format("({}) > 0.5", out.input("a", 1));
  const std::string b = std::format("({}) > 0.5", out.input("b", 1));
  const char *sign = "&&";
  if (_operation == Operation::Or)
    sign = "||";
  else if (_operation == Operation::ExclusiveOr)
    sign = "!=";
  out.set("out", 1, std::format("(float)(({}) {} ({}))", a, sign, b));
}

PhShaderIfNode::PhShaderIfNode() {
  setName("If");
  addInput("condition", "float");
  addInput("whenTrue", kAny);
  addInput("whenFalse", kAny);
  addOutput("out", kAny);
}
void PhShaderIfNode::write(PhShaderWriter &out) const {
  const int width = out.widest({"whenTrue", "whenFalse"});
  out.set("out", width,
          std::format("({}) > 0.5 ? ({}) : ({})", out.input("condition", 1),
                      out.input("whenTrue", width),
                      out.input("whenFalse", width)));
}

PhShaderChooseNode::PhShaderChooseNode() {
  setName("Choose");
  addInput("index", "float");
  addInput("first", kAny);
  addInput("second", kAny);
  addInput("third", kAny);
  addInput("fourth", kAny);
  addOutput("out", kAny);
}
void PhShaderChooseNode::write(PhShaderWriter &out) const {
  const int width = out.widest({"first", "second", "third", "fourth"});
  const std::string index = out.local("index");
  out.line(std::format("float {} = {};", index, out.input("index", 1)));
  out.set("out", width,
          std::format("{0} < 0.5 ? ({1}) : ({0} < 1.5 ? ({2}) : "
                      "({0} < 2.5 ? ({3}) : ({4})))",
                      index, out.input("first", width),
                      out.input("second", width), out.input("third", width),
                      out.input("fourth", width)));
}

PH_REGISTRATION {
  using Comparison = PhShaderCompareNode::Comparison;
  using Operation = PhShaderLogicNode::Operation;
  PhType<PhShaderCompareNode>("ShaderCompareNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Logic")
      .typeMeta(PhMeta::Description,
                "1 where it is so and 0 where it is not, each number of a "
                "vector by itself. Its edge is hard: Smoothstep has a soft "
                "one.")
      .beginEnum<Comparison>("ShaderComparison")
      .value("Less", Comparison::Less)
      .value("LessOrEqual", Comparison::LessOrEqual)
      .value("Greater", Comparison::Greater)
      .value("GreaterOrEqual", Comparison::GreaterOrEqual)
      .value("Equal", Comparison::Equal)
      .value("NotEqual", Comparison::NotEqual)
      .endEnum()
      .property("comparison", &PhShaderCompareNode::comparison,
                &PhShaderCompareNode::setComparison)
      .meta(PhMeta::Description, "Less is a less than b.")
      .property("a", &PhShaderCompareNode::a, &PhShaderCompareNode::setA)
      .property("b", &PhShaderCompareNode::b, &PhShaderCompareNode::setB)
      .property("tolerance", &PhShaderCompareNode::tolerance,
                &PhShaderCompareNode::setTolerance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Of Equal and NotEqual: how far apart two numbers may be and "
            "still be the same.");
  PhType<PhShaderLogicNode>("ShaderLogicNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Logic")
      .typeMeta(PhMeta::Description,
                "Two conditions as one: 1 or 0. Above a half is true. The "
                "opposite of one is a Function's OneMinus.")
      .beginEnum<Operation>("ShaderLogicOperation")
      .value("And", Operation::And)
      .value("Or", Operation::Or)
      .value("ExclusiveOr", Operation::ExclusiveOr)
      .endEnum()
      .property("operation", &PhShaderLogicNode::operation,
                &PhShaderLogicNode::setOperation)
      .meta(PhMeta::Description, "ExclusiveOr is one of them and not both.")
      .property("a", &PhShaderLogicNode::a, &PhShaderLogicNode::setA)
      .property("b", &PhShaderLogicNode::b, &PhShaderLogicNode::setB);
  PhType<PhShaderIfNode>("ShaderIfNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Logic")
      .typeMeta(PhMeta::Description,
                "One of two, by a condition: a Bool, a Compare, or any number, "
                "true above a half. Both are worked out, whichever is taken.")
      .property("condition", &PhShaderIfNode::condition,
                &PhShaderIfNode::setCondition)
      .property("whenTrue", &PhShaderIfNode::whenTrue,
                &PhShaderIfNode::setWhenTrue)
      .property("whenFalse", &PhShaderIfNode::whenFalse,
                &PhShaderIfNode::setWhenFalse);
  PhType<PhShaderChooseNode>("ShaderChooseNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Logic")
      .typeMeta(PhMeta::Description,
                "One of four by a number, such as a Choice's: 0 is the first. "
                "Past either end it is the last one there. All are worked "
                "out, whichever is taken.")
      .property("index", &PhShaderChooseNode::index,
                &PhShaderChooseNode::setIndex)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 3.0)
      .property("first", &PhShaderChooseNode::first,
                &PhShaderChooseNode::setFirst)
      .property("second", &PhShaderChooseNode::second,
                &PhShaderChooseNode::setSecond)
      .property("third", &PhShaderChooseNode::third,
                &PhShaderChooseNode::setThird)
      .property("fourth", &PhShaderChooseNode::fourth,
                &PhShaderChooseNode::setFourth);
}
