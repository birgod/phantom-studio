#include "resource/graph/PhGraphResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "graph/nodes/time/PhTweenNode.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhArchiveFile.hpp"

std::string PhGraphResource::newFile(const std::string &variant) {
  (void)variant;
  PhGraph graph;
  auto *from = graph.addNode(std::make_shared<PhGraphInputNode>());
  // Stands in for the work, until there is some.
  auto *work = graph.addNode(std::make_shared<PhTweenNode>());
  work->setPosition({320.0f, 0.0f});
  auto output = std::make_shared<PhGraphOutputNode>();
  output->setResults({"progress (number): 0 to 1"});
  output->setPosition({640.0f, 0.0f});
  auto *to = graph.addNode(std::move(output));
  graph.connect(from->findOutput("started"), work->findInput("in"));
  graph.connect(work->findOutput("done"), to->findInput("finish"));
  graph.connect(work->findOutput("progress"), to->findInput("progress"));
  PhArchive file = PhGraphArchive::saveGraph(graph);
  // As PhArchiveFile::write stamps every project file.
  file[PhArchiveFile::VersionKey] = PhArchive(PhArchiveFile::FormatVersion);
  return file.dump(PhArchive::Format::YAML);
}

PH_REGISTRATION {
  PhType<PhGraphResource>("GraphResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Graph")
      .typeMeta(PhMeta::Description,
                "What one action does, written in nodes: started, it goes "
                "on frame by frame until its Graph Output finishes. Scenes, "
                "Graph Scenes, other graphs, assistants and scripts use it.")
      .constructor<>()
      .base<PhGraphModelResource>()
      .typeMeta(PhMeta::Extensions, "graph")
      .typeMeta(PhMeta::Creatable)
      // A .graph of its own: what is drawn is the file, as a script's text is.
      .typeMeta(PhMeta::CreatesSourceFile)
      .typeMeta(PhMeta::NewFile, "newFile")
      .typeMeta(PhMeta::AssetEditor, "graph")
      .typeMeta(PhMeta::EditedIn, "GraphScene")
      .typeMeta(PhMeta::AssetIcon, "binary-tree")
      .typeMeta(PhMeta::AssetColor, "#c586c0")
      .staticMethod("newFile", &PhGraphResource::newFile)
      .params({"variant"})
      .meta(PhMeta::Internal)
      .meta(PhMeta::Description,
            "What a new Graph's file holds: one ready to start.");
}
