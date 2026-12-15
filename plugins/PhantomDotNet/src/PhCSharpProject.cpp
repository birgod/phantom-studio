#include "PhCSharpProject.hpp"

#include <core/PhLog.hpp>
#include <os/PhAtomicFile.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhProcess.hpp>
#include <scripting/PhScriptBuildRecord.hpp>
#include "PhDotNetPaths.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <mutex>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace {

// One dotnet at a time: a restore and a build of the same project write the
// same obj/, and MSBuild does not lock it.
std::mutex gToolMutex;

std::string xmlEscaped(const std::string &text) {
  std::string out;
  for (char c : text) {
    switch (c) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    default:
      out += c;
    }
  }
  return out;
}

std::string readText(const std::string &path) {
  PhFile file(path);
  return file.open(PhFile::ReadOnly | PhFile::Text) ? file.readAll()
                                                    : std::string();
}

} // namespace

PhCSharpProject::ToolResult PhCSharpProject::run(
    const std::string &dotnet, const std::vector<std::string> &args,
    std::stop_token stop, size_t keepLines,
    const std::vector<std::pair<std::string, std::string>> &environment,
    const std::string &directory) {
  PhCSharpProject::ToolResult result;
  PhProcess process;
  process.setProcessGroup(true);
  std::vector<PhProcess::EnvVar> variables = {
      {"DOTNET_CLI_TELEMETRY_OPTOUT", "1"}, {"DOTNET_NOLOGO", "1"}};
  variables.insert(variables.end(), environment.begin(), environment.end());
  if (!process.start(dotnet, args, variables, {}, directory)) {
    result.output = "Could not run " + dotnet;
    return result;
  }
  std::deque<std::string> tail;
  std::string line;
  const auto keep = [&](std::string text) {
    if (text.empty())
      return;
    tail.push_back(std::move(text));
    if (keepLines && tail.size() > keepLines)
      tail.pop_front();
  };
  while (true) {
    if (stop.stop_requested()) {
      process.terminate();
      process.wait();
      result.stopped = true;
      return result;
    }
    if (process.readLineFor(line, std::chrono::milliseconds(200)))
      keep(line);
    else if (!process.isRunning())
      break;
  }
  while (process.readLineFor(line, std::chrono::milliseconds(0)))
    keep(line);
  result.code = process.wait();
  for (const auto &kept : tail)
    result.output += kept + "\n";
  return result;
}

std::string PhCSharpProject::buildRootOf(const std::string &projectRoot) {
  return (fs::path(projectRoot) / ".phantom" / "csharp").string();
}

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
  return writeProjectText(restoredPackages());
}

bool PhCSharpProject::writeProjectText(
    const std::vector<PhScriptPackage> &packages) {
  std::error_code ec;
  fs::create_directories(fs::path(_buildRoot) / "src", ec);
  fs::create_directories(fs::path(_buildRoot) / "api", ec);
  if (ec)
    return false;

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
  const fs::path engineAssembly = phDotNetManagedDir() / "PhantomDotNet.dll";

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
  project += "    <TargetFramework>net11.0</TargetFramework>\n";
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
  if (!packages.empty()) {
    // Every machine restores the versions the lock names. Restored by the
    // package backend, not by a build: a build must not fetch what nobody
    // agreed to (the lock is only ever written by `restore`).
    project +=
        "    <RestorePackagesWithLockFile>true</RestorePackagesWithLockFile>\n";
    // A class library leaves its packages in the NuGet cache; the scripts'
    // load context resolves them beside PhantomScripts.dll.
    project +=
        "    <CopyLocalLockFileAssemblies>true</CopyLocalLockFileAssemblies>\n";
    std::string sources;
    for (const PhScriptPackage &package : packages) {
      if (package.source.empty())
        continue;
      std::string source = package.source;
      if (source.find("://") == std::string::npos &&
          PhFilePath::fromUtf8(source).is_relative())
        source = PhFilePath::toUtf8(fs::path(_projectRoot) /
                                    PhFilePath::fromUtf8(source));
      if (sources.find(source) == std::string::npos)
        sources += (sources.empty() ? "" : ";") + source;
    }
    if (!sources.empty())
      project += "    <RestoreAdditionalProjectSources>" + xmlEscaped(sources) +
                 "</RestoreAdditionalProjectSources>\n";
  }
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
  if (!packages.empty()) {
    project += "  <ItemGroup>\n";
    for (const PhScriptPackage &package : packages)
      // No version: the newest stable, which the lock then holds.
      project += "    <PackageReference Include=\"" + xmlEscaped(package.name) +
                 "\" Version=\"" +
                 xmlEscaped(package.version.empty() ? "*" : package.version) +
                 "\" />\n";
    project += "  </ItemGroup>\n";
  }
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
  // What the build references: a restore that changed it changed the build.
  if (std::error_code ec; fs::exists(restoredPath(), ec))
    inputs.push_back(fs::path(restoredPath()).generic_string());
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
  // By content, the record taken when the build started: an edit made while
  // it ran is older than the assembly, and a timestamp would call it built.
  // The file list is part of it, so a deleted script is not still in the
  // assembly.
  std::error_code ec;
  if (!fs::exists(_assemblyPath, ec))
    return false;
  PhFile recorded(manifestPath());
  return recorded.open(PhFile::ReadOnly | PhFile::Text) &&
         recorded.readAll() == inputRecord();
}

std::string PhCSharpProject::inputRecord() const {
  std::vector<fs::path> inputs;
  for (const std::string &input : buildInputs())
    inputs.push_back(PhFilePath::fromUtf8(input));
  return phScriptSourceRecord(_projectRoot, inputs);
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

std::vector<std::string> PhCSharpProject::outputArguments() const {
  return {"-p:BaseIntermediateOutputPath=" +
              (fs::path(_buildRoot) / "obj/").string(),
          // Or MSBuild would put bin/ and obj/ beside the project file, which
          // is the user's own folder.
          "-p:BaseOutputPath=" + (fs::path(_buildRoot) / "bin/").string()};
}

std::string PhCSharpProject::lockPath() const {
  return (fs::path(_projectRoot) / "packages.lock.json").string();
}

std::string PhCSharpProject::restoredPath() const {
  return (fs::path(_buildRoot) / "packages.restored").string();
}

std::string
PhCSharpProject::restoredTextOf(const std::vector<PhScriptPackage> &packages,
                                const std::string &lockText) {
  // One line a package, then a blank line, then the lock: the packages are
  // what the .csproj references, the lock is what makes the text change when
  // the versions do.
  std::string text;
  for (const PhScriptPackage &package : packages)
    text +=
        package.name + "\t" + package.version + "\t" + package.source + "\n";
  return text + "\n" + lockText;
}

std::string PhCSharpProject::restoredText() const {
  return readText(restoredPath());
}

std::vector<PhScriptPackage> PhCSharpProject::restoredPackages() const {
  return packagesOfRecord(restoredText());
}

std::vector<PhScriptPackage>
PhCSharpProject::packagesOfRecord(const std::string &record) {
  std::vector<PhScriptPackage> packages;
  std::istringstream text(record);
  std::string line;
  while (std::getline(text, line) && !line.empty()) {
    PhScriptPackage package;
    std::istringstream fields(line);
    std::getline(fields, package.name, '\t');
    std::getline(fields, package.version, '\t');
    std::getline(fields, package.source);
    if (!package.name.empty())
      packages.push_back(std::move(package));
  }
  return packages;
}

bool PhCSharpProject::setRestored(const std::vector<PhScriptPackage> &packages,
                                  const std::string &lockText) {
  std::error_code ec;
  fs::create_directories(_buildRoot, ec);
  return phWriteFileAtomically(restoredPath(),
                               restoredTextOf(packages, lockText));
}

void PhCSharpProject::clearRestored() {
  std::error_code ec;
  fs::remove(restoredPath(), ec);
}

std::string PhCSharpProject::sourceRecord() const {
  std::vector<fs::path> sources;
  const fs::path roots[] = {fs::path(_projectRoot) / "assets",
                            fs::path(_buildRoot) / "src"};
  for (const fs::path &root : roots) {
    std::error_code ec;
    for (const auto &entry : fs::recursive_directory_iterator(root, ec)) {
      std::error_code fileEc;
      if (entry.is_regular_file(fileEc) && entry.path().extension() == ".cs")
        sources.push_back(entry.path());
    }
  }
  return phScriptSourceRecord(_projectRoot, sources);
}

bool PhCSharpProject::canBuild() const {
  if (_dotnet.empty())
    return false;
  std::error_code ec;
  const fs::path dotnet = fs::canonical(_dotnet, ec);
  if (ec)
    return false;
  return !fs::is_empty(dotnet.parent_path() / "sdk", ec) && !ec;
}

bool PhCSharpProject::prebuiltMatches() const {
  std::error_code ec;
  const std::string recorded = readText(
      (fs::path(_buildRoot) / "bin" / "PhantomScripts.sources").string());
  return fs::exists(_assemblyPath, ec) && !recorded.empty() &&
         recorded == sourceRecord();
}

std::string PhCSharpProject::prebuiltPackagesText() const {
  return readText(
      (fs::path(_buildRoot) / "bin" / "PhantomScripts.packages").string());
}

PhCSharpProject::ToolResult PhCSharpProject::restore(
    const std::vector<PhScriptPackage> &packages, bool relock,
    std::stop_token stop,
    const std::vector<std::pair<std::string, std::string>> &environment) {
  std::lock_guard lock(gToolMutex);
  if (_dotnet.empty())
    return {.output = "No dotnet CLI to restore with"};
  if (!writeProjectText(packages))
    return {.output = "Could not write " + _projectFile};
  std::vector<std::string> args = {
      "restore", _projectFile, relock ? "--force-evaluate" : "--locked-mode",
      "-v", "quiet"};
  const auto output = outputArguments();
  args.insert(args.end(), output.begin(), output.end());
  return run(_dotnet, args, stop, 30, environment, _projectRoot);
}

PhCSharpProject::BuildResult PhCSharpProject::build() {
  std::lock_guard lock(gToolMutex);
  BuildResult result;
  if (!canBuild()) {
    result.diagnostic =
        "There is no .NET SDK here to build the scripts with, and the build "
        "that came with the project is of other sources";
    return result;
  }
  if (!writeProjectFile()) {
    result.diagnostic = "Could not write " + _projectFile;
    return result;
  }

  // What it is built from, as it is now: what changes while the compiler
  // runs is for the next build.
  const std::string inputs = inputRecord();
  const std::string sources = sourceRecord();

  const fs::path output = fs::path(_buildRoot) / "bin";
  PhProcess process;
  // --no-incremental: a build is asked for only when the record says the
  // sources changed, and MSBuild's own check is by time -- it takes an edit
  // made while it last compiled for built, and would skip the compile.
  std::vector<std::string> args = {
      "build",    _projectFile,       "-c", "Release", "-o", output.string(),
      "--nologo", "--no-incremental", "-v", "quiet"};
  const auto common = outputArguments();
  args.insert(args.end(), common.begin(), common.end());
  // The restore inside a build installs what the lock says and never
  // rewrites it: a lock pulled from elsewhere that no longer matches waits
  // for the package backend to restore it, rather than being overwritten.
  if (!restoredPackages().empty())
    args.push_back("-p:RestoreLockedMode=true");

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
  // still is the answer -- and, where the project goes without its build
  // tools (an export), that it may be loaded as it is.
  PhFile::writeTextIfChanged(manifestPath(), inputs);
  PhFile::writeTextIfChanged((output / "PhantomScripts.sources").string(),
                             sources);
  PhFile::writeTextIfChanged((output / "PhantomScripts.packages").string(),
                             restoredText());
  return result;
}
