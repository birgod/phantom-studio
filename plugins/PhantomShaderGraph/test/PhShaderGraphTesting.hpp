#pragma once

#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphNode.hpp>
#include <os/PhFilePath.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include "PhShaderCross.hpp"
#include "PhShaderWriter.hpp"

#include <atomic>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

// What the tests of the plugin's graphs share.

inline std::string bundle() {
  return PhFilePath::toUtf8(PhFilePath::exeRoot() / "plugins" / "ShaderGraph");
}

// A graph under construction: nodes by type, wires by name.
struct Drawing {
  PhGraph graph;
  explicit Drawing(const char *family = PhShaderGraphResource::kFamily) {
    graph.setFamily(family);
  }

  template <typename T> T *add() {
    return static_cast<T *>(graph.addNode(std::make_shared<T>()));
  }
  void wire(PhGraphNode *from, const char *out, PhGraphNode *to,
            const char *in) {
    ASSERT_TRUE(graph.connectByPortNames(from, out, to, in))
        << from->name() << "." << out << " -> " << to->name() << "." << in;
  }
  PhArchive model() const { return PhGraphArchive::saveGraph(graph); }
};

inline PhShaderGraphCompiler::Source written(const Drawing &drawing) {
  return PhShaderWriter(drawing.graph).run();
}

struct TempProject {
  fs::path path;
  fs::path before = PhFilePath::projectRoot();
  TempProject() {
    // Tests of one name run side by side, in programs of their own.
    const auto *test = ::testing::UnitTest::GetInstance()->current_test_info();
    path = fs::temp_directory_path() /
           (std::string("ph-shader-graph-") + test->test_suite_name() + "-" +
            test->name());
    fs::remove_all(path);
    fs::create_directories(path);
    PhFilePath::setProjectRoot(path);
  }
  ~TempProject() {
    PhFilePath::setProjectRoot(before);
    std::error_code error;
    fs::remove_all(path, error);
  }
};

inline std::vector<PhShaderGraphIssue> compiled(const PhShaderCross &compiler,
                                                const PhArchive &model,
                                                const std::string &family,
                                                const fs::path &folder) {
  const auto source = compiler.generate(model, family);
  if (!source.issues.empty())
    return source.issues;
  // Graphs compiled side by side have passes in common, and Windows lets only
  // one write a file.
  const auto file = [&folder](const std::string &name) {
    static std::atomic<int> count = 0;
    return PhFilePath::toUtf8(folder / std::format("{}.{}.out", name, ++count));
  };
  auto shaders = source.passes;
  shaders.push_back({source.code, source.key});
  if (source.program.shading == PhShaderGraphProgram::Shading::Particles) {
    for (const auto &[name, define] : PhShaderGraphProgram::ParticleForms)
      if (auto issues = compiler.compile(
              (*define ? std::string("#define ") + define + " 1\n" : "") +
                  source.code,
              file(source.key + name), PhShaderGraphCompiler::Stage::Compute);
          !issues.empty())
        return issues;
    return {};
  }
  if (source.program.shading == PhShaderGraphProgram::Shading::Solid) {
    for (const auto &[name, define] : PhShaderGraphProgram::SolidForms)
      if (auto issues = compiler.compile(
              (*define ? std::string("#define ") + define + " 1\n" : "") +
                  source.code,
              file(source.key + name), PhShaderGraphCompiler::Stage::Fragment);
          !issues.empty())
        return issues;
    return {};
  }
  for (const auto &[code, key] : shaders)
    if (auto issues = compiler.compile(code, file(key),
                                       PhShaderGraphCompiler::Stage::Fragment);
        !issues.empty())
      return issues;
  if (!source.offset.code.empty())
    for (const char *placed : {"PH_INSTANCED", "PH_PLACED"})
      if (auto issues = compiler.compile(std::string("#define ") + placed +
                                             " 1\n" + source.offset.code,
                                         file(source.offset.key + placed),
                                         PhShaderGraphCompiler::Stage::Vertex);
          !issues.empty())
        return issues;
  if (!source.cutout.code.empty())
    return compiler.compile(source.cutout.code, file(source.cutout.key),
                            PhShaderGraphCompiler::Stage::Fragment);
  return {};
}

inline std::string text(const std::vector<PhShaderGraphIssue> &issues) {
  std::string all;
  for (const auto &issue : issues)
    all += issue.node + ": " + issue.message + "\n";
  return all;
}
