#include "PhRustProject.hpp"

#include <os/PhAtomicFile.hpp>
#include <os/PhFile.hpp>
#include <os/PhProcess.hpp>
#include <scripting/PhScriptStubGenerator.hpp>

#include <algorithm>
#include <chrono>
#include <deque>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace {

// One cargo at a time on a project: a fetch rewrites the Cargo.toml a build
// is reading.
std::mutex gToolMutex;

std::string readText(const std::string &path) {
  PhFile file(path);
  return file.open(PhFile::ReadOnly | PhFile::Text) ? file.readAll()
                                                    : std::string();
}

std::string tomlString(const std::string &text) {
  std::string out = "\"";
  for (char c : text) {
    if (c == '"' || c == '\\')
      out += '\\';
    out += c;
  }
  return out + "\"";
}

constexpr std::string_view kRegistry = "registry:";

// `name = { version = "1", features = ["x"], git = "..." }`. A source with a
// scheme is a git repository, "registry:<name>" one of the project's indexes,
// anything else a path (relative to the project root, where Cargo.toml is).
std::string dependencyOf(const PhScriptPackage &package) {
  std::string spec;
  const auto field = [&spec](const std::string &text) {
    spec += (spec.empty() ? "" : ", ") + text;
  };
  if (!package.version.empty() || package.source.empty() ||
      package.source.starts_with(kRegistry))
    field("version = " +
          tomlString(package.version.empty() ? "*" : package.version));
  if (!package.features.empty()) {
    std::string features;
    for (const std::string &feature : package.features)
      features += (features.empty() ? "" : ", ") + tomlString(feature);
    field("features = [" + features + "]");
  }
  if (package.source.starts_with(kRegistry))
    field("registry = " + tomlString(package.source.substr(kRegistry.size())));
  else if (!package.source.empty())
    field((package.source.find("://") != std::string::npos ? "git = "
                                                           : "path = ") +
          tomlString(package.source));
  return package.name + " = { " + spec + " }\n";
}

const char *kCrateName = "phantom_scripts";

// What cargo calls the shared library it produced.
std::string libraryFileName() {
#ifdef _WIN32
  return std::string(kCrateName) + ".dll";
#elif defined(__APPLE__)
  return std::string("lib") + kCrateName + ".dylib";
#else
  return std::string("lib") + kCrateName + ".so";
#endif
}

// A path component as a Rust identifier. Module names are identifiers, but file
// names are not: "My Script.rs" and "2d.rs" are both perfectly good files and
// neither is a legal `mod` name.
//
// The name is only ever a place in the module tree, and the `#[path]` attribute
// says which file it actually is -- so mangling here costs nothing but has to
// be a function, because a script referring to another (`crate::scripts::foo`)
// has to be able to predict it.
std::string moduleIdentifier(const std::string &name) {
  std::string identifier;
  identifier.reserve(name.size());
  for (const char c : name) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '_')
      identifier += c;
    else
      identifier += '_';
  }
  if (identifier.empty())
    identifier = "_";
  // A leading digit cannot start an identifier, and `r#2d` is not a way out --
  // raw identifiers still have to be identifiers.
  if (identifier.front() >= '0' && identifier.front() <= '9')
    identifier.insert(identifier.begin(), '_');
  return identifier;
}

// Rust keywords cannot name a module even with `#[path]`. Rather than carry the
// full list, the ones a directory is plausibly called are escaped; anything
// else the compiler will say clearly enough.
const std::set<std::string> &reservedWords() {
  static const std::set<std::string> reserved = {
      "as",    "box",   "crate", "fn",    "impl",  "in",    "let",  "loop",
      "mod",   "move",  "mut",   "ref",   "self",  "super", "type", "use",
      "where", "while", "match", "trait", "const", "static"};
  return reserved;
}

std::string moduleSegment(const std::string &name) {
  const std::string identifier = moduleIdentifier(name);
  return reservedWords().contains(identifier) ? "r#" + identifier : identifier;
}

std::string escapeRustString(const std::string &text) {
  std::string escaped;
  escaped.reserve(text.size());
  for (const char c : text) {
    if (c == '\\' || c == '"')
      escaped += '\\';
    escaped += c;
  }
  return escaped;
}

// A tree of module names, so nested directories become nested modules and a
// script reads `crate::scripts::shared::clamp` rather than a flattened name
// nobody would guess.
struct ModuleNode {
  std::map<std::string, ModuleNode> children;
  std::string file; // set on a leaf
};

void emitModules(const ModuleNode &node, std::string &out, int depth) {
  const std::string indent(depth * 4, ' ');
  for (const auto &[name, child] : node.children) {
    if (!child.file.empty() && child.children.empty()) {
      out += std::format("{}#[path = \"{}\"]\n{}pub mod {};\n", indent,
                         escapeRustString(child.file), indent,
                         moduleSegment(name));
    } else {
      // A directory, and possibly a file of the same name beside it. Rust has
      // no way to be both, so the file becomes the directory's own contents.
      out += std::format("{}pub mod {} {{\n", indent, moduleSegment(name));
      if (!child.file.empty())
        out += std::format("{}    include!(\"{}\");\n", indent,
                           escapeRustString(child.file));
      emitModules(child, out, depth + 1);
      out += std::format("{}}}\n", indent);
    }
  }
}

} // namespace

PhRustProject::PhRustProject(std::string cargo, std::string projectRoot,
                             std::string crateDir)
    : PhScriptLibraryProject(
          std::move(projectRoot),
          {.language = "rust",
           .displayName = "Rust",
           .extension = ".rs",
           .generatedSource = "lib.rs",
           .libraryPath = "target/debug/" + libraryFileName()}),
      _cargo(std::move(cargo)), _crateDir(std::move(crateDir)),
      // At the project root: where rust-analyzer looks to know what a script
      // compiles against.
      _manifestPath((fs::path(this->projectRoot()) / "Cargo.toml").string()) {}

bool PhRustProject::writeApi() {
  return PhScriptStubGenerator::writeRust(
      projectRoot(), (fs::path(_crateDir) / "phantom").generic_string());
}

bool PhRustProject::writeManifest() {
  return writeManifestFor(fetchedPackages());
}

bool PhRustProject::writeManifestFor(
    const std::vector<PhScriptPackage> &packages) {
  std::error_code ec;
  fs::create_directories(stagedRoot(), ec);
  if (ec)
    return false;

  // The generated engine API, when there is one. It is written from reflection
  // at the moment a build is needed, so that a type a plugin registered a
  // second ago is in it -- but a project whose scripts only use the runtime
  // still has to compile before that exists.
  const fs::path bindings = fs::path(buildRoot()) / "api";
  const bool hasBindings = fs::exists(bindings / "Cargo.toml", ec);

  const auto relative = [this](const fs::path &path) {
    std::error_code ec;
    const fs::path result = fs::relative(path, fs::path(projectRoot()), ec);
    return (ec ? path : result).generic_string();
  };

  std::string manifest;
  manifest += "# Generated by Phantom Studio. Do not edit.\n";
  manifest += "[package]\n";
  manifest += std::format("name = \"{}\"\n", kCrateName);
  manifest += "version = \"0.1.0\"\n";
  manifest += "edition = \"2021\"\n\n";
  manifest += "[lib]\n";
  // The engine loads this, so it must be a cdylib: a plain dylib carries Rust's
  // own metadata and ABI, which nothing on the engine side speaks.
  manifest += "crate-type = [\"cdylib\"]\n";
  manifest +=
      std::format("path = \"{}\"\n\n", relative(stagedRoot() / "lib.rs"));
  manifest += "[dependencies]\n";
  // Absolute, and pointing into the plugin's own installation. The same trade
  // the C# side makes with its HintPath: a generated manifest naming a machine
  // path is not one a teammate can check out, but the alternative is copying
  // the runtime crate into every project and keeping the copies in step.
  manifest += std::format("phantom = {{ path = \"{}\" }}\n",
                          (fs::path(_crateDir) / "phantom").generic_string());
  if (hasBindings)
    manifest += std::format("phantom_engine = {{ path = \"{}\" }}\n",
                            relative(bindings));
  // Only what was fetched: a build is offline, and a crate nobody agreed to
  // fetch must not have its build script run.
  for (const PhScriptPackage &package : packages)
    manifest += dependencyOf(package);
  manifest += "\n";
  manifest += "[profile.dev]\n";
  // What an editing session wants: produced quickly, and with enough debug
  // information to say which file a panic came from.
  manifest += "opt-level = 0\n";
  manifest += "debug = 1\n";
  // A panic must never unwind across the C ABI, and `abort` would take the
  // editor down with a script's mistake. The boundary catches instead, which
  // needs unwinding to be available.
  manifest += "panic = \"unwind\"\n";

  // Only when it changed: the manifest is an input to the build, so rewriting
  // it identically is enough to make cargo rebuild everything.
  return PhFile::writeTextIfChanged(_manifestPath, manifest);
}

bool PhRustProject::writeModuleTree() {
  sweepStaged();

  // The asset tree and not only what is loaded: a script nothing has asked
  // about still compiles, and its classes still exist.
  ModuleNode root;
  const auto add = [&root](const fs::path &file, const fs::path &base) {
    std::error_code ec;
    fs::path relative = fs::relative(file, base, ec);
    if (ec || relative.empty() || *relative.begin() == "..")
      return;
    relative.replace_extension();

    ModuleNode *node = &root;
    for (const auto &part : relative)
      node = &node->children[part.string()];
    node->file = fs::weakly_canonical(file, ec).generic_string();
  };

  for (const fs::path &script : scriptsUnder(assetRoot()))
    add(script, assetRoot());
  for (const std::string &moduleId : stagedModules())
    add(fs::path(stagedPathFor(moduleId)), stagedRoot());

  std::string source;
  source += "// Generated by Phantom Studio. Do not edit.\n";
  source += "//\n";
  source += "// Every script in the project, as a module. A script refers to\n";
  source += "// another through this tree: `use crate::scripts::shared::*;`\n";
  source += "#![allow(dead_code, unused_imports, non_snake_case)]\n\n";
  // Puts `println!` and friends into textual scope for every module below, so
  // what a script prints reaches the engine's log instead of the process's
  // stdout -- with no line in the script saying so.
  //
  // It has to be here rather than in each file: a module does not inherit its
  // parent's imports, and a glob import cannot shadow a standard macro (the
  // compiler calls the name ambiguous and the file stops compiling). Textual
  // scope is the one mechanism that covers a whole crate.
  source += "#[macro_use]\n";
  source += "extern crate phantom;\n\n";
  emitModules(root, source, 0);

  return PhFile::writeTextIfChanged((stagedRoot() / "lib.rs").string(), source);
}

std::string PhRustProject::lockPath() const {
  return (fs::path(projectRoot()) / "Cargo.lock").string();
}

bool PhRustProject::canBuild() const {
  // A cargo that does not run is none: rustup's proxy stays on the PATH with
  // no toolchain behind it, and taking it for one fails every build the
  // shipped library would have served. Only a yes is kept, so a toolchain
  // installed while the editor runs is seen.
  static std::mutex mutex;
  static std::set<std::string> runs;
  std::error_code ec;
  if (_cargo.empty() || !fs::exists(_cargo, ec))
    return false;
  {
    std::lock_guard lock(mutex);
    if (runs.contains(_cargo))
      return true;
  }
  PhProcess process;
  if (!process.start(_cargo, {"--version"}, environment()))
    return false;
  std::string line;
  while (process.readLine(line)) {
  }
  if (process.wait() != 0)
    return false;
  std::lock_guard lock(mutex);
  runs.insert(_cargo);
  return true;
}

PhRustProject::ToolResult PhRustProject::fetch(
    const std::vector<PhScriptPackage> &packages, bool update,
    std::stop_token stop,
    const std::vector<std::pair<std::string, std::string>> &environment) {
  std::lock_guard lock(gToolMutex);
  ToolResult result;
  if (_cargo.empty()) {
    result.output = "No cargo to fetch with";
    return result;
  }
  if (!writeManifestFor(packages)) {
    result.output = "Could not write " + _manifestPath;
    return result;
  }
  // Cargo reads the target before it fetches anything; a project that never
  // built has no module tree yet.
  const std::string library = (stagedRoot() / "lib.rs").string();
  if (std::error_code ec; !fs::exists(library, ec))
    PhFile::writeTextIfChanged(library, "");

  PhProcess process;
  process.setProcessGroup(true);
  std::vector<std::string> args = configArguments();
  args.insert(args.end(),
              {update ? "update" : "fetch", "--manifest-path", _manifestPath});
  auto variables = this->environment();
  variables.insert(variables.end(), environment.begin(), environment.end());
  if (!process.start(_cargo, args, variables)) {
    result.output = "Could not run " + _cargo;
    return result;
  }
  std::deque<std::string> tail;
  std::string line;
  const auto keep = [&](std::string text) {
    if (text.empty())
      return;
    tail.push_back(std::move(text));
    if (tail.size() > 30)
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

std::vector<fs::path> PhRustProject::buildInputs() const {
  std::vector<fs::path> inputs{_manifestPath};
  // What the build depends on: a fetch that changed it changed the build.
  std::error_code ec;
  if (fs::exists(fetchedPath(), ec))
    inputs.push_back(fetchedPath());
  for (const fs::path &root :
       {assetRoot(), stagedRoot(), fs::path(buildRoot()) / "api"}) {
    for (const auto &entry : fs::recursive_directory_iterator(root, ec)) {
      std::error_code fileEc;
      if (entry.is_regular_file(fileEc) &&
          (entry.path().extension() == ".rs" ||
           entry.path().filename() == "Cargo.toml"))
        inputs.push_back(entry.path());
    }
  }
  return inputs;
}

PhScriptDiagnostic PhRustProject::diagnosticOf(const PhArchive &message) const {
  PhScriptDiagnostic item;
  item.warning = message.value("level", "") == "warning";
  // The compiler's own rendering, with the source excerpt; written out from the
  // fields only when it gave none.
  item.message = message.value("rendered", "");
  while (!item.message.empty() && item.message.back() == '\n')
    item.message.pop_back();
  if (item.message.empty()) {
    std::string code;
    code = message["code"].value("code", "");
    item.message = std::format("{}{}: {}", message.value("level", "error"),
                               code.empty() ? "" : "[" + code + "]",
                               message.value("message", ""));
  }

  const auto &spans = message["spans"].elements();
  auto primary = std::ranges::find_if(spans, [](const PhArchive &span) {
    return span.value("is_primary", false);
  });
  if (primary == spans.end())
    primary = spans.begin();
  if (primary == spans.end())
    return item;

  // Relative to the workspace root, which is where Cargo.toml sits.
  fs::path file(primary->value("file_name", ""));
  if (file.is_relative())
    file = fs::path(projectRoot()) / file;
  std::error_code ec;
  file = fs::weakly_canonical(file, ec);
  const fs::path staged = fs::weakly_canonical(stagedRoot(), ec);
  const auto [stagedEnd, fileIt] =
      std::mismatch(staged.begin(), staged.end(), file.begin(), file.end());
  if (stagedEnd == staged.end())
    return item; // a copy of a script kept inside its asset, or lib.rs

  item.file = file.string();
  item.line = primary->value("line_start", 0);
  return item;
}

std::string PhRustProject::registriesPath() const {
  return (fs::path(buildRoot()) / "registries.toml").string();
}

std::vector<std::string> PhRustProject::configArguments() const {
  if (std::error_code ec; !fs::exists(registriesPath(), ec))
    return {};
  return {"--config", registriesPath()};
}

bool PhRustProject::writeRegistries(const PhScriptPackageIndexes &indexes) {
  std::error_code ec;
  if (indexes.list.empty()) {
    fs::remove(registriesPath(), ec);
    return true;
  }
  std::string text = "# Generated by Phantom Studio from "
                     "RustPackageSettings.indexes. Do not edit.\n";
  std::string replacing;
  for (const auto &index : indexes.list) {
    // A bare https URL is a sparse index; git ones say so themselves.
    std::string url = index.url;
    if (url.starts_with("https://") || url.starts_with("http://"))
      url = "sparse+" + url;
    // cargo takes a sparse index only with the slash.
    if (url.starts_with("sparse+") && !url.ends_with('/'))
      url += '/';
    text += std::format("[registries.{}]\nindex = {}\n", index.name,
                        tomlString(url));
    // cargo asks a registry that wants a token for no provider by itself;
    // this one reads CARGO_REGISTRIES_<NAME>_TOKEN.
    if (!index.credential.empty())
      text += "credential-provider = [\"cargo:token\"]\n";
    if (index.replacesDefault && replacing.empty())
      replacing = index.name;
  }
  if (!replacing.empty())
    text += std::format("[source.crates-io]\nreplace-with = {}\n",
                        tomlString(replacing));
  fs::create_directories(buildRoot(), ec);
  return PhFile::writeTextIfChanged(registriesPath(), text);
}

std::vector<PhScriptPackage>
PhRustProject::withRegistries(std::vector<PhScriptPackage> packages,
                              const PhScriptPackageIndexes &indexes) {
  for (auto &package : packages)
    if (indexes.find(package.source))
      package.source = std::string(kRegistry) + package.source;
  return packages;
}

std::vector<PhProcess::EnvVar> PhRustProject::environment() const {
  // A cargo taken from a toolchain directory must use that toolchain's rustc.
  //
  // Cargo does not look beside itself for one: it resolves `rustc` through
  // PATH, which on a rustup install is a shim that asks rustup which toolchain
  // is meant. If no default is configured, the shim exits 101 -- so a perfectly
  // good cargo fails with `rustc -vV` and the editor's builds stop, over a
  // global setting that has nothing to do with this project.
  //
  // Naming the sibling removes the question. It also makes the answer *right*
  // rather than merely working: the rustc that built a library should be the
  // one from the toolchain whose cargo drove it.
  std::vector<PhProcess::EnvVar> environment;
  std::error_code siblingEc;
  const fs::path rustc = fs::path(_cargo).parent_path() /
#ifdef _WIN32
                         "rustc.exe";
#else
                         "rustc";
#endif
  if (fs::exists(rustc, siblingEc))
    environment.emplace_back("RUSTC", rustc.string());
  return environment;
}

PhRustProject::BuildResult PhRustProject::build() {
  std::lock_guard lock(gToolMutex);
  BuildResult result;
  if (!canBuild()) {
    result.diagnostic =
        "There is no cargo here to build the scripts with, and the build "
        "that came with the project is of other sources";
    return result;
  }
  if (!writeManifest()) {
    result.diagnostic = "Could not write " + _manifestPath;
    return result;
  }
  if (!writeModuleTree()) {
    result.diagnostic = "Could not write the generated module tree";
    return result;
  }

  // What it is built from, as it is now: what changes while the compiler
  // runs is for the next build.
  const Record from = record();

  PhProcess process;
  std::vector<std::string> args = configArguments();
  args.insert(
      args.end(),
      {
          "build",
          "--manifest-path",
          _manifestPath,
          // Out of the user's folder, beside the rest of the project's
          // machine-managed state.
          "--target-dir",
          (fs::path(buildRoot()) / "target").string(),
          // Structured, so a diagnostic is read rather than scraped: each
          // compiler message arrives with its spans and its rendering. Not
          // json-render-diagnostics, which has cargo render them to stderr and
          // leave them out of the JSON entirely.
          "--message-format=json",
          // Everything a build depends on was fetched by fetch(), after it was
          // agreed to: a build itself never asks the network.
          "--offline",
      });
  const std::vector<PhProcess::EnvVar> variables = environment();
  // Only fetch() writes the lock. A build whose Cargo.toml lists fewer
  // packages than a lock pulled from elsewhere would prune it.
  const std::string lockBefore = readText(lockPath());

  if (!process.start(_cargo, args, variables)) {
    result.diagnostic = "Could not run " + _cargo;
    return result;
  }

  // Two kinds of failure, and only one of them is JSON.
  //
  // A script that does not compile arrives as `compiler-message` records, which
  // is what --message-format asks for. But cargo's *own* failures -- a manifest
  // it cannot parse, a path dependency that is not there, a workspace it
  // believes it is in -- are printed as plain text on stderr, because they
  // happen before there is a compiler to report through.
  //
  // PhProcess merges stderr into the stream, so both arrive here. Keeping only
  // the JSON is how "cargo exited with 101 and said nothing" happened: cargo
  // had said exactly what was wrong, in the lines being skipped.
  std::string diagnostics;
  std::string plain;
  std::string line;
  while (process.readLine(line)) {
    if (line.empty())
      continue;
    bool ok = false;
    const PhArchive message = PhArchive::fromJson(line, &ok);
    if (!ok) {
      // Progress ("Compiling phantom v0.1.0") is not worth repeating; anything
      // that announces itself as a problem is.
      if (line.find("error") != std::string::npos ||
          line.find("warning") != std::string::npos ||
          line.find("help:") != std::string::npos ||
          line.find("note:") != std::string::npos)
        plain += line + "\n";
      continue;
    }
    if (message.value("reason", "") != "compiler-message")
      continue;
    const PhArchive &body = message["message"];
    const auto rendered = body.value("rendered", "");
    if (!rendered.empty())
      diagnostics += rendered;
    // Summaries ("aborting due to 2 previous errors", "3 warnings emitted")
    // point at nothing and repeat what the itemised messages already say.
    if (!body["spans"].empty())
      result.diagnostics.push_back(diagnosticOf(body));
  }

  const int exitCode = process.wait();
  if (!lockBefore.empty() && readText(lockPath()) != lockBefore)
    phWriteFileAtomically(lockPath(), lockBefore);
  result.diagnostic = diagnostics;
  // A failure whose errors all lack a place (a linker that could not find a
  // library) would otherwise report only its warnings.
  if (exitCode != 0 && std::ranges::none_of(result.diagnostics,
                                            [](const PhScriptDiagnostic &item) {
                                              return !item.warning;
                                            }))
    result.diagnostics.clear();

  if (exitCode != 0) {
    // Cargo's own words first when the compiler never got that far.
    if (result.diagnostic.empty())
      result.diagnostic = plain;
    if (result.diagnostic.empty()) {
      // Nothing at all, which should not happen -- so say what was run, and
      // let the author reproduce it by hand rather than guess.
      std::string command = _cargo;
      for (const std::string &argument : args)
        command += " " + argument;
      result.diagnostic = std::format(
          "cargo exited with {} and printed nothing.\n{}", exitCode, command);
    }
    return result;
  }

  std::error_code ec;
  if (!fs::exists(libraryPath(), ec)) {
    result.diagnostic += "The build succeeded but produced no library";
    return result;
  }

  result.success = true;
  // Warnings survive a successful build: they are the author's to see, and the
  // caller reports them without treating the build as failed.
  result.libraryPath = libraryPath();
  keepBuild(from);
  return result;
}
