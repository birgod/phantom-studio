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

struct PhInlinedGraph;

// A graph asset that is made into a shader. What it is the shader of is the
// subclass's to say (PhShaderGraphResource: a 3D surface,
// PhLayerShaderResource: a 2D layer, PhParticleGraphResource: how particles
// move, PhGeometryGraphResource: a solid); how it gets one is the same for all,
// and here.
//
// The shader is compiled by a plugin (PhShaderGraphCompiler) as the graph is
// edited, off the engine's thread, and kept in the project's .phantom folder.
// With no such plugin -- an exported project -- what was compiled is used as it
// is. While an edit does not compile, the last shader that did goes on drawing.
// What it has as a part (PhShaderFunctionResource) is part of it: an edit there
// is an edit here.
class PH_API PhCompiledGraphResource : public PhGraphModelResource {
private:
  struct Impl;
  std::shared_ptr<Impl> _impl;

public:
  ~PhCompiledGraphResource() override;

  PhCompiledGraphResource(const PhCompiledGraphResource &) = delete;
  PhCompiledGraphResource &operator=(const PhCompiledGraphResource &) = delete;
  PhCompiledGraphResource(PhCompiledGraphResource &&) = delete;
  PhCompiledGraphResource &operator=(PhCompiledGraphResource &&) = delete;

  bool loadSource(const std::string &path) override;

  // What to draw with; null until there is one. Any thread.
  std::shared_ptr<const PhShaderGraphProgram> program() const;
  // Why the graph as it is now is not what is drawn. Any thread.
  std::vector<PhShaderGraphIssue> issues() const;
  PhDiagnostic status() const;

  // The graph with the graphs it has as parts written in place, another one
  // after each edit; null until there is one. Any thread.
  std::shared_ptr<const PhInlinedGraph> whole() const;

  // Make the shader again if it is not of the graph as it is and of the
  // compiler there is: after a plugin brought one. Returns at once.
  void build();
  // Until no build is under way, at most `timeout`. True when none is.
  bool waitBuilt(std::chrono::milliseconds timeout) const;

  // What its users can set: a list of {name, type, description, default}, and
  // of a number that says so {min, max, choices: a list of {name, value}}.
  PhVariant parameters() const;

protected:
  // What draws with its shaders. Functions rather than virtuals: a build may
  // outlive the resource.
  struct Drawing {
    // Makes what a first draw with the shader would have to, before program()
    // gives it. On the thread that compiled it.
    void (*prepare)(const PhShaderGraphProgram &program) = nullptr;
    // Lets go of what was made of a shader (PhShaderGraphProgram::shader) that
    // another has replaced. On the engine's thread.
    void (*drop)(const std::string &shader) = nullptr;
    // Whether there is a shader to make of a model; there always is without it.
    // Of one that has none nothing is wrong, and program() is null.
    bool (*isShader)(const PhArchive &model) = nullptr;
    // What a model is to the compiler, where that is not the model itself.
    // isShader() is asked of this one.
    PhArchive (*asShader)(const PhArchive &model) = nullptr;
  };
  explicit PhCompiledGraphResource(const Drawing &drawing);

  void modelChanged() override;

private:
  // One it has as a part may be another now.
  void partsChanged();
};
