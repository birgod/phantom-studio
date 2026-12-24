#pragma once

#include <graph/PhShaderGraphCompiler.hpp>

// The compiler: PhShaderWriter's HLSL through the shadercross tool the plugin
// carries, run as a program of its own. It brings LLVM and SDL with it, which
// then stay out of this process, as does anything that crashes them. What
// others wrote in GLSL (PhGlslWriter) goes through glslang before that.
class PhShaderCross : public PhShaderGraphCompiler {
public:
  // `root`: the folder with the tools (tools/bin/shadercross and glslang) and
  // the headers (shaders/), the plugin's own.
  explicit PhShaderCross(std::string root);

  std::string name() const override { return "shadercross"; }
  std::string version() const override { return _version; }
  Source generate(const PhArchive &model,
                  const std::string &family) const override;
  PointSource readPoints(const std::string &code) const override;
  std::vector<PhShaderGraphIssue> compile(const std::string &code,
                                          const std::string &path,
                                          Stage stage) const override;

  // Whether the tool is there.
  bool isAvailable() const;

private:
  // The name of all that `code` comes out as, by this compiler here.
  std::string keyOf(const std::string &code) const;

  std::string _tool;
  std::string _glslTool;
  std::string _headers;
  std::string _version;
};
