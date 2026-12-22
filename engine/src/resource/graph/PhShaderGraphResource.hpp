#pragma once

#include "reflection/PhApi.hpp"
#include "resource/graph/PhCompiledGraphResource.hpp"

#include <string>

// How a surface looks, drawn as nodes: made into a shader that a graph material
// (PhGraphMaterial3dResource) draws with, any number of them each with values
// of its own.
class PH_API PhShaderGraphResource : public PhCompiledGraphResource {
public:
  PhShaderGraphResource();
  ~PhShaderGraphResource() override;

  static constexpr const char *kFamily = "shader";
  std::string graphFamily() const override { return kFamily; }

  // What a new one's file holds (PhMeta::NewFile): a surface to start from.
  static std::string newFile(const std::string &variant);
};
