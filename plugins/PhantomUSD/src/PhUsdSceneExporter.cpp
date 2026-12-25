#include "PhUsdSceneExporter.hpp"

#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "PhUsdPackage.hpp"
#include "PhUsdStageWriter.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <system_error>

#include <pxr/usd/sdf/layer.h>

namespace fs = std::filesystem;

const std::vector<std::string> &PhUsdSceneExporter::extensions() const {
  static const std::vector<std::string> extensions{"usdz", "usd", "usdc",
                                                   "usda"};
  return extensions;
}

PhSceneExport3d PhUsdSceneExporter::write(const PhNode3d &root,
                                          const std::string &path) {
  PhSceneExport3d result;
  const fs::path target = PhFilePath::resolve(path);
  const std::string extension =
      PhString::toLower(PhFilePath::toUtf8(target.extension()));
  if (std::ranges::none_of(extensions(), [&](const std::string &each) {
        return extension == "." + each;
      })) {
    result.error = "a stage is a .usdz, .usd, .usdc or .usda file";
    return result;
  }
  std::error_code error;
  fs::create_directories(target.parent_path(), error);

  // A package is made of a folder, a part at a time.
  const bool packed = extension == ".usdz";
  const std::string stem = PhFilePath::toUtf8(target.stem());
  const fs::path folder = packed ? phUsdFreshFolder() : target.parent_path();
  const std::string pictures = packed ? "textures" : stem + "_textures";
  PhUsdStageWriting options;
  options.name = stem;
  options.pictures = folder / PhFilePath::fromUtf8(pictures);
  options.from = "./" + pictures;
  std::map<std::string, int> leftOut;
  const pxr::UsdStageRefPtr stage = phUsdWriteStage(root, options, leftOut);
  if (!packed) {
    result.done = stage->GetRootLayer()->Export(PhFilePath::toUtf8(target));
  } else {
    fs::create_directories(folder, error);
    const fs::path inside = PhFilePath::fromUtf8(stem + ".usdc");
    const fs::path made = folder / "made.usdz";
    result.done =
        stage->GetRootLayer()->Export(PhFilePath::toUtf8(folder / inside)) &&
        phUsdPack(folder, inside, PhFilePath::toUtf8(made));
    if (result.done) {
      fs::copy_file(made, target, fs::copy_options::overwrite_existing, error);
      result.done = !error;
    }
    std::error_code ignored;
    fs::remove_all(folder, ignored);
  }
  if (!result.done)
    result.error = "'" + PhFilePath::toUtf8(target) + "' could not be written" +
                   (error ? ": " + error.message() : std::string());
  for (const auto &[what, count] : leftOut)
    result.leftOut.push_back(std::to_string(count) + " " + what);
  if (!result.done)
    PH_LOG_ERROR("PhUsdSceneExporter: {}", result.error);
  return result;
}

PH_REGISTRATION {
  PhType<PhUsdSceneExporter>("UsdSceneExporter")
      .module("USD")
      .constructor<>()
      .base<PhSceneExporter3dInterface>()
      .typeMeta(PhMeta::Description,
                "Writes a 3D scene as a Universal Scene Description file");
}
