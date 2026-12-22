#include "resource/graph/PhLayerShaderResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhGraphMaterial2d.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

PhLayerShaderResource::PhLayerShaderResource()
    : PhCompiledGraphResource({.prepare = PhGraphMaterial2d::prepare,
                               .drop = PhGraphMaterial2d::drop}) {}

PhLayerShaderResource::~PhLayerShaderResource() = default;

std::string PhLayerShaderResource::newFile(const std::string &variant) {
  (void)variant;
  PhGraph graph;
  graph.setFamily(kFamily);
  // The nodes are the plugin's: without it, a graph to open once it is there.
  auto *picture = graph.createNode("ShaderPictureNode");
  auto *output = graph.createNode("ShaderLayerOutputNode");
  if (picture && output) {
    output->setPosition({320.0f, 0.0f});
    graph.connect(picture->findOutput("color"), output->findInput("color"));
    graph.connect(picture->findOutput("alpha"), output->findInput("opacity"));
  }
  PhArchive file = PhGraphArchive::saveGraph(graph);
  file.remove("execution");
  // As PhArchiveFile::write stamps every project file.
  file[PhArchiveFile::VersionKey] = PhArchive(PhArchiveFile::FormatVersion);
  return file.dump(PhArchive::Format::YAML);
}

PH_REGISTRATION {
  PhType<PhLayerShaderResource>("LayerShaderResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Texture")
      .typeMeta(PhMeta::Description,
                "How a 2D layer looks, drawn as nodes: made into a shader that "
                "layers draw with, over their picture or instead of one, each "
                "with values of its own.")
      .constructor<>()
      .base<PhCompiledGraphResource>()
      .typeMeta(PhMeta::Extensions, "layershader")
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::CreatesSourceFile)
      .typeMeta(PhMeta::NewFile, "newFile")
      .typeMeta(PhMeta::AssetEditor, "graph")
      .typeMeta(PhMeta::EditedIn, "GraphScene")
      .typeMeta(PhMeta::AssetIcon, "binary-tree")
      .typeMeta(PhMeta::AssetColor, "#4ec9b0")
      .typeMeta(PhMeta::UsesProviders, "shaderGraph")
      .staticMethod("newFile", &PhLayerShaderResource::newFile)
      .params({"variant"})
      .meta(PhMeta::Description, "What a new layer shader's file holds.");
}
