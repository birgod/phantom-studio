#pragma once

#include "reflection/PhApi.hpp"
#include "resource/graph/PhCompiledGraphResource.hpp"

#include <string>

// A shape in space, drawn as nodes: how far each place is from it, and what it
// is made of there. Shapes flow into one another, are cut out of one another
// and repeat without end, with no mesh of any of it: made into a shader that
// goes along the ray of each pixel until it is there.
//
// Lengths are metres in the solid's own space, +Y up. Its colours are linear
// light, as a surface's are.
class PH_API PhSolidGraphResource : public PhCompiledGraphResource {
public:
  PhSolidGraphResource();
  ~PhSolidGraphResource() override;

  static constexpr const char *kFamily = "solidGraph";
  std::string graphFamily() const override { return kFamily; }

  // What a new one's file holds (PhMeta::NewFile): a ball that flows into a
  // box.
  static std::string newFile(const std::string &variant);
};
