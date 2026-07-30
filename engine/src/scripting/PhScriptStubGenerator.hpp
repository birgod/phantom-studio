#pragma once

#include "PhApi.hpp"
#include <string>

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
  // -- the binding puts them all on PhEngine itself, and a stub that says
  // otherwise would flag working code as an error.
  static std::string generatePythonModule(const std::string &moduleName);

  // Write the stubs where the tooling expects them, as a stub *package*:
  //
  //   <projectRoot>/.phantom/stubs/PhEngine/__init__.pyi
  //   <projectRoot>/.phantom/stubs/PhEngine/Math.pyi
  //   ...
  //
  // A package rather than a single file because the runtime has submodules
  // (PhEngine.Math.PI), and only a package can describe that shape. It lands
  // under .phantom with the rest of the project's machine-managed state, not
  // in the asset tree.
  static bool writePython(const std::string &projectRoot);

  // The stub package directory writePython() fills.
  static std::string pythonStubPath(const std::string &projectRoot);
};
