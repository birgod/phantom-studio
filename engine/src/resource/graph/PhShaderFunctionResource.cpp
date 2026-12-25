#include "resource/graph/PhShaderFunctionResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

std::string PhShaderFunctionResource::newFile(const std::string &variant) {
  (void)variant;
  PhGraph graph;
  graph.setFamily(kFamily);
  auto input = std::make_shared<PhGraphInputNode>();
  input->setParameters({"value (float3)"});
  auto *from = graph.addNode(std::move(input));
  auto output = std::make_shared<PhGraphOutputNode>();
  output->setResults({"result (float3)"});
  output->setPosition({640.0f, 0.0f});
  auto *to = graph.addNode(std::move(output));
  graph.connect(from->findOutput("value"), to->findInput("result"));
  PhArchive file = PhGraphArchive::saveGraph(graph);
  file.remove("execution");
  // As PhArchiveFile::write stamps every project file.
  file[PhArchiveFile::VersionKey] = PhArchive(PhArchiveFile::FormatVersion);
  return file.dump(PhArchive::Format::YAML);
}

PH_REGISTRATION {
  PhType<PhShaderFunctionResource>("ShaderFunctionResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Graph")
      .typeMeta(PhMeta::Description,
                "A part that shader graphs share, drawn as nodes: a Graph node "
                "in each of them is this one, and follows it as it is edited.")
      .constructor<>()
      .base<PhGraphModelResource>()
      .typeMeta(PhMeta::Extensions, "shaderfunction")
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::CreatesSourceFile)
      .typeMeta(PhMeta::NewFile, "newFile")
      .typeMeta(PhMeta::AssetEditor, "graph")
      .typeMeta(PhMeta::EditedIn, "GraphScene")
      .typeMeta(PhMeta::AssetIcon, "binary-tree")
      .typeMeta(PhMeta::AssetColor, "#4ec9b0")
      .staticMethod("newFile", &PhShaderFunctionResource::newFile)
      .params({"variant"})
      .meta(PhMeta::Description, "What a new shader function's file holds.");
}
