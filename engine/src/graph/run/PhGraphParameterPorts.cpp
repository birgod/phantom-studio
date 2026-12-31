#include "graph/run/PhGraphParameterPorts.hpp"

#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphNode.hpp"

#include <algorithm>

namespace {

bool isWired(const PhGraphNode &node, const PhGraphPort *port) {
  const PhGraphContainer *container = node.owningContainer();
  return container && std::ranges::any_of(
                          container->connectionsForNode(&node), [&](auto *c) {
                            return c->fromPort() == port || c->toPort() == port;
                          });
}

} // namespace

std::vector<PhGraphParameter>
phGraphParameters(const std::vector<std::string> &lines) {
  std::vector<PhGraphParameter> parameters;
  for (const auto &line : lines)
    if (auto parameter = PhGraphParameter::parse(line);
        parameter && std::ranges::none_of(parameters, [&](const auto &p) {
          return p.name == parameter->name;
        }))
      parameters.push_back(std::move(*parameter));
  return parameters;
}

std::string phPinTypeIn(const PhGraphNode &node, const std::string &type) {
  if (node.isPlayed() || type == "exec" || type.starts_with("float") ||
      type == "texture2d" || type == "geometry")
    return type;
  if (type == "number" || type == "bool")
    return "float";
  if (type == "vec2")
    return "float2";
  if (type == "vec3")
    return "float3";
  if (type == "vec4" || type == "color")
    return "float4";
  if (type == "texture" || type == "image")
    return "texture2d";
  // As many as what is wired into it.
  return "floatN";
}

std::vector<std::string>
phSyncParameterPorts(PhGraphNode &node, PhGraphPortDirection direction,
                     const std::vector<PhGraphParameter> &parameters,
                     const std::vector<std::string_view> &fixed,
                     PhAbsentPin absent) {
  const bool input = direction == PhGraphPortDirection::Input;
  const auto isFixed = [&](const std::string &name) {
    return std::ranges::find(fixed, name) != fixed.end();
  };
  std::vector<std::string> kept;
  for (auto *port : input ? node.inputs() : node.outputs()) {
    if (isFixed(port->name()) || !port->drivesProperty().empty())
      continue;
    const auto parameter =
        std::ranges::find(parameters, port->name(), &PhGraphParameter::name);
    // A pulse and a value are not wired to the same things.
    if (parameter != parameters.end() && parameter->isExec() == port->isExec())
      continue;
    if (parameter == parameters.end() &&
        (absent == PhAbsentPin::Keep ||
         (absent == PhAbsentPin::KeepWired && isWired(node, port))))
      kept.push_back(port->name());
    else
      node.removePort(port);
  }
  for (const auto &parameter : parameters) {
    if (isFixed(parameter.name))
      continue;
    const std::string type = phPinTypeIn(node, parameter.type);
    auto *port = input ? node.findInput(parameter.name)
                       : node.findOutput(parameter.name);
    if (parameter.isExec()) {
      if (!port)
        input ? node.addExecInput(parameter.name)
              : node.addExecOutput(parameter.name);
    } else if (port) {
      port->setDataType(type);
    } else if (input) {
      node.addInput(parameter.name, type);
    } else {
      node.addOutput(parameter.name, type);
    }
  }
  return kept;
}
