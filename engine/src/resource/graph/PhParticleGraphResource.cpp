#include "resource/graph/PhParticleGraphResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhNewGraphFile.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhParticleSystem.hpp"

PhParticleGraphResource::PhParticleGraphResource()
    : PhCompiledGraphResource({.prepare = PhParticleSystem::prepareGraph,
                               .drop = PhParticleSystem::dropGraph}) {}

PhParticleGraphResource::~PhParticleGraphResource() = default;

std::string PhParticleGraphResource::newFile(const std::string &variant) {
  (void)variant;
  PhNewGraphFile file(kFamily);
  auto &particle = file.add("ShaderParticleNode", {0.0f, 0.0f});
  auto &swirls = file.add("ShaderCurlNoiseNode", {260.0f, 0.0f});
  auto &step = file.add("ShaderParticleStepNode", {520.0f, 0.0f});
  file.connect(particle, "position", swirls, "position");
  file.connect(swirls, "out", step, "force");
  return file.text();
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
