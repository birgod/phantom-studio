#include "resource/graph/PhGeometryGraphResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhNewGraphFile.hpp"
#include "graph/nodes/geometry/PhGeometryNodes.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "graph/run/PhGraphParts.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhSolidSurface3d.hpp"

#include <algorithm>
#include <vector>

PhGeometryGraphResource::PhGeometryGraphResource()
    : PhCompiledGraphResource({.drop = PhSolidSurface3d::dropShader,
                               .isShader = hasSolid,
                               .asShader = asShader}) {}

PhGeometryGraphResource::~PhGeometryGraphResource() = default;

namespace {

const PhArchive &nodesOf(const PhArchive &model) {
  static const PhArchive none = PhArchive::array();
  const PhArchive *nodes = model.find("nodes");
  return nodes && nodes->isArray() ? *nodes : none;
}

// By its name in the file: the node may be a plugin's that is off. Those in
// groups too.
bool hasNode(const PhArchive &model, const char *type) {
  return std::ranges::any_of(
      nodesOf(model).elements(), [&](const PhArchive &node) {
        return node.value("__type", "") == type || hasNode(node, type);
      });
}

} // namespace

bool PhGeometryGraphResource::hasSolid(const PhArchive &model) {
  return hasNode(model, "ShaderSolidOutputNode");
}
bool PhGeometryGraphResource::hasGeometry(const PhArchive &model) {
  return hasNode(model, "GeometryOutputNode");
}
bool PhGeometryGraphResource::startsFromMesh(const PhArchive &model) {
  return hasNode(model, "GeometryMeshNode");
}

PhArchive PhGeometryGraphResource::asShader(const PhArchive &model) {
  if (hasSolid(model) || !hasNode(model, "GeometrySolidNode"))
    return model;
  // The pin of one that something is wired into.
  const auto pinOf = [&](const PhArchive &node) -> const PhArchive * {
    const PhArchive *ports = node.find("ports"),
                    *wires = model.find("connections");
    if (node.value("__type", "") != "GeometrySolidNode" || !ports ||
        !ports->isArray() || !wires || !wires->isArray())
      return nullptr;
    for (const PhArchive &port : ports->elements())
      if (port.value("name", "") == "distance" &&
          std::ranges::any_of(wires->elements(), [&](const PhArchive &wire) {
            return wire.value("toPortId", "") == port.value("id", "");
          }))
        return &port;
    return nullptr;
  };
  PhArchive nodes = PhArchive::array();
  bool isThere = false;
  for (const PhArchive &node : nodesOf(model).elements()) {
    const PhArchive *pin = isThere ? nullptr : pinOf(node);
    if (!pin) {
      nodes.push(node);
      continue;
    }
    // In its place, by its id: what is wrong is said there.
    PhArchive ports = PhArchive::array();
    ports.push(*pin);
    nodes.push(PhArchive::object({{"__type", "ShaderSolidOutputNode"},
                                  {"id", node.value("id", "")},
                                  {"ports", ports}}));
    isThere = true;
  }
  PhArchive shader = model;
  shader["nodes"] = std::move(nodes);
  return shader;
}

PhVariant PhGeometryGraphResource::declared() const {
  std::vector<std::string> lines;
  const auto graph = whole();
  if (!graph)
    return phDescribeParameters({});
  for (const PhArchive &node : nodesOf(graph->model).elements())
    if (node.value("__type", "") == "GraphInputNode")
      if (const PhArchive *all = node.find("parameters"); all && all->isArray())
        for (const PhArchive &line : all->elements())
          lines.push_back(line.asString());
  return phDescribeParameters(phGraphParameters(lines));
}

std::string PhGeometryGraphResource::newFile(const std::string &variant) {
  PhNewGraphFile file(kFamily);
  if (variant == "Solid") {
    auto &ball = file.add("ShaderSolidSphereNode", {0.0f, 0.0f});
    auto &box = file.add("ShaderSolidBoxNode", {0.0f, 180.0f});
    auto &both = file.add("ShaderSolidCombineNode", {280.0f, 60.0f});
    auto &output = file.add("ShaderSolidOutputNode", {560.0f, 60.0f});
    file.connect(ball, "distance", both, "a");
    file.connect(box, "distance", both, "b");
    file.connect(both, "distance", output, "distance");
    return file.text();
  }
  auto &box = file.add("GeometryShapeNode", {0.0f, 0.0f});
  auto &pushed = file.add("GeometryExtrudeNode", {280.0f, 0.0f});
  auto &output = file.add("GeometryOutputNode", {560.0f, 0.0f});
  if (auto *extrude = dynamic_cast<PhGeometryExtrudeNode *>(&pushed)) {
    extrude->setDistance(-0.3f);
    extrude->setInset(0.3f);
  }
  file.connect(box, "geometry", pushed, "geometry");
  file.connect(pushed, "geometry", output, "geometry");
  return file.text();
}

PH_REGISTRATION {
  PhType<PhGeometryGraphResource>("GeometryGraphResource")
      .formerName("SolidGraphResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "3D")
      .typeMeta(PhMeta::Description,
                "A shape made of nodes. A Geometry Output has points and "
                "faces: buildings, plants, things put all over others. A "
                "Solid Output has balls and boxes that flow into one another "
                "or are cut out of one another, with no mesh of any of it.")
      .constructor<>()
      .base<PhCompiledGraphResource>()
      .typeMeta(PhMeta::Extensions, "geometrygraph solidgraph")
      .typeMeta(PhMeta::ShownBy, "GeometryGraphComponent3d graph")
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::CreatesSourceFile)
      .typeMeta(PhMeta::NewFile, "newFile")
      .typeMeta(PhMeta::AssetEditor, "graph")
      .typeMeta(PhMeta::EditedIn, "GraphScene")
      .typeMeta(PhMeta::AssetIcon, "binary-tree")
      .typeMeta(PhMeta::AssetColor, "#4ec9b0")
      .typeMeta(PhMeta::UsesProviders, "shaderGraph")
      .staticMethod("newFile", &PhGeometryGraphResource::newFile)
      .params({"variant"})
      .meta(PhMeta::Description, "What a new geometry graph's file holds.");
}
