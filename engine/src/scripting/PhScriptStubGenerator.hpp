#pragma once

#include "PhApi.hpp"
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
};
