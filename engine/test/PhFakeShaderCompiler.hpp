#pragma once

#include <graph/PhShaderGraphCompiler.hpp>
#include <os/PhFilePath.hpp>

#include <fstream>
#include <string>
#include <vector>

// "Compiles" any shader graph into one with a value of each kind.
class FakeShaderCompiler : public PhShaderGraphCompiler {
public:
  std::string name() const override { return "fake"; }
  std::string version() const override { return "1"; }
  Source generate(const PhArchive &, const std::string &) const override {
    Source source;
    source.key = "key";
    source.program.values = {
        {"tint", "color", "What it is tinted", {0.25f, 0.5f, 0.75f, 1.0f}},
        {"offset", "float2", "", {1.0f, 2.0f}},
        {"wear", "float", "", {0.125f}}};
    return source;
  }
  PointSource readPoints(const std::string &) const override {
    return {.code = {}, .key = "key", .program = {}, .error = {}};
  }
  std::vector<PhShaderGraphIssue>
  compile(const std::string &, const std::string &path, Stage) const override {
    std::ofstream(PhFilePath::fromUtf8(path)) << "shader";
    return {};
  }
};
