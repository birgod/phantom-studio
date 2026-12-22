#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhShaderGraphCompiler.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/graph/PhGraphModelResource.hpp"

#include <chrono>
#include <memory>
#include <string>
#include <vector>

// How a surface looks, drawn as nodes: made into a shader that a graph material
// (PhGraphMaterial3dResource) draws with, any number of them each with values
// of its own.
//
// The shader is compiled by a plugin (PhShaderGraphCompiler) as the graph is
// edited, off the engine's thread, and kept in the project's .phantom folder.
// With no such plugin -- an exported project -- what was compiled is used as it
// is. While an edit does not compile, the last shader that did goes on drawing.
class PH_API PhShaderGraphResource : public PhGraphModelResource {
private:
  struct Impl;
  std::shared_ptr<Impl> _impl;

public:
  PhShaderGraphResource();
  ~PhShaderGraphResource() override;

  PhShaderGraphResource(const PhShaderGraphResource &) = delete;
  PhShaderGraphResource &operator=(const PhShaderGraphResource &) = delete;
  PhShaderGraphResource(PhShaderGraphResource &&) = delete;
  PhShaderGraphResource &operator=(PhShaderGraphResource &&) = delete;

  static constexpr const char *kFamily = "shader";
  std::string graphFamily() const override { return kFamily; }

  bool loadSource(const std::string &path) override;

  // What to draw with; null until there is one. Any thread.
  std::shared_ptr<const PhShaderGraphProgram> program() const;
  // Why the graph as it is now is not what is drawn. Any thread.
  std::vector<PhShaderGraphIssue> issues() const;
  PhDiagnostic status() const;

  // Make the shader again if it is not of the graph as it is and of the
  // compiler there is: after a plugin brought one. Returns at once.
  void build();
  // Until no build is under way, at most `timeout`. True when none is.
  bool waitBuilt(std::chrono::milliseconds timeout) const;

  // What a material can set: a list of {name, type, description, default}.
  PhVariant parameters() const;

  // What a new one's file holds (PhMeta::NewFile): a surface to start from.
  static std::string newFile(const std::string &variant);

protected:
  void modelChanged() override;
};
