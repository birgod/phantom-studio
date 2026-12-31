#include "resource/graph/PhLayerShaderResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhNewGraphFile.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhGraphMaterial2d.hpp"

PhLayerShaderResource::PhLayerShaderResource()
    : PhCompiledGraphResource({.prepare = PhGraphMaterial2d::prepare,
                               .drop = PhGraphMaterial2d::drop}) {}

PhLayerShaderResource::~PhLayerShaderResource() = default;

std::string PhLayerShaderResource::newFile(const std::string &variant) {
  (void)variant;
  PhNewGraphFile file(kFamily);
  auto &picture = file.add("ShaderPictureNode", {0.0f, 0.0f});
  auto &output = file.add("ShaderLayerOutputNode", {320.0f, 0.0f});
  file.connect(picture, "color", output, "color");
  file.connect(picture, "alpha", output, "opacity");
  return file.text();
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
