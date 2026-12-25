#include "graph/PhShaderPlace.hpp"

#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPluginManifest.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <mutex>
#include <string_view>
#include <system_error>

namespace fs = std::filesystem;

namespace {

// The platform's form of a shader, which PhGpuShader and PhGpuComputePipeline
// read a ".spv" path as.
std::string_view extensionOf(PhShaderPlace::Stage stage) {
#if defined(PH_PLATFORM_WINDOWS)
  constexpr std::string_view kExtensions[] = {".vert.dxil", ".frag.dxil",
                                              ".comp.dxil"};
#elif defined(PH_PLATFORM_MACOS)
  constexpr std::string_view kExtensions[] = {".vert.msl", ".frag.msl",
                                              ".comp.msl"};
#else
  constexpr std::string_view kExtensions[] = {".vert.spv", ".frag.spv",
                                              ".comp.spv"};
#endif
  return kExtensions[static_cast<size_t>(stage)];
}

} // namespace

PhShaderPlace PhShaderPlace::of(const std::string &id) {
  // Without a project there is no folder of its to write into.
  const std::string root =
      PhFilePath::isProjectRootChosen() ? "project://.phantom" : "cache://";
  PhShaderPlace place;
  place.name = std::format("{}/shaders/{}/{}", root,
                           PhPluginManifest::platformTag(), id);
  place.folder = PhFilePath::resolve(place.name);
  return place;
}

PhShaderPlace PhShaderPlace::ofPreviews() {
  PhShaderPlace place;
  place.name = std::format("cache://shader-previews/{}",
                           PhPluginManifest::platformTag());
  place.folder = PhFilePath::resolve(place.name);
  static std::once_flag once;
  std::call_once(once, [&] {
    constexpr std::chrono::days kKept{14};
    const auto now = fs::file_time_type::clock::now();
    std::error_code error;
    for (const auto &entry : fs::directory_iterator(place.folder, error)) {
      std::error_code gone;
      if (const auto written = fs::last_write_time(entry.path(), gone);
          !gone && now - written > kKept)
        fs::remove(entry.path(), gone);
    }
  });
  return place;
}

fs::path PhShaderPlace::file(const std::string &key, Stage stage) const {
  return folder / (key + std::string(extensionOf(stage)));
}

std::vector<PhShaderGraphIssue>
PhShaderPlace::compile(const PhShaderGraphCompiler &compiler,
                       const PhShaderGraphCompiler::PassSource &shader,
                       Stage stage) const {
  std::error_code error;
  const fs::path target = file(shader.key, stage);
  if (PhFile::exists(PhFilePath::toUtf8(target)))
    return {};
  // Under another name until it is whole: a program killed while compiling
  // would otherwise find half a shader under the right one. One of its own:
  // code undone and redone may be compiled twice at once.
  static std::atomic<uint32_t> count = 0;
  const fs::path partial =
      folder / std::format("{}.{}.partial", shader.key, ++count);
  if (auto issues =
          compiler.compile(shader.code, PhFilePath::toUtf8(partial), stage);
      !issues.empty()) {
    fs::remove(partial, error);
    return issues;
  }
  if (PhFile::rename(PhFilePath::toUtf8(partial), PhFilePath::toUtf8(target)))
    return {};
  // Windows refuses to replace a file that is in use, such as by another that
  // compiled the same: that one is as good.
  const bool there = fs::exists(target, error);
  fs::remove(partial, error);
  if (there)
    return {};
  return {{"", std::format("Could not write {}", PhFilePath::toUtf8(target))}};
}

void PhShaderPlace::removeOthers(const std::vector<std::string> &keys,
                                 Stage stage) const {
  const std::string_view extension = extensionOf(stage);
  std::error_code error;
  for (const auto &entry : fs::directory_iterator(folder, error)) {
    const std::string name = PhFilePath::toUtf8(entry.path().filename());
    if (name.ends_with(extension) &&
        std::ranges::find(
            keys, name.substr(0, name.size() - extension.size())) == keys.end())
      fs::remove(entry.path(), error);
  }
}
