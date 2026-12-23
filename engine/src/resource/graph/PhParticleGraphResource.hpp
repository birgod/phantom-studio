#pragma once

#include "reflection/PhApi.hpp"
#include "resource/graph/PhCompiledGraphResource.hpp"

#include <string>

// How particles are born and move, drawn as nodes: made into the step their
// system (PhParticleSystem) runs. Any number of kinds of particle
// (PhParticleResource) share one, each with values of its own; what the graph
// says nothing of is as their settings have it.
//
// Its colours are those seen on screen, as a particle's are.
class PH_API PhParticleGraphResource : public PhCompiledGraphResource {
public:
  PhParticleGraphResource();
  ~PhParticleGraphResource() override;

  static constexpr const char *kFamily = "particleGraph";
  std::string graphFamily() const override { return kFamily; }

  // What a new one's file holds (PhMeta::NewFile): swirls that carry them.
  static std::string newFile(const std::string &variant);
};
