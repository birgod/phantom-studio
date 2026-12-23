#include "resource/graph/PhParticleGraphResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhParticleSystem.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

PhParticleGraphResource::PhParticleGraphResource()
    : PhCompiledGraphResource({.prepare = PhParticleSystem::prepareGraph,
                               .drop = PhParticleSystem::dropGraph}) {}

PhParticleGraphResource::~PhParticleGraphResource() = default;

std::string PhParticleGraphResource::newFile(const std::string &variant) {
  (void)variant;
  PhGraph graph;
  graph.setFamily(kFamily);
  // The nodes are the plugin's: without it, a graph to open once it is there.
  auto *particle = graph.createNode("ShaderParticleNode");
  auto *swirls = graph.createNode("ShaderCurlNoiseNode");
  auto *step = graph.createNode("ShaderParticleStepNode");
  if (particle && swirls && step) {
    swirls->setPosition({260.0f, 0.0f});
    step->setPosition({520.0f, 0.0f});
    graph.connect(particle->findOutput("position"),
                  swirls->findInput("position"));
    graph.connect(swirls->findOutput("out"), step->findInput("force"));
  }
  PhArchive file = PhGraphArchive::saveGraph(graph);
  file.remove("execution");
  // As PhArchiveFile::write stamps every project file.
  file[PhArchiveFile::VersionKey] = PhArchive(PhArchiveFile::FormatVersion);
  return file.dump(PhArchive::Format::YAML);
}

PH_REGISTRATION {
  PhType<PhParticleGraphResource>("ParticleGraphResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Effects")
      .typeMeta(PhMeta::Description,
                "How particles are born and move, drawn as nodes: made into a "
                "shader that Particles assets take on top of their settings, "
                "each with values of its own.")
      .constructor<>()
      .base<PhCompiledGraphResource>()
      .typeMeta(PhMeta::Extensions, "particlegraph")
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::CreatesSourceFile)
      .typeMeta(PhMeta::NewFile, "newFile")
      .typeMeta(PhMeta::AssetEditor, "graph")
      .typeMeta(PhMeta::EditedIn, "GraphScene")
      .typeMeta(PhMeta::AssetIcon, "binary-tree")
      .typeMeta(PhMeta::AssetColor, "#4ec9b0")
      .typeMeta(PhMeta::UsesProviders, "shaderGraph")
      .staticMethod("newFile", &PhParticleGraphResource::newFile)
      .params({"variant"})
      .meta(PhMeta::Description, "What a new particle graph's file holds.");
}
