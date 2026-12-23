#include "scripting/PhScriptLibraryProject.hpp"

#include "os/PhAtomicFile.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "scripting/PhScriptAbi.hpp"
#include "scripting/PhScriptBuildRecord.hpp"

#include <algorithm>
#include <iterator>
#include <sstream>
#include <string_view>

namespace fs = std::filesystem;

namespace {

std::string readText(const fs::path &path) {
  PhFile file(path.string());
  return file.open(PhFile::ReadOnly | PhFile::Text) ? file.readAll()
                                                    : std::string();
}

std::set<std::string> linesOf(const std::string &text) {
  std::set<std::string> lines;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);)
    lines.insert(line);
  return lines;
}

} // namespace

std::string PhScriptLibraryProject::buildRootOf(const std::string &projectRoot,
                                                const std::string &language) {
  return (fs::path(projectRoot) / ".phantom" / language).string();
}

PhScriptLibraryProject::PhScriptLibraryProject(std::string projectRoot,
                                               Layout layout)
    : _projectRoot(std::move(projectRoot)), _layout(std::move(layout)),
      _buildRoot(buildRootOf(_projectRoot, _layout.language)),
      _libraryPath((fs::path(_buildRoot) / _layout.libraryPath).string()) {}

PhScriptLibraryProject::~PhScriptLibraryProject() = default;

fs::path PhScriptLibraryProject::assetRoot() const {
  return fs::path(_projectRoot) / "assets";
}

fs::path PhScriptLibraryProject::stagedRoot() const {
  return fs::path(_buildRoot) / "src";
}

std::string
PhScriptLibraryProject::stagedPathFor(const std::string &moduleId) const {
  // Module ids carry a scheme -- "asset:<id>" -- and a colon in a Windows file
  // name writes an alternate stream of a file named after the scheme, which
  // nothing lists. What Windows refuses in a name is replaced on every
  // platform.
  std::string name = moduleId;
  for (char &c : name)
    if (std::string_view(":*?\"<>|").find(c) != std::string_view::npos)
      c = '_';
  return (stagedRoot() / (name + _layout.extension)).string();
}

bool PhScriptLibraryProject::stageSource(const std::string &moduleId,
                                         const std::string &code) {
  const fs::path path = stagedPathFor(moduleId);
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  if (ec)
    return false;

  PhFile file(path.string());
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text) ||
      !file.write(code))
    return false;
  _staged.insert(moduleId);
  return true;
}

void PhScriptLibraryProject::unstageSource(const std::string &moduleId) {
  _staged.erase(moduleId);
  std::error_code ec;
  fs::remove(stagedPathFor(moduleId), ec);
}

std::vector<fs::path>
PhScriptLibraryProject::scriptsUnder(const fs::path &folder) const {
  std::vector<fs::path> scripts;
  std::error_code ec;
  for (const auto &entry : fs::recursive_directory_iterator(folder, ec)) {
    std::error_code fileEc;
    if (entry.is_regular_file(fileEc) &&
        entry.path().extension() == _layout.extension &&
        entry.path() != stagedRoot() / _layout.generatedSource)
      scripts.push_back(entry.path());
  }
  return scripts;
}

void PhScriptLibraryProject::sweepStaged() const {
  std::set<fs::path> keep;
  for (const std::string &moduleId : _staged)
    keep.insert(fs::path(stagedPathFor(moduleId)));
  std::error_code ec;
  for (const fs::path &script : scriptsUnder(stagedRoot()))
    if (!keep.contains(script))
      fs::remove(script, ec);
}

std::string PhScriptLibraryProject::inputRecordPath() const {
  return (fs::path(_buildRoot) / "library.inputs").string();
}

std::string PhScriptLibraryProject::inputRecord() const {
  // With the ABI: a library of another revision is refused when it is loaded,
  // so it is not one to keep, whatever its sources.
  return "abi\t" + std::to_string(kPhScriptAbiVersion) + "\n" +
         phScriptSourceRecord(_projectRoot, buildInputs());
}

std::string PhScriptLibraryProject::sourceRecord() const {
  std::vector<fs::path> sources = scriptsUnder(assetRoot());
  std::ranges::copy(scriptsUnder(stagedRoot()), std::back_inserter(sources));
  return phScriptSourceRecord(_projectRoot, sources);
}

PhScriptLibraryProject::Record PhScriptLibraryProject::record() const {
  return {.inputs = inputRecord(), .sources = sourceRecord()};
}

bool PhScriptLibraryProject::isUpToDate() const {
  // By content: an edit made while a build ran is older than its library, and
  // a timestamp would call it built. The list of files is part of it, so a
  // deleted script is not taken to be in the library still.
  std::error_code ec;
  if (!fs::exists(_libraryPath, ec))
    return false;
  const std::string recorded = readText(inputRecordPath());
  return !recorded.empty() && recorded == inputRecord();
}

void PhScriptLibraryProject::keepBuild(const Record &from) const {
  PhFile::writeTextIfChanged(inputRecordPath(), from.inputs);

  // Apart from the toolchain's own tree, which an export does not carry.
  std::error_code ec;
  const fs::path shipped = prebuiltLibraryPath();
  fs::create_directories(shipped.parent_path(), ec);
  fs::remove(shipped, ec);
  // A toolchain writes a new file rather than into this one, so a link is
  // enough.
  fs::create_hard_link(_libraryPath, shipped, ec);
  if (ec)
    fs::copy_file(_libraryPath, shipped, fs::copy_options::overwrite_existing,
                  ec);
  PhFile::writeTextIfChanged((shipped.parent_path() / "sources").string(),
                             from.sources);
  PhFile::writeTextIfChanged((shipped.parent_path() / "packages").string(),
                             fetchedText());
}

std::string PhScriptLibraryProject::prebuiltLibraryPath() const {
  return (fs::path(_buildRoot) / "bin" / fs::path(_libraryPath).filename())
      .string();
}

bool PhScriptLibraryProject::prebuiltMatches() const {
  std::error_code ec;
  const std::string recorded =
      readText(fs::path(_buildRoot) / "bin" / "sources");
  if (!fs::exists(prebuiltLibraryPath(), ec) || recorded.empty())
    return false;

  std::set<std::string> built = linesOf(recorded);
  for (const std::string &line : linesOf(sourceRecord()))
    if (built.erase(line) == 0)
      return false;
  // A script kept inside its asset is written out only once something runs it,
  // so one the build had and this project has not yet is no change.
  const std::string staged =
      PhFilePath::toUtf8(
          stagedRoot().lexically_relative(_projectRoot).generic_string()) +
      "/";
  return std::ranges::all_of(built, [&staged](const std::string &line) {
    return line.starts_with(staged);
  });
}

std::string PhScriptLibraryProject::prebuiltPackagesText() const {
  return readText(fs::path(_buildRoot) / "bin" / "packages");
}

std::string PhScriptLibraryProject::fetchedPath() const {
  return (fs::path(_buildRoot) / "packages.fetched").string();
}

std::string PhScriptLibraryProject::fetchedTextOf(
    const std::vector<PhScriptPackage> &packages, const std::string &lockText) {
  // One line a package, then a blank line, then the lock: the packages are
  // what the build depends on, the lock is what makes the text change when
  // the versions do.
  std::string text;
  for (const PhScriptPackage &package : packages) {
    std::string features;
    for (const std::string &feature : package.features)
      features += (features.empty() ? "" : ",") + feature;
    text += package.name + "\t" + package.version + "\t" + features + "\t" +
            package.source + "\n";
  }
  return text + "\n" + lockText;
}

std::string PhScriptLibraryProject::fetchedText() const {
  return readText(fetchedPath());
}

std::vector<PhScriptPackage> PhScriptLibraryProject::fetchedPackages() const {
  return packagesOfRecord(fetchedText());
}

std::vector<PhScriptPackage>
PhScriptLibraryProject::packagesOfRecord(const std::string &record) {
  std::vector<PhScriptPackage> packages;
  std::istringstream text(record);
  std::string line;
  while (std::getline(text, line) && !line.empty()) {
    PhScriptPackage package;
    std::string features;
    std::istringstream fields(line);
    std::getline(fields, package.name, '\t');
    std::getline(fields, package.version, '\t');
    std::getline(fields, features, '\t');
    std::getline(fields, package.source);
    std::istringstream list(features);
    for (std::string feature; std::getline(list, feature, ',');)
      if (!feature.empty())
        package.features.push_back(feature);
    if (!package.name.empty())
      packages.push_back(std::move(package));
  }
  return packages;
}

bool PhScriptLibraryProject::setFetched(
    const std::vector<PhScriptPackage> &packages, const std::string &lockText) {
  std::error_code ec;
  fs::create_directories(_buildRoot, ec);
  return phWriteFileAtomically(fetchedPath(),
                               fetchedTextOf(packages, lockText));
}

void PhScriptLibraryProject::clearFetched() {
  std::error_code ec;
  fs::remove(fetchedPath(), ec);
}
