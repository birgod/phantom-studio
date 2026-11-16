#pragma once

#include <scripting/PhScriptDomain.hpp>

#include <set>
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

  PhCSharpProject(std::string dotnetExecutable, std::string projectRoot,
                  std::string buildRoot);

  // Write the .csproj covering the project's C#. Generated rather than
  // authored: the file list is whatever the asset tree holds, and asking the
  // user to maintain it would be a second source of truth.
  bool writeProjectFile();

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
