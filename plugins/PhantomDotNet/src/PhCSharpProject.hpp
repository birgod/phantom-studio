#pragma once

#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptPackage.hpp>

#include <set>
#include <stop_token>
#include <string>
#include <vector>

// The project's C# scripts, compiled as one assembly.
//
// C# does not compile a file at a time, so "one script asset = one module"
// (which is how Python works here) does not carry over: every .cs in the
// project is compiled together, and a change to one means rebuilding the set.
// That difference is contained here so the rest of the scripting system keeps
// its own model.
class PhCSharpProject {
public:
  struct BuildResult {
    bool success = false;
    std::string assemblyPath;
    std::string diagnostic; // compiler output when it failed
    // The same, one item per compiler message with the line it points at.
    std::vector<PhScriptDiagnostic> diagnostics;
  };

  // What a `dotnet` run said.
  struct ToolResult {
    int code = -1;
    std::string output; // its last lines
    bool stopped = false;
  };

  PhCSharpProject(std::string dotnetExecutable, std::string projectRoot,
                  std::string buildRoot);

  // Runs `dotnet args...` until it ends or `stop` is asked, keeping the last
  // `keepLines` lines it printed (0: all). `environment` adds to dotnet's;
  // `directory` is where it looks for nuget.config first.
  static ToolResult
  run(const std::string &dotnet, const std::vector<std::string> &args,
      std::stop_token stop, size_t keepLines = 30,
      const std::vector<std::pair<std::string, std::string>> &environment = {},
      const std::string &directory = {});

  // Where a project's build goes.
  static std::string buildRootOf(const std::string &projectRoot);

  // Write the .csproj covering the project's C#. Generated rather than
  // authored: the file list is whatever the asset tree holds, and asking the
  // user to maintain it would be a second source of truth. It references the
  // packages restored last (restoredPackages()), so a build never fetches a
  // package nobody has said may be fetched.
  bool writeProjectFile();

  // Restore `packages` -- the .csproj is written with them -- against the
  // lock, packages.lock.json at the project root. `relock` works the
  // versions out again and rewrites it; otherwise the lock has to answer.
  ToolResult restore(
      const std::vector<PhScriptPackage> &packages, bool relock,
      std::stop_token stop,
      const std::vector<std::pair<std::string, std::string>> &environment = {});

  // What the last successful restore was of: its packages, then the lock it
  // left. Empty when none was. Builds reference exactly these.
  std::string restoredText() const;
  std::vector<PhScriptPackage> restoredPackages() const;
  bool setRestored(const std::vector<PhScriptPackage> &packages,
                   const std::string &lockText);
  void clearRestored();
  static std::string
  restoredTextOf(const std::vector<PhScriptPackage> &packages,
                 const std::string &lockText);

  std::string lockPath() const;

  // Put a module's code where the compiler will find it. Only for scripts kept
  // inside an asset; one already on disk in the asset tree is compiled where it
  // lies, so the file the author edits is the file that builds.
  bool stageSource(const std::string &moduleId, const std::string &code);
  void unstageSource(const std::string &moduleId);
  std::string stagedPathFor(const std::string &moduleId) const;

  // Compile. Slow by the standards of a keystroke (seconds), so callers
  // debounce rather than build per edit.
  BuildResult build();

  // Whether the assembly on disk is already the answer: it was built from
  // exactly these files as they are now. MSBuild works this out too, but only
  // after paying for its own startup, on every launch of the editor.
  bool isUpToDate() const;

  const std::string &assemblyPath() const { return _assemblyPath; }

  // Whether this machine has what build() runs: the dotnet CLI and an SDK
  // (a runtime alone runs scripts but compiles nothing).
  bool canBuild() const;
  // Whether the assembly beside its record was built from the scripts as
  // they are now, wherever the project was then. Where nothing can build,
  // that is the one to load: how an export runs without the SDK.
  bool prebuiltMatches() const;
  // What packages the assembly was built with, and their lock: what a
  // machine that cannot restore has instead (restoredTextOf's shape).
  std::string prebuiltPackagesText() const;
  static std::vector<PhScriptPackage>
  packagesOfRecord(const std::string &record);

private:
  // One MSBuild diagnostic line as an item, its path resolved.
  PhScriptDiagnostic diagnosticOf(const std::string &line) const;
  bool writeProjectText(const std::vector<PhScriptPackage> &packages);
  // The properties both build and restore pass: they have to agree, or a
  // build reads the assets of a restore that went elsewhere.
  std::vector<std::string> outputArguments() const;
  std::string restoredPath() const;
  // The scripts the assembly compiles, as phScriptSourceRecord has them; and
  // every input to the build, the project file and the engine API too.
  std::string sourceRecord() const;
  std::string inputRecord() const;

  std::string _dotnet;
  // Modules whose code lives in an asset rather than on disk, and so is written
  // out for the compiler. Everything else under the staged directory is from a
  // session that is over.
  std::set<std::string> _staged;
  std::string _projectRoot;
  std::string _buildRoot;
  std::string _projectFile;
  std::string _assemblyPath;

  // What the assembly was built from, beside it. Written on a successful
  // build and read by isUpToDate().
  std::string manifestPath() const;
  // Every file the .csproj compiles, plus the .csproj, sorted. Reading the
  // globs the project file declares rather than a second list of what they
  // ought to match.
  std::vector<std::string> buildInputs() const;
};
