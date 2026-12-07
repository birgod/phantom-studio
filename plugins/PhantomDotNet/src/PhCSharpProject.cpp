#include "PhCSharpProject.hpp"

#include <core/PhLog.hpp>
#include <os/PhFile.hpp>
#include <os/PhProcess.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <set>

#ifndef PH_DOTNET_MANAGED_DIR
#define PH_DOTNET_MANAGED_DIR ""
#endif

namespace fs = std::filesystem;

PhCSharpProject::PhCSharpProject(std::string dotnetExecutable,
                                 std::string projectRoot, std::string buildRoot)
    : _dotnet(std::move(dotnetExecutable)),
      _projectRoot(std::move(projectRoot)), _buildRoot(std::move(buildRoot)) {
  // At the project root, not beside the build output.
  //
  // This file is what every C# tool -- an external VS Code, Rider, a plain
  // `dotnet build` -- discovers to know what a script compiles against, so it
  // has to be where they look: next to pyrightconfig.json, which is the same
  // thing for the other language. Buried under .phantom it was found by
  // whatever the editor happened to search, which is not a contract.
  _projectFile = (fs::path(_projectRoot) / "PhantomScripts.csproj").string();
  _assemblyPath =
      (fs::path(_buildRoot) / "bin" / "PhantomScripts.dll").string();
}

std::string PhCSharpProject::stagedPathFor(const std::string &moduleId) const {
  // Module ids are project-relative paths, so they nest as directories and two
  // scripts of the same name in different folders stay apart.
  //
  // They also carry a scheme -- "embedded:<owner>", "asset:<id>" -- and a colon
  // in a Windows file name is no file name: "src/embedded:x.cs" is written to
  // an alternate stream of a file called "embedded", which no glob finds, so
  // the script compiled into nothing and its class never existed. What Windows
  // refuses in a name is replaced, on every platform, so a project's staged
  // tree looks the same wherever it was built.
  std::string name = moduleId;
  for (char &c : name) {
    if (c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
        c == '|')
      c = '_';
  }
  return (fs::path(_buildRoot) / "src" / (name + ".cs")).string();
}

bool PhCSharpProject::stageSource(const std::string &moduleId,
                                  const std::string &code) {
  const fs::path path = stagedPathFor(moduleId);
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  if (ec)
    return false;

  PhFile file(path.string());
  if (!file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    return false;
  if (!file.write(code))
    return false;
  _staged.insert(moduleId);
  return true;
}

void PhCSharpProject::unstageSource(const std::string &moduleId) {
  _staged.erase(moduleId);
  std::error_code ec;
  fs::remove(stagedPathFor(moduleId), ec);
}

bool PhCSharpProject::writeProjectFile() {
  std::error_code ec;
  fs::create_directories(fs::path(_buildRoot) / "src", ec);
  fs::create_directories(fs::path(_buildRoot) / "api", ec);
  if (ec)
    return false;

  // Staged files are a copy of what is loaded right now, and the whole
  // directory compiles. One left from a previous session -- an object that was
  // deleted, a script that became an asset -- belongs to nothing and would
  // still compile, which surfaces as the class it declares being defined twice.
  // Swept here rather than at startup because this is the moment the file list
  // is decided, and a module staged this session is in the set by then.
  std::set<fs::path> keep;
  for (const std::string &moduleId : _staged)
    keep.insert(fs::path(stagedPathFor(moduleId)));
  const fs::path stagedRoot = fs::path(_buildRoot) / "src";
  for (const auto &entry : fs::recursive_directory_iterator(stagedRoot, ec)) {
    if (entry.is_regular_file(ec) && entry.path().extension() == ".cs" &&
        !keep.contains(entry.path()))
      fs::remove(entry.path(), ec);
  }

  // Relative to the .csproj, which sits at the project root: a generated
  // file full of absolute paths is not one a teammate can check out.
  const fs::path root = fs::path(_projectRoot);
  const auto relative = [&root](const fs::path &path) {
    std::error_code ec;
    const fs::path result = fs::relative(path, root, ec);
    return (ec ? path : result).generic_string();
  };
  const std::string assets = relative(root / "assets");
  const std::string staged = relative(fs::path(_buildRoot) / "src");
  const std::string generated = relative(fs::path(_buildRoot) / "api");
  const fs::path engineAssembly =
      fs::path(PH_DOTNET_MANAGED_DIR) / "PhantomDotNet.dll";

  // Every C# file in the asset tree compiles together, the way Unity and Godot
  // both work: it is what lets one script name a type from another without an
  // author-maintained project file. Scripts kept inside an asset rather than on
  // disk are staged next to it and swept up the same way.
  //
  // The engine assembly is referenced rather than copied: a script's
  // PhComponent3d has to be the same type the host loaded, not a second copy.
  std::string project;
  project += "<Project Sdk=\"Microsoft.NET.Sdk\">\n";
  project += "  <!-- Generated by Phantom Studio. Do not edit. -->\n";
  project += "  <PropertyGroup>\n";
  project += "    <TargetFramework>net10.0</TargetFramework>\n";
  // Annotations, not warnings.
  //
  // The `?` stays meaningful everywhere -- the generated API is written with it
  // and a script may write it -- but a script is not nagged about null. An
  // exported reference *is* null until the editor fills it, so
  //
  //     [Export] public PhResource _resource = null;
  //
  // is the truth about that member, and a warning saying otherwise is one the
  // author can do nothing useful about. `enable` would have every reference in
  // every script carry a `?` or a `!` for the compiler's benefit.
  //
  // A file that wants the full checking says `#nullable enable` at the top and
  // gets it; this is the default, not a removal.
  project += "    <Nullable>annotations</Nullable>\n";
  // Off, like every other using: a script says where each name it uses comes
  // from. `List<T>` is System.Collections.Generic's, and a file that uses one
  // without saying so reads as if the engine supplied it.
  project += "    <ImplicitUsings>disable</ImplicitUsings>\n";
  project += "    <AssemblyName>PhantomScripts</AssemblyName>\n";
  project +=
      "    <EnableDefaultCompileItems>false</EnableDefaultCompileItems>\n";
  // Portable debug information is what ties a class back to the file that
  // declared it, which is how a class reaches the right script asset.
  project += "    <DebugType>portable</DebugType>\n";
  project += "  </PropertyGroup>\n";
  // No global usings at all -- not ours, not .NET's. A script says where every
  // name it uses comes from, the way the Python side does, and a `using` the
  // project supplies invisibly is one the author is then told is unnecessary
  // when they write it, which reads as the line being wrong.
  project += "  <ItemGroup>\n";
  project += "    <Compile Include=\"" + assets + "/**/*.cs\" />\n";
  project += "    <Compile Include=\"" + staged + "/**/*.cs\" />\n";
  // The engine API, generated from reflection. It compiles here rather than
  // shipping in PhantomDotNet.dll because a plugin's types have to appear the
  // moment the plugin is loaded, and the plugin set is a property of the
  // project, not of the build.
  project += "    <Compile Include=\"" + generated + "/**/*.cs\" />\n";
  project += "  </ItemGroup>\n";
  project += "  <ItemGroup>\n";
  project += "    <Reference Include=\"PhantomDotNet\">\n";
  project += "      <HintPath>" + engineAssembly.string() + "</HintPath>\n";
  project += "      <Private>false</Private>\n";
  project += "    </Reference>\n";
  project += "  </ItemGroup>\n";
  project += "</Project>\n";

  // Only when it changed: the .csproj is an input to the build, so rewriting
  // it identically is enough to make MSBuild recompile everything.
  return PhFile::writeTextIfChanged(_projectFile, project);
}

std::string PhCSharpProject::manifestPath() const {
  return (fs::path(_buildRoot) / "bin" / "PhantomScripts.inputs").string();
}

std::vector<std::string> PhCSharpProject::buildInputs() const {
  std::vector<std::string> inputs{_projectFile};
  const fs::path roots[] = {fs::path(_projectRoot) / "assets",
                            fs::path(_buildRoot) / "src",
                            fs::path(_buildRoot) / "api"};
  for (const fs::path &root : roots) {
    std::error_code ec;
    for (const auto &entry : fs::recursive_directory_iterator(root, ec)) {
      std::error_code fileEc;
      if (entry.is_regular_file(fileEc) && entry.path().extension() == ".cs")
        inputs.push_back(entry.path().generic_string());
    }
  }
  std::ranges::sort(inputs);
  return inputs;
}

bool PhCSharpProject::isUpToDate() const {
  std::error_code ec;
  if (!fs::exists(_assemblyPath, ec))
    return false;
  const auto built = fs::last_write_time(_assemblyPath, ec);
  if (ec)
    return false;

  // The same files as last time. Timestamps alone cannot say a file was
  // deleted, and a class whose script is gone must not survive in the
  // assembly.
  std::string manifest;
  for (const std::string &input : buildInputs())
    manifest += input + "\n";
  PhFile recorded(manifestPath());
  if (!recorded.open(PhFile::ReadOnly | PhFile::Text) ||
      recorded.readAll() != manifest)
    return false;

  for (const std::string &input : buildInputs()) {
    const auto changed = fs::last_write_time(input, ec);
    if (ec || changed > built)
      return false;
  }
  return true;
}

// "path(line,col): error CS0029: message". The place is the one part of an
// MSBuild line that is not localised prose, so it is what is parsed.
PhScriptDiagnostic
PhCSharpProject::diagnosticOf(const std::string &line) const {
  PhScriptDiagnostic item;
  size_t kind = line.find(": error ");
  if (kind == std::string::npos) {
    kind = line.find(": warning ");
    item.warning = true;
  }
  item.message = kind == std::string::npos ? line : line.substr(kind + 2);

  const size_t close =
      kind == std::string::npos ? std::string::npos : line.rfind(')', kind);
  const size_t open =
      close == std::string::npos ? std::string::npos : line.rfind('(', close);
  if (open == std::string::npos || close + 1 != kind)
    return item;

  fs::path file(line.substr(0, open));
  if (file.is_relative())
    file = fs::path(_projectRoot) / file;
  std::error_code ec;
  file = fs::weakly_canonical(file, ec);
  // A staged copy of a script kept inside its asset names no file of the
  // project's; the author edits the asset, not the copy.
  const fs::path staged =
      fs::weakly_canonical(fs::path(_buildRoot) / "src", ec);
  if (std::mismatch(staged.begin(), staged.end(), file.begin(), file.end())
          .first == staged.end())
    return item;

  item.file = file.string();
  item.line = std::atoi(line.c_str() + open + 1);
  return item;
}

PhCSharpProject::BuildResult PhCSharpProject::build() {
  BuildResult result;
  if (_dotnet.empty()) {
    result.diagnostic = "No dotnet CLI to compile with";
    return result;
  }
  if (!writeProjectFile()) {
    result.diagnostic = "Could not write " + _projectFile;
    return result;
  }

  const fs::path output = fs::path(_buildRoot) / "bin";
  PhProcess process;
  const std::vector<std::string> args = {
      "build", _projectFile, "-c", "Release", "-o", output.string(),
      "-p:BaseIntermediateOutputPath=" +
          (fs::path(_buildRoot) / "obj/").string(),
      // Or MSBuild would put bin/ and obj/ beside the project file, which is
      // now the user's own folder.
      "-p:BaseOutputPath=" + (fs::path(_buildRoot) / "bin/").string(),
      "--nologo", "-v", "quiet"};

  if (!process.start(_dotnet, args)) {
    result.diagnostic = "Could not run " + _dotnet;
    return result;
  }

  // What the author needs is the compiler's own words, and only those. The
  // tool prints each error twice -- once where it happened, once in a summary
  // -- and then its own tally and elapsed time, none of which helps anyone fix
  // anything. There is no flag that turns that off, so the diagnostics are
  // picked out instead: ": error " and ": warning " are not localised even
  // where the message after them is, while the summary is entirely so.
  std::vector<std::string> diagnostics;
  std::vector<std::string> everything;
  std::string line;
  while (process.readLine(line)) {
    // The tool ends its lines with CRLF on Windows, and the '\r' left behind
    // would hide the "]" the project suffix is recognised by.
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line.empty())
      continue;
    everything.push_back(line);

    if (line.find(": error ") == std::string::npos &&
        line.find(": warning ") == std::string::npos)
      continue;
    // "... [/path/PhantomScripts.csproj]" -- always the same project, and it
    // pushes the part that matters off the end of the line.
    if (const size_t project = line.rfind(" [");
        project != std::string::npos && line.back() == ']')
      line.resize(project);
    if (std::ranges::find(diagnostics, line) == diagnostics.end()) {
      diagnostics.push_back(line);
      result.diagnostics.push_back(diagnosticOf(line));
    }
  }

  // A failure with nothing that looks like a diagnostic still has to say
  // something, so the raw output stands in rather than an empty message.
  for (const std::string &kept : diagnostics.empty() ? everything : diagnostics)
    result.diagnostic += kept + "\n";

  const int exitCode = process.wait();
  if (exitCode != 0)
    return result;

  if (!fs::exists(_assemblyPath)) {
    result.diagnostic += "The build reported success but produced no assembly";
    return result;
  }

  result.success = true;
  result.assemblyPath = _assemblyPath;
  result.diagnostic.clear();

  // What this assembly was built from, so the next launch can tell that it
  // still is the answer.
  std::string manifest;
  for (const std::string &input : buildInputs())
    manifest += input + "\n";
  PhFile::writeTextIfChanged(manifestPath(), manifest);
  return result;
}
