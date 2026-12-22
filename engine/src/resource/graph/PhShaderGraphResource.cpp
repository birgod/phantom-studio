#include "resource/graph/PhShaderGraphResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

PhShaderGraphResource::PhShaderGraphResource()
    : PhCompiledGraphResource(
          {.drop = PhSurfaceMaterial3dResource::dropShader}) {}

PhShaderGraphResource::~PhShaderGraphResource() = default;

std::string PhShaderGraphResource::newFile(const std::string &variant) {
  (void)variant;
  PhGraph graph;
  graph.setFamily(kFamily);
  // The nodes are the plugin's: without it, a graph to open once it is there.
  auto *color = graph.createNode("ShaderColorNode");
  auto *surface = graph.createNode("ShaderSurfaceNode");
  if (color && surface) {
    surface->setPosition({320.0f, 0.0f});
    graph.connect(color->findOutput("color"), surface->findInput("baseColor"));
  }
  PhArchive file = PhGraphArchive::saveGraph(graph);
  file.remove("execution");
  // As PhArchiveFile::write stamps every project file.
  file[PhArchiveFile::VersionKey] = PhArchive(PhArchiveFile::FormatVersion);
  return file.dump(PhArchive::Format::YAML);
}

PH_REGISTRATION {
  PhType<PhShaderGraphResource>("ShaderGraphResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "3D")
      .typeMeta(PhMeta::Description,
                "How a surface looks, drawn as nodes: made into a shader that "
                "graph materials draw with, each with values of its own.")
      .constructor<>()
      .base<PhCompiledGraphResource>()
      .typeMeta(PhMeta::Extensions, "shadergraph")
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::CreatesSourceFile)
      .typeMeta(PhMeta::NewFile, "newFile")
      .typeMeta(PhMeta::AssetEditor, "graph")
      .typeMeta(PhMeta::EditedIn, "GraphScene")
      .typeMeta(PhMeta::AssetIcon, "binary-tree")
      .typeMeta(PhMeta::AssetColor, "#4ec9b0")
      .typeMeta(PhMeta::UsesProviders, "shaderGraph")
      .staticMethod("newFile", &PhShaderGraphResource::newFile)
      .params({"variant"})
      .meta(PhMeta::Description, "What a new shader graph's file holds.");
}
