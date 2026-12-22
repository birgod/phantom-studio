#include "PhShaderCross.hpp"

#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <network/PhWebhookSignature.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhProcess.hpp>
#include <plugin/PhPluginManifest.hpp>
#include <serialization/PhIdRemap.hpp>
#include "PhShaderWriter.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <regex>
#include <sstream>

namespace fs = std::filesystem;

namespace {

// Tens of milliseconds are usual; a machine busy with everything else may take
// a hundred times that, and one that takes this long is stuck.
constexpr std::chrono::seconds kTimeout{60};

std::string hashOf(const std::string &text) {
  return phHexEncode(phSha256(text));
}

std::string contentOf(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

// "node:<id>:12:3: error: use of undeclared identifier 'x'"
std::vector<PhShaderGraphIssue> issuesIn(const std::string &output) {
  static const std::regex kLine(
      R"((?:[^\n]*?node:([^:\n]*)|[^\n]*?):\d+:\d+: error: ([^\n]*))");
  std::vector<PhShaderGraphIssue> issues;
  for (std::sregex_iterator it(output.begin(), output.end(), kLine), end;
       it != end; ++it)
    issues.push_back({(*it)[1].str(), (*it)[2].str()});
  return issues;
}

} // namespace

PhShaderCross::PhShaderCross(std::string root) {
  const fs::path folder = PhFilePath::fromUtf8(root);
#ifdef PH_PLATFORM_WINDOWS
  const fs::path tool = folder / "tools" / "bin" / "shadercross.exe";
#else
  const fs::path tool = folder / "tools" / "bin" / "shadercross";
#endif
  _tool = PhFilePath::toUtf8(tool);
  _headers = PhFilePath::toUtf8(folder / "shaders");

  // All that decides what a graph comes out as, besides the graph. The tool by
  // its size: reading tens of megabytes at every start would say no more.
  std::error_code error;
  std::vector<fs::path> headers;
  for (const auto &entry :
       fs::directory_iterator(PhFilePath::fromUtf8(_headers), error))
    if (entry.path().extension() == ".hlsli")
      headers.push_back(entry.path());
  std::ranges::sort(headers);
  std::string all = std::to_string(fs::file_size(tool, error));
  for (const fs::path &header : headers)
    all += contentOf(header);
  _version = hashOf(all).substr(0, 16);
}

bool PhShaderCross::isAvailable() const { return PhFile::exists(_tool); }

PhShaderGraphCompiler::Source
PhShaderCross::generate(const PhArchive &model,
                        const std::string &family) const {
  PhArchive copy = model;
  const auto fresh = PhIdRemap::freshen(copy);
  PhGraph graph;
  graph.setFamily(family);
  if (!PhGraphArchive::loadGraph(graph, copy))
    return {.issues = {{"", "The graph could not be read"}}};
  Source source = PhShaderWriter(graph).run();

  std::unordered_map<std::string, std::string> original;
  for (const auto &[before, now] : fresh)
    original.emplace(now, before);
  const auto restore = [&](std::string &id) {
    if (const auto found = original.find(id); found != original.end())
      id = found->second;
  };
  for (PhShaderGraphIssue &issue : source.issues)
    restore(issue.node);
  // The code too: by the ids of a copy it would be another text each time.
  const auto finish = [&](std::string &code) {
    constexpr std::string_view kMark = "#line 1 \"node:";
    for (size_t at = code.find(kMark); at != std::string::npos;
         at = code.find(kMark, at)) {
      at += kMark.size();
      const size_t end = code.find('"', at);
      std::string id = code.substr(at, end - at);
      restore(id);
      code.replace(at, end - at, id);
    }
    return hashOf(code + _version + PhPluginManifest::platformTag())
        .substr(0, 32);
  };
  source.key = finish(source.code);
  for (PassSource &pass : source.passes)
    pass.key = finish(pass.code);
  return source;
}

std::vector<PhShaderGraphIssue>
PhShaderCross::compile(const std::string &code, const std::string &path) const {
  const std::string text = path + ".hlsl";
  struct Remove {
    const std::string &path;
    ~Remove() { PhFile::remove(path); }
  } const remove{text};
  {
    std::ofstream out(PhFilePath::fromUtf8(text), std::ios::binary);
    out << code;
    if (!out.flush())
      return {{"", std::format("Could not write {}", text)}};
  }

  // As cmake/PhShaders.cmake compiles the engine's own.
  std::vector<std::string> arguments = {text, "--source", "HLSL"};
#if defined(PH_PLATFORM_WINDOWS)
  arguments.insert(arguments.end(),
                   {"--dest", "DXIL", "--skip-spirv-roundtrip"});
#elif defined(PH_PLATFORM_MACOS)
  arguments.insert(arguments.end(), {"--dest", "MSL"});
#else
  arguments.insert(arguments.end(), {"--dest", "SPIRV"});
#endif
  arguments.insert(arguments.end(),
                   {"--stage", "fragment", "--entrypoint", "main", "--include",
                    _headers, "--output", path});

  PhProcess tool;
  if (!tool.start(_tool, arguments))
    return {{"", std::format("Could not run {}", _tool)}};
  tool.closeStdin();
  const auto deadline = std::chrono::steady_clock::now() + kTimeout;
  std::string output;
  for (std::string line;;) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (left.count() <= 0 || !tool.readLineFor(line, left))
      break;
    output += line + "\n";
  }
  int exitCode = -1;
  if (!tool.waitForFinished(
          std::max(std::chrono::duration_cast<std::chrono::milliseconds>(
                       deadline - std::chrono::steady_clock::now()),
                   std::chrono::milliseconds(100)),
          exitCode)) {
    tool.terminate();
    return {{"", "The shader compiler did not finish"}};
  }
  if (exitCode == 0 && PhFile::exists(path))
    return {};
  std::vector<PhShaderGraphIssue> issues = issuesIn(output);
  if (issues.empty())
    issues.push_back({"", std::format("The shader compiler failed ({}): {}",
                                      exitCode, output)});
  return issues;
}
