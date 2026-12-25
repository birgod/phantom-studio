#pragma once

#include "graph/PhShaderGraphCompiler.hpp"

#include <filesystem>
#include <string>
#include <vector>

// Where shaders compiled as a project is edited are kept: a folder for each
// graph, or code, in the project's .phantom folder, as a path that resolves
// later and as the folder now. A virtual path is resolved on the thread that
// may move it.
struct PhShaderPlace {
  using Stage = PhShaderGraphCompiler::Stage;

  std::string name;
  std::filesystem::path folder;

  static PhShaderPlace of(const std::string &id);
  // Of those that show a pin of a graph (PhShaderGraphCompiler::Preview): one
  // folder for all of them, that is this machine's and no project's. What
  // nobody has compiled for a while goes, once a run.
  static PhShaderPlace ofPreviews();

  // The file of a shader, in the platform's form of it.
  std::filesystem::path file(const std::string &key, Stage stage) const;
  // Compiles one shader into its file, unless it is there. What is wrong.
  std::vector<PhShaderGraphIssue>
  compile(const PhShaderGraphCompiler &compiler,
          const PhShaderGraphCompiler::PassSource &shader, Stage stage) const;
  // All shaders but those of these keys.
  void removeOthers(const std::vector<std::string> &keys, Stage stage) const;
};
