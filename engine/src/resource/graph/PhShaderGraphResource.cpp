#include "resource/graph/PhShaderGraphResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhNewGraphFile.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

PhShaderGraphResource::PhShaderGraphResource()
    : PhCompiledGraphResource(
          {.drop = PhSurfaceMaterial3dResource::dropShader}) {}

PhShaderGraphResource::~PhShaderGraphResource() = default;

std::string PhShaderGraphResource::newFile(const std::string &variant) {
  (void)variant;
  PhNewGraphFile file(kFamily);
  auto &color = file.add("ShaderColorNode", {0.0f, 0.0f});
  auto &surface = file.add("ShaderSurfaceNode", {320.0f, 0.0f});
  file.connect(color, "color", surface, "baseColor");
  return file.text();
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
