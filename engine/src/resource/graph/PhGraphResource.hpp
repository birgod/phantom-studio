#pragma once

#include "reflection/PhApi.hpp"
#include "resource/graph/PhGraphModelResource.hpp"

#include <string>

// A graph of the project, as a script is one: what one action does, written
// in nodes. Whoever plays it (a Graph node, a Graph component, a run) makes an
// instance of its own from the model, so an edit reaches them before it is
// saved.
class PH_API PhGraphResource : public PhGraphModelResource {
public:
  // What a new Graph's file holds (PhMeta::NewFile): one ready to start, its
  // Graph Input wired through stand-in work to its Graph Output.
  static std::string newFile(const std::string &variant);
};
