#include "resource/graph/PhSolidGraphResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhNewGraphFile.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhSolidSurface3d.hpp"

PhSolidGraphResource::PhSolidGraphResource()
    : PhCompiledGraphResource({.drop = PhSolidSurface3d::dropShader}) {}

PhSolidGraphResource::~PhSolidGraphResource() = default;

std::string PhSolidGraphResource::newFile(const std::string &variant) {
  (void)variant;
  PhNewGraphFile file(kFamily);
  auto &ball = file.add("ShaderSolidSphereNode", {0.0f, 0.0f});
  auto &box = file.add("ShaderSolidBoxNode", {0.0f, 180.0f});
  auto &both = file.add("ShaderSolidCombineNode", {280.0f, 60.0f});
  auto &output = file.add("ShaderSolidOutputNode", {560.0f, 60.0f});
  file.connect(ball, "distance", both, "a");
  file.connect(box, "distance", both, "b");
  file.connect(both, "distance", output, "distance");
  return file.text();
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
