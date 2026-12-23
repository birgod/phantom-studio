#include "graph/nodes/variables/PhGetVariableNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhVariablesResource.hpp"

struct PhGetVariableNode::Impl {
  PhRef<PhVariablesResource> variables;
  std::string variable;
  PhStatus status;

  uint64_t seen = 0;
  bool moving = false;

  explicit Impl(PhGetVariableNode *node) : status(node) {}
};

PhGetVariableNode::PhGetVariableNode() : _impl(std::make_unique<Impl>(this)) {
  setName("Get Variable");
  // Every frame: it may be set from anywhere, and nothing here says so.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("value", "any");
}

PhGetVariableNode::~PhGetVariableNode() = default;

PhRef<PhVariablesResource> PhGetVariableNode::variables() const {
  return _impl->variables.shared();
}
void PhGetVariableNode::setVariables(PhRef<PhVariablesResource> variables) {
  if (_impl->variables.shared() == variables.shared())
    return;
  _impl->variables = variables.shared();
  follow();
  notifyPropertyChanged("variables");
}

const std::string &PhGetVariableNode::variable() const {
  return _impl->variable;
}
void PhGetVariableNode::setVariable(const std::string &name) {
  if (_impl->variable == name)
    return;
  _impl->variable = name;
  follow();
  notifyPropertyChanged("variable");
}

std::string PhGetVariableNode::variableOptions() const {
  const auto variables = _impl->variables.shared();
  return variables ? variables->variableOptions() : std::string();
}

PhDiagnostic PhGetVariableNode::status() const { return _impl->status.get(); }

// The pin has the variable's type, once that is known.
void PhGetVariableNode::follow() {
  _impl->seen = 0;
  const auto variables = _impl->variables.shared();
  const std::string type =
      variables ? variables->typeOf(_impl->variable) : std::string();
  if (!type.empty())
    findOutput("value")->setDataType(type);
}

void PhGetVariableNode::onStart() {
  PhGraphNode::onStart();
  follow();
}

void PhGetVariableNode::process() {
  const auto variables = _impl->variables.shared();
  if (!variables) {
    _impl->status.error("No variables: choose a Variables asset");
    return;
  }
  if (!variables->has(_impl->variable)) {
    _impl->status.error(_impl->variable.empty()
                            ? "No variable: choose one"
                            : variables->name() + " has no variable " +
                                  _impl->variable);
    _impl->seen = 0;
    return;
  }
  // Asked for before the value is read: what comes after is for the next time.
  const uint64_t changes = variables->changesOf(_impl->variable);
  const bool fading = variables->isFading(_impl->variable);
  if (changes == _impl->seen && !_impl->moving && !fading)
    return;
  _impl->seen = changes;
  _impl->moving = fading;
  _impl->status.ok("Ready");
  findOutput("value")->setValue(variables->value(_impl->variable));
}

PH_REGISTRATION {
  PhType<PhGetVariableNode>("GetVariableNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Variables")
      .typeMeta(PhMeta::Description,
                "A variable of a Variables asset as it is now, in whatever "
                "scene it was set.")
      .property("variables", &PhGetVariableNode::variables,
                &PhGetVariableNode::setVariables)
      .meta(PhMeta::Description, "The Variables asset it is in.")
      .property("variable", &PhGetVariableNode::variable,
                &PhGetVariableNode::setVariable)
      .meta(PhMeta::OptionsMethod, "variableOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .method("variableOptions", &PhGetVariableNode::variableOptions)
      .meta(PhMeta::ReadOnly)
      .readOnlyProperty("status", &PhGetVariableNode::status)
      .meta(PhMeta::Description, "Whether it has a variable to read.");
}
