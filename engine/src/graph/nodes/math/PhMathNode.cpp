#include "graph/nodes/math/PhMathNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "math/PhBits.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>

struct PhMathNode::Impl {
  Operation operation = Operation::Add;
  PhChannelMatch match = PhChannelMatch::Position;
};

PhMathNode::PhMathNode() : _impl(std::make_unique<Impl>()) {
  setName("Math");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("a", "channels");
  addInput("b", "channels");
  addOutput("out", "channels");
}

PhMathNode::~PhMathNode() = default;

PhMathNode::Operation PhMathNode::operation() const { return _impl->operation; }
void PhMathNode::setOperation(Operation operation) {
  if (_impl->operation == operation)
    return;
  _impl->operation = operation;
  notifyPropertyChanged("operation");
}

PhChannelMatch PhMathNode::match() const { return _impl->match; }
void PhMathNode::setMatch(PhChannelMatch match) {
  if (_impl->match == match)
    return;
  _impl->match = match;
  notifyPropertyChanged("match");
}

void PhMathNode::process() {
  const auto work = [this](const std::array<double, 2> &numbers) {
    const auto [a, b] = numbers;
    switch (_impl->operation) {
    case Operation::Add:
      return a + b;
    case Operation::Subtract:
      return a - b;
    case Operation::Multiply:
      return a * b;
    case Operation::Divide:
      return b != 0.0 ? a / b : 0.0;
    case Operation::Modulo:
      return b != 0.0 ? std::fmod(a, b) : 0.0;
    case Operation::Power:
      return std::pow(a, b);
    case Operation::Min:
      return std::min(a, b);
    case Operation::Max:
      return std::max(a, b);
    case Operation::BitAnd:
      return phBitAnd(a, b);
    case Operation::BitOr:
      return phBitOr(a, b);
    case Operation::BitXor:
      return phBitXor(a, b);
    case Operation::BitShift:
      return phBitShift(a, b);
    }
    return 0.0;
  };
  findOutput("out")->setValue(
      phForEachNumber<2>({&findInput("a")->value(), &findInput("b")->value()},
                         _impl->match, work));
}

PH_REGISTRATION {
  PhType<PhMathNode>("MathNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "Works on two numbers, or on every channel of a set, a vector "
                "or a colour.")
      .beginEnum<PhMathNode::Operation>("MathOperation")
      .value("Add", PhMathNode::Operation::Add)
      .value("Subtract", PhMathNode::Operation::Subtract)
      .value("Multiply", PhMathNode::Operation::Multiply)
      .value("Divide", PhMathNode::Operation::Divide)
      .value("Modulo", PhMathNode::Operation::Modulo)
      .value("Power", PhMathNode::Operation::Power)
      .value("Min", PhMathNode::Operation::Min)
      .value("Max", PhMathNode::Operation::Max)
      .value("BitAnd", PhMathNode::Operation::BitAnd)
      .value("BitOr", PhMathNode::Operation::BitOr)
      .value("BitXor", PhMathNode::Operation::BitXor)
      .value("BitShift", PhMathNode::Operation::BitShift)
      .endEnum()
      .property("operation", &PhMathNode::operation, &PhMathNode::setOperation)
      .meta(PhMeta::Description,
            "Those of bits work on whole numbers, and leave off what is after "
            "the point. Bit Shift moves a up by b places, each of which "
            "doubles it, and down when b is below 0.")
      .property("match", &PhMathNode::match, &PhMathNode::setMatch)
      .meta(PhMeta::Description,
            "Which channel goes with which when more than one input has "
            "several: the first with the first, or those of the same name. A "
            "single number goes with all of them.");
}
