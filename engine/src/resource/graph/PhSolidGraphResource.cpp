#include "resource/graph/PhSolidGraphResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhSolidSurface3d.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

PhSolidGraphResource::PhSolidGraphResource()
    : PhCompiledGraphResource({.drop = PhSolidSurface3d::dropShader}) {}

PhSolidGraphResource::~PhSolidGraphResource() = default;

std::string PhSolidGraphResource::newFile(const std::string &variant) {
  (void)variant;
  PhGraph graph;
  graph.setFamily(kFamily);
  // The nodes are the plugin's: without it, a graph to open once it is there.
  auto *ball = graph.createNode("ShaderSolidSphereNode");
  auto *box = graph.createNode("ShaderSolidBoxNode");
  auto *both = graph.createNode("ShaderSolidCombineNode");
  auto *output = graph.createNode("ShaderSolidOutputNode");
  if (ball && box && both && output) {
    box->setPosition({0.0f, 180.0f});
    both->setPosition({280.0f, 60.0f});
    output->setPosition({560.0f, 60.0f});
    graph.connect(ball->findOutput("distance"), both->findInput("a"));
    graph.connect(box->findOutput("distance"), both->findInput("b"));
    graph.connect(both->findOutput("distance"), output->findInput("distance"));
  }
  PhArchive file = PhGraphArchive::saveGraph(graph);
  file.remove("execution");
  // As PhArchiveFile::write stamps every project file.
  file[PhArchiveFile::VersionKey] = PhArchive(PhArchiveFile::FormatVersion);
  return file.dump(PhArchive::Format::YAML);
}

PH_REGISTRATION {
  PhType<PhSolidGraphResource>("SolidGraphResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "3D")
      .typeMeta(PhMeta::Description,
                "A shape drawn as nodes, with no mesh: balls and boxes that "
                "flow into one another or are cut out of one another, made "
                "into a shader.")
      .constructor<>()
      .base<PhCompiledGraphResource>()
      .typeMeta(PhMeta::Extensions, "solidgraph")
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::CreatesSourceFile)
      .typeMeta(PhMeta::NewFile, "newFile")
      .typeMeta(PhMeta::AssetEditor, "graph")
      .typeMeta(PhMeta::EditedIn, "GraphScene")
      .typeMeta(PhMeta::AssetIcon, "binary-tree")
      .typeMeta(PhMeta::AssetColor, "#4ec9b0")
      .typeMeta(PhMeta::UsesProviders, "shaderGraph")
      .staticMethod("newFile", &PhSolidGraphResource::newFile)
      .params({"variant"})
      .meta(PhMeta::Description, "What a new solid graph's file holds.");
}
