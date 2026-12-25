#pragma once

#include "reflection/PhApi.hpp"
#include "resource/graph/PhGraphModelResource.hpp"

#include <string>

// A part that shader graphs share, drawn as nodes: what its Graph Input and
// Output declare are the pins of every Graph node that is this one. It is no
// shader by itself: a graph that has it is made with what is in it written in
// place (phInlineParts), and made again as it is edited.
class PH_API PhShaderFunctionResource : public PhGraphModelResource {
public:
  static constexpr const char *kFamily = "shaderFunction";
  std::string graphFamily() const override { return kFamily; }

  // What a new one's file holds (PhMeta::NewFile): a value that comes out as it
  // came in.
  static std::string newFile(const std::string &variant);
};
