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
  // `keepLines` lines it printed (0: all).
  static ToolResult run(const std::string &dotnet,
                        const std::vector<std::string> &args,
                        std::stop_token stop, size_t keepLines = 30);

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
  ToolResult restore(const std::vector<PhScriptPackage> &packages, bool relock,
                     std::stop_token stop);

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

  // Whether the assembly on disk is already the answer: it exists, it was
  // built from exactly these files, and none of them has changed since.
  //
  // MSBuild works this out too, but only after paying for its own startup --
  // and that cost lands on every launch of the editor, where nothing has
  // changed at all. The file list is compared, not just the timestamps, so a
  // script that was deleted is not still in the assembly.
  bool isUpToDate() const;

  const std::string &assemblyPath() const { return _assemblyPath; }

private:
  // One MSBuild diagnostic line as an item, its path resolved.
  PhScriptDiagnostic diagnosticOf(const std::string &line) const;
  bool writeProjectText(const std::vector<PhScriptPackage> &packages);
  // The properties both build and restore pass: they have to agree, or a
  // build reads the assets of a restore that went elsewhere.
  std::vector<std::string> outputArguments() const;
  std::string restoredPath() const;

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
