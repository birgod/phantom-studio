#include "PhStepCodec.hpp"

#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "PhStepCache.hpp"
#include "PhStepReader.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>

namespace {

// A smaller file is read before anybody notices.
constexpr uintmax_t QuickBytes = 512 * 1024;

bool readBytes(const std::string &filepath, std::string &bytes) {
  std::ifstream file(PhFilePath::resolve(filepath), std::ios::binary);
  if (!file)
    return false;
  bytes.assign(std::istreambuf_iterator<char>(file), {});
  return true;
}

} // namespace

const char *PhStepCodec::name() const { return "step"; }

const std::vector<std::string> &PhStepCodec::extensions() const {
  static const std::vector<std::string> extensions{"step", "stp"};
  return extensions;
}

bool PhStepCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                         const Ph3dDecodeParams &params) const {
  std::string bytes;
  if (!readBytes(filepath, bytes)) {
    PH_LOG_WARN("PhStepCodec: cannot open '{}'", filepath);
    return false;
  }

  PhStepOptions options;
  if (const auto it = params.find("upAxis"); it != params.end())
    options.zUp = it->second.toString() != "y";
  if (const auto it = params.find("maxError");
      it != params.end() && it->second.toDouble() > 0.0)
    options.maxError = it->second.toDouble();

  const PhStepCache cache(filepath, bytes, options);
  if (cache.load(out))
    return true;
  // One at a time: a second reader of the same file finds what the first made.
  static std::mutex mutex;
  const std::lock_guard lock(mutex);
  if (cache.load(out))
    return true;

  PH_LOG_INFO("PhStepCodec: converting '{}' ({:.1f} MB)...", filepath,
              static_cast<double>(bytes.size()) / 1e6);
  const auto start = std::chrono::steady_clock::now();
  bool isWhole = true;
  std::string error;
  if (!PhStepReader::read(PhFilePath::resolveString(filepath), bytes, options,
                          out, isWhole, error)) {
    PH_LOG_WARN("PhStepCodec: cannot read '{}': {}", filepath, error);
    return false;
  }
  size_t triangles = 0;
  for (const auto &primitive : out.primitives)
    triangles += primitive.mesh.indices.size() / 3;
  PH_LOG_INFO(
      "PhStepCodec: converted '{}' in {:.1f} s: {} nodes, {} meshes, {} "
      "triangles",
      filepath,
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
          .count(),
      out.nodes.size(), out.primitives.size(), triangles);
  if (isWhole)
    cache.store(out);
  return true;
}

bool PhStepCodec::needsConversion(const std::string &filepath) const {
  std::error_code error;
  const uintmax_t size =
      std::filesystem::file_size(PhFilePath::resolve(filepath), error);
  std::string bytes;
  return !error && size > QuickBytes && readBytes(filepath, bytes) &&
         !PhStepCache(filepath, bytes, {}).contains();
}

PH_REGISTRATION {
  PhType<PhStepCodec>("StepCodec")
      .module("OpenCASCADE")
      .constructor<>()
      .base<Ph3dCodecInterface>();
}
