#include "asset/PhSequenceAssetImporter.hpp"

#include "asset/PhAssetTypeDesc.hpp"
#include "asset/PhFileAssetImporter.hpp"
#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhFileSequence.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace {

// Where the files go, each under its own name.
struct Target {
  std::vector<std::string> files; // where they are
  fs::path folder;
  std::string name;
  bool isCopied = false;

  fs::path of(const std::string &file) const {
    return folder / PhFilePath::fromUtf8(file).filename();
  }
  // Not the one that is there: another one of its name.
  bool isOther(const std::string &file) const {
    std::error_code error;
    const fs::path to = of(file);
    return fs::exists(to, error) &&
           fs::file_size(to, error) !=
               fs::file_size(PhFilePath::fromUtf8(file), error);
  }
  std::vector<std::string> inTheWay() const {
    std::vector<std::string> taken;
    if (isCopied)
      for (const std::string &file : files)
        if (isOther(file))
          taken.push_back(PhFilePath::toUtf8(of(file)));
    return taken;
  }
};

// "smoke" of smoke.0001.vdb.
std::string nameOf(const std::string &file) {
  const std::string stem =
      PhFilePath::toUtf8(PhFilePath::fromUtf8(file).stem());
  std::string name = stem;
  while (!name.empty() && PhString::isAsciiDigit(name.back()))
    name.pop_back();
  while (!name.empty() &&
         std::string_view("._- ").find(name.back()) != std::string_view::npos)
    name.pop_back();
  return name.empty() ? stem : name;
}

Target targetOf(const PhImportContext &context) {
  Target target;
  target.files = PhFileSequence::of(context.sourcePath).files;
  target.name = nameOf(target.files.front());
  const fs::path dir = PhFilePath::resolve(context.targetDir);
  const fs::path from =
      PhFilePath::fromUtf8(target.files.front()).parent_path();
  std::error_code error;
  // They may be where they are to go, or in the folder they would be given.
  if (context.mode == PhAssetMode::Reference ||
      fs::equivalent(from, dir, error)) {
    target.folder = dir;
    return target;
  }
  target.isCopied = true;
  target.folder = dir / PhFilePath::fromUtf8(target.name);
  if (context.keepExisting)
    for (int n = 1; !target.inTheWay().empty(); ++n)
      target.folder =
          dir / PhFilePath::fromUtf8(target.name + " " + std::to_string(n));
  return target;
}

} // namespace

bool PhSequenceAssetImporter::canImport(const PhImportProbe &probe) const {
  if (probe.isDirectory)
    return false;
  // By what the type says, and not by who reads it: the plugin that does may
  // be turned on later. Looked at before the folder is: every file is asked of.
  std::string extension = PhString::toLower(
      PhFilePath::toUtf8(PhFilePath::fromUtf8(probe.sourcePath).extension()));
  if (!extension.empty())
    extension.erase(0, 1);
  const auto &known = PhAssetTypes::describe("VolumeResource").extensions;
  return std::ranges::find(known, extension) != known.end() &&
         PhFileSequence::of(probe.sourcePath).isOne();
}

std::vector<std::string>
PhSequenceAssetImporter::wouldReplace(const PhImportContext &context) const {
  return targetOf(context).inTheWay();
}

PhImportResult PhSequenceAssetImporter::import(const PhImportContext &context) {
  const Target target = targetOf(context);
  if (target.isCopied) {
    std::error_code error;
    fs::create_directories(target.folder, error);
    for (const std::string &file : target.files) {
      const fs::path to = target.of(file);
      if (fs::exists(to, error) && !target.isOther(file))
        continue;
      if (!PhFile::copy(file, PhFilePath::toUtf8(to))) {
        PH_LOG_ERROR("Could not copy '{}', a frame of '{}'", file, target.name);
        return PhImportResult::failure();
      }
    }
  }
  // The first, where it is now, stands for them all.
  PhImportContext first = context;
  first.sourcePath = target.isCopied
                         ? PhFilePath::toUtf8(target.of(target.files.front()))
                         : target.files.front();
  first.targetDir = PhFilePath::toUtf8(target.folder);
  first.keepExisting = false;
  PhImportResult result = PhFileAssetImporter().import(first);
  for (PhImportedAsset &imported : result.assets) {
    imported.asset.mode = context.mode;
    imported.asset.originalName = target.name;
    imported.assetPath = PhFilePath::toUtf8(
        target.folder / PhFilePath::fromUtf8(target.name + ".asset"));
    result.path = imported.assetPath;
  }
  return result;
}
