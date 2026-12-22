#pragma once

#include <graph/PhShaderGraphCompiler.hpp>

// The compiler: PhShaderWriter's HLSL through the shadercross tool the plugin
// carries, run as a program of its own. It brings LLVM and SDL with it, which
// then stay out of this process, as does anything that crashes them.
class PhShaderCross : public PhShaderGraphCompiler {
public:
  // `root`: the folder with the tool (tools/bin/shadercross) and the headers
  // (shaders/), the plugin's own.
  explicit PhShaderCross(std::string root);

  std::string name() const override { return "shadercross"; }
  std::string version() const override { return _version; }
  Source generate(const PhArchive &model,
                  const std::string &family) const override;
  std::vector<PhShaderGraphIssue>
  compile(const std::string &code, const std::string &path) const override;

  // Whether the tool is there.
  bool isAvailable() const;

private:
  std::string _tool;
  std::string _headers;
  std::string _version;
};
