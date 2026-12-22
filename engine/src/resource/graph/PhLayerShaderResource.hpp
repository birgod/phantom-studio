#pragma once

#include "reflection/PhApi.hpp"
#include "resource/graph/PhCompiledGraphResource.hpp"

#include <string>

// How a 2D layer looks, drawn as nodes: made into a shader that layers
// (PhShaderGraphLayerComponent) draw with, any number of them each with values
// of its own. A picture is worked on, or made from nothing.
//
// Its colours are those seen on screen, unlike a surface's
// (PhShaderGraphResource), which are light: as every other 2D material's.
class PH_API PhLayerShaderResource : public PhCompiledGraphResource {
public:
  PhLayerShaderResource();
  ~PhLayerShaderResource() override;

  static constexpr const char *kFamily = "layerShader";
  std::string graphFamily() const override { return kFamily; }

  // What a new one's file holds (PhMeta::NewFile): the picture as it is.
  static std::string newFile(const std::string &variant);
};
