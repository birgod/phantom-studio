#include "graph/nodes/geometry/PhGeometryNode.hpp"

#include "core/PhGeometryModify.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/graph/PhGeometryGraphResource.hpp"

#include <format>

const std::vector<PhGeometryMaking::Geometry> &
PhGeometryMaking::inputs(const std::string &name) const {
  static const std::vector<Geometry> none;
  const auto found = _inputs.find(name);
  return found == _inputs.end() ? none : found->second;
}

PhGeometryMaking::Geometry
PhGeometryMaking::input(const std::string &name) const {
  return PhGeometryModify::merge(inputs(name));
}

std::optional<std::vector<float>>
PhGeometryMaking::where(const PhGeometry &geometry, PhGeometryPart part,
                        const std::string &formula) {
  if (formula.empty())
    return std::vector<float>(geometry.count(part), 1.0f);
  std::string error;
  auto numbers =
      PhGeometryFormula(formula).numbers(geometry, part, _given, &error);
  if (!numbers)
    report(PhDiagnostic::error(std::format("Where: {}", error)));
  return numbers;
}

PhGeometryNode::PhGeometryNode(const char *name, bool givesGeometry) {
  setName(name);
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  if (givesGeometry)
    addOutput("geometry", "geometry");
}

PhGeometryNumberNode::PhGeometryNumberNode() {
  setName("Number");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addOutput("value", "floatN");
}

void PhGeometryNumberNode::setFormula(const std::string &formula) {
  if (_formula == formula)
    return;
  _formula = formula;
  notifyPropertyChanged("formula");
}

PH_REGISTRATION {
  PhType<PhGeometryNode>("GeometryNode")
      .module("Geometry")
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Description,
                "A node of a geometry graph: makes points and faces of the "
                "ones that come in, once whenever something about it changes.");

  PhType<PhGeometryNumberNode>("GeometryNumberNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Label, "Number")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Description,
                "A number worked out of the ones the graph is given, for the "
                "pin of a geometry node's property.")
      .property("formula", &PhGeometryNumberNode::formula,
                &PhGeometryNumberNode::setFormula)
      .meta(PhMeta::Description,
            "\"height / 2\", with what the Graph Input declares by name, and "
            "time, in seconds.");
}
