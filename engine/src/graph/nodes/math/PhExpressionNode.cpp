#include "graph/nodes/math/PhExpressionNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "math/PhExpression.hpp"
#include "reflection/PhReflection.hpp"

#include <format>
#include <map>
#include <vector>

namespace {
// What the node knows by itself, and so gives no pin.
bool isClock(const std::string &name) {
  return name == "time" || name == "deltaTime" || name == "frame";
}
} // namespace

struct PhExpressionNode::Impl {
  explicit Impl(PhExpressionNode *node) : status(node) {}

  std::string text = "a + b";
  PhExpression expression{text};
  PhStatus status;

  double time = 0.0;
  double deltaTime = 0.0;
  uint64_t frame = 0;

  // Pins the formula no longer asks for, to come back with their wires when it
  // does again.
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerPins;

  double clock(const std::string &name) const {
    return name == "time"        ? time
           : name == "deltaTime" ? deltaTime
                                 : static_cast<double>(frame);
  }
};

PhExpressionNode::PhExpressionNode() : _impl(std::make_unique<Impl>(this)) {
  setName("Expression");
  addOutput("out", "any");
  syncPins();
}

PhExpressionNode::~PhExpressionNode() = default;

const std::string &PhExpressionNode::expression() const { return _impl->text; }
void PhExpressionNode::setExpression(const std::string &expression) {
  if (_impl->text == expression)
    return;
  _impl->text = expression;
  _impl->expression = PhExpression(expression);
  syncPins();
  notifyPropertyChanged("expression");
}

PhDiagnostic PhExpressionNode::status() const { return _impl->status.get(); }

PhGraphPort *PhExpressionNode::pinNamed(const std::string &name) const {
  for (PhGraphPort *port : inputs())
    if (port->name() == name && port->drivesProperty().empty())
      return port;
  return nullptr;
}

void PhExpressionNode::syncPins() {
  // What it works with comes in at its pins, where a wire shows it.
  const std::string error =
      _impl->expression.references().empty()
          ? _impl->expression.error()
          : "@ is for the expression of a property: here, write a name and "
            "wire the value to its pin";
  if (!error.empty())
    _impl->status.error(error);
  else
    _impl->status.ok("Ready");
  // Half typed: what it will ask for is not known yet, and what is wired up is
  // not to be lost over it. ⚠️ In no graph yet, it is being read from a file
  // (PhGraphArchive), which brings the pins it had after this: those of a new
  // node would be there twice.
  if (!error.empty() && graph())
    return;

  // All of them, to be put back in the order of the formula.
  for (PhGraphPort *port : inputs())
    if (port->drivesProperty().empty())
      _impl->formerPins[port->name()] = detachPort(port);
  bool byTheClock = false;
  for (const std::string &name : _impl->expression.names()) {
    if (isClock(name))
      byTheClock = true;
    else if (auto former = _impl->formerPins.extract(name))
      addPort(std::move(former.mapped()));
    else
      addInput(name, "any");
  }
  // Worked out again when it can have changed.
  setExecutionPolicy(byTheClock ? PhGraphExecutionPolicy::EveryFrame
                                : PhGraphExecutionPolicy::OnInputChanged);
}

void PhExpressionNode::onStart() {
  _impl->time = 0.0;
  _impl->deltaTime = 0.0;
  _impl->frame = 0;
}

void PhExpressionNode::onUpdate(double deltaTime) {
  _impl->time += deltaTime;
  _impl->deltaTime = deltaTime;
  ++_impl->frame;
}

void PhExpressionNode::process() {
  if (!_impl->expression.error().empty() ||
      !_impl->expression.references().empty())
    return;
  std::vector<PhExpressionValue> given;
  for (const std::string &name : _impl->expression.names()) {
    if (isClock(name)) {
      given.emplace_back(_impl->clock(name));
      continue;
    }
    const PhGraphPort *port = pinNamed(name);
    const auto value =
        PhExpressionValue::from(port ? port->value() : PhVariant());
    if (!value) {
      _impl->status.error(
          std::format("{} is not a number or a vector of up to 4", name));
      return;
    }
    given.push_back(*value);
  }
  std::string why;
  const auto result = _impl->expression.evaluate(given, &why);
  if (!result) {
    _impl->status.error(why);
    return;
  }
  _impl->status.ok("Ready");
  findOutput("out")->setValue(result->toVariant());
}

PH_REGISTRATION {
  PhType<PhExpressionNode>("ExpressionNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "A formula, such as a * 2 + sin(time). Every name in it "
                "becomes an input. Works on numbers, vectors and colours.")
      .property("expression", &PhExpressionNode::expression,
                &PhExpressionNode::setExpression)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "+ - * / % and ** for a power; < <= > >= == !=; && || ! and "
            "a ? b : c; .x .y .z .w of a vector; pi and tau. Angles are in "
            "radians. time is the seconds since the start, deltaTime those "
            "since the last frame, frame the number of it. Functions: sin cos "
            "tan asin acos atan atan2 sinh cosh tanh asinh acosh atanh "
            "radians degrees abs sign floor ceil round trunc fract sqrt exp "
            "log log2 log10 pow min max clamp saturate lerp mix step "
            "smoothstep map random noise vec2 vec3 vec4 length distance dot "
            "cross normalize.")
      .readOnlyProperty("status", &PhExpressionNode::status)
      .meta(PhMeta::Description, "Whether it can be worked out as it is.");
}
