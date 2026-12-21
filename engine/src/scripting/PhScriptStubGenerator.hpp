#pragma once

#include "reflection/PhApi.hpp"

#include <map>
#include <string>

class PhMethodInfo;
class PhTypeInfo;

// Type stubs for the engine API, generated from reflection.
//
// This is how a script author gets completion and type checking: the same file
// serves the editor's own completion, an external VS Code, and a command-line
// pyright. Generating rather than implementing means a plugin that registers
// types gets tooling support for free, and the stubs can never drift from what
// the engine actually exposes.
class PH_API PhScriptStubGenerator {
public:
  // The package's __init__.pyi: every reflected class and enum, plus a
  // re-export line per engine module.
  static std::string generatePython();

  // One module's .pyi: its constants and free functions. Classes are not here
  // -- the binding puts them all on PhantomEngine itself, and a stub that says
  // otherwise would flag working code as an error.
  static std::string generatePythonModule(const std::string &moduleName);

  // Write the stubs where the tooling expects them, as a stub *package*:
  //
  //   <projectRoot>/.phantom/stubs/PhantomEngine/__init__.pyi
  //   <projectRoot>/.phantom/stubs/PhantomEngine/Math.pyi
  //   ...
  //
  // A package rather than a single file because the runtime has submodules
  // (PhantomEngine.Math.PI), and only a package can describe that shape. It
  // lands under .phantom with the rest of the project's machine-managed state,
  // not in the asset tree.
  static bool writePython(const std::string &projectRoot);

  // The stub package directory writePython() fills.
  static std::string pythonStubPath(const std::string &projectRoot);

  // A reflected type as Python annotates it: `double` -> `float`, `Node3d` ->
  // `PhNode3d`, nothing reflected -> `Any`.
  //
  // Public because the new-script template annotates the hooks it writes, and
  // those annotations are checked against these stubs -- a second table of the
  // same mapping is a second thing to keep in step.
  static std::string pythonAnnotation(const PhTypeInfo *type);

  // What a method answers with, annotated. Its own function because `void` has
  // no PhTypeInfo to pass: only the type id says the difference between a
  // method that returns nothing and one returning something unregistered.
  static std::string pythonReturnAnnotation(const PhMethodInfo &method);

  // --- C# -----------------------------------------------------------------
  //
  // Not stubs. Python's binding builds real classes at import time and the
  // .pyi only describes them; C#'s builds nothing, so what is generated here
  // *is* the binding -- code that compiles into the project's script assembly
  // and forwards each member through the bridge by its engine name.
  //
  // That difference is the whole reason this exists: without it a script has
  // `node["position"]` and no completion, because there is no symbol to
  // complete.
  static std::string generateCSharpModule(const std::string &moduleName);

  // One file per engine module under <projectRoot>/.phantom/csharp/api/,
  // namespaced PhantomEngine.<Module>. Beside the build rather than in the
  // asset tree: it is machine-managed, like the Python stubs.
  static bool writeCSharp(const std::string &projectRoot);

  // The directory writeCSharp() fills.
  static std::string csharpApiPath(const std::string &projectRoot);

  // --- Rust ---------------------------------------------------------------
  //
  // A crate, not stubs and not loose files. Rust reaches other code through
  // Cargo, so the only way a script can name an engine type is for the engine
  // API to be a crate its manifest depends on -- which also means rust-analyzer
  // resolves it with no editor-side configuration at all.
  //
  // Like C#'s, what is generated *is* the binding: each type is a newtype over
  // an object handle whose members forward through the host API by their engine
  // names. Unlike C#'s, it also carries the traits a script implements, because
  // Rust has no inheritance and a base's extension points have nowhere else to
  // live.
  static std::string generateRustModule(const std::string &moduleName);

  // <projectRoot>/.phantom/rust/api/ -- Cargo.toml plus one file per engine
  // module, beside the build rather than in the asset tree.
  // `runtimeCratePath` is where the `phantom` crate that ships with the Rust
  // plugin lives. The engine has no way to know that -- it is the plugin's, and
  // the plugin passes it in.
  static bool writeRust(const std::string &projectRoot,
                        const std::string &runtimeCratePath);

  // The directory writeRust() fills.
  static std::string rustApiPath(const std::string &projectRoot);

  // A reflected type as a script spells it -- `double` -> `f64`, `Node3d` ->
  // `Option<phantom_engine::scene3d::PhNode3d>`.
  //
  // Public for the same reason the Python one is: the new-script template
  // writes the signatures of the hooks it starts with, and those have to be the
  // signatures the generated trait declares. A second table of the same mapping
  // is a second thing to keep in step.
  static std::string rustAnnotation(const PhTypeInfo *type);

  // What a method answers with. Its own function because `void` has no
  // PhTypeInfo to pass.
  static std::string rustReturnAnnotation(const PhMethodInfo &method);

  // A body for a hook that answers, before the author has written one. Empty
  // for a hook that returns nothing.
  static std::string rustDefaultFor(const std::string &annotation);

  // --- Go -----------------------------------------------------------------
  //
  // One package, `phantom/engine`, for every module: Go has no import cycles,
  // and the engine's modules name each other's types. A file for each module,
  // by its name.
  static std::map<std::string, std::string> generateGo();

  // A reflected type as Go writes it in a script: `double` -> `float64`,
  // `Node3d` -> `engine.Node3d`, nothing reflected -> `any`.
  static std::string goAnnotation(const PhTypeInfo *type);

  // What a function that answers with one returns until it is written.
  static std::string goZero(const PhTypeInfo *type);
};
