#pragma once

#include "reflection/PhApi.hpp"
#include "scripting/PhScriptDomain.hpp"
#include "scripting/PhScriptLibrary.hpp"
#include "scripting/PhScriptPackage.hpp"

#include <filesystem>
#include <set>
#include <string>
#include <vector>

// What a project's scripts of one language compile as: one library, of every
// script in the asset tree and of those kept inside their assets, which are
// written under the build root for the compiler to see.
//
// How it is built is the language's (build, buildInputs). What it was built
// from, and whether that is still so, is kept here the same way for all.
class PH_API PhScriptLibraryProject {
public:
  struct BuildResult {
    bool success = false;
    std::string libraryPath;
    std::string diagnostic;
    // What the compiler said, one item per message with the line it points at.
    std::vector<PhScriptDiagnostic> diagnostics;
  };

  struct Layout {
    // The language's name; what it builds goes under .phantom/<language>.
    std::string language;
    // What people call it, in the log.
    std::string displayName;
    // Of a script, with its dot.
    std::string extension;
    // A file written among the staged scripts that is none of them.
    std::string generatedSource;
    // Where the build leaves the library, from the build root.
    std::string libraryPath;
    PhScriptLibrary::Kind libraryKind = PhScriptLibrary::Kind::Scripts;
  };

  static std::string buildRootOf(const std::string &projectRoot,
                                 const std::string &language);

  PhScriptLibraryProject(std::string projectRoot, Layout layout);
  virtual ~PhScriptLibraryProject();

  PhScriptLibraryProject(const PhScriptLibraryProject &) = delete;
  PhScriptLibraryProject &operator=(const PhScriptLibraryProject &) = delete;

  const std::string &language() const { return _layout.language; }
  const std::string &displayName() const { return _layout.displayName; }
  const std::string &projectRoot() const { return _projectRoot; }
  const std::string &buildRoot() const { return _buildRoot; }

  // Where a script kept inside its asset is written.
  std::string stagedPathFor(const std::string &moduleId) const;
  bool stageSource(const std::string &moduleId, const std::string &code);
  void unstageSource(const std::string &moduleId);

  // Whether this machine has a toolchain that runs, for build() to use.
  virtual bool canBuild() const = 0;
  // ⚠️ On a thread of its own.
  virtual BuildResult build() = 0;
  // The engine's API as the scripts compile against it, from reflection.
  virtual bool writeApi() = 0;

  const std::string &libraryPath() const { return _libraryPath; }
  PhScriptLibrary::Kind libraryKind() const { return _layout.libraryKind; }
  // Whether the library there was built from exactly what a build now would
  // take.
  bool isUpToDate() const;

  // The library a build leaves beside its record, and whether it was built
  // from the scripts as they are now, wherever the project was then. Where
  // nothing can build, that is the one to load: how an export runs without a
  // toolchain.
  std::string prebuiltLibraryPath() const;
  bool prebuiltMatches() const;
  // What packages it was built with, and their lock (fetchedTextOf's shape).
  std::string prebuiltPackagesText() const;

  // What the last successful fetch was of: its packages, then the lock it
  // left. Empty when none was. Builds depend on exactly these, offline.
  std::string fetchedText() const;
  std::vector<PhScriptPackage> fetchedPackages() const;
  bool setFetched(const std::vector<PhScriptPackage> &packages,
                  const std::string &lockText);
  void clearFetched();
  static std::string fetchedTextOf(const std::vector<PhScriptPackage> &packages,
                                   const std::string &lockText);
  static std::vector<PhScriptPackage>
  packagesOfRecord(const std::string &record);

  // Every file a build takes: a change to one makes the library out of date.
  virtual std::vector<std::filesystem::path> buildInputs() const = 0;

protected:
  std::filesystem::path assetRoot() const;
  std::filesystem::path stagedRoot() const;
  std::string fetchedPath() const;
  const std::set<std::string> &stagedModules() const { return _staged; }
  // Removes what a session before this one staged: the whole folder compiles.
  void sweepStaged() const;
  std::vector<std::filesystem::path>
  scriptsUnder(const std::filesystem::path &folder) const;

  // What a build is made from. ⚠️ Taken as it starts: what changes while the
  // compiler runs is for the next one.
  struct Record {
    std::string inputs;
    std::string sources;
  };
  Record record() const;
  // Files the library a build left with what it was built from.
  void keepBuild(const Record &from) const;

private:
  std::string inputRecordPath() const;
  std::string inputRecord() const;
  // Of the scripts alone.
  std::string sourceRecord() const;

  std::string _projectRoot;
  Layout _layout;
  std::string _buildRoot;
  std::string _libraryPath;
  std::set<std::string> _staged;
};
