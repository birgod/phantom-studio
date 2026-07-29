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
  // A .pyi for the whole reflected surface: classes with their properties and
  // methods, enums, and module-level constants and functions.
  static std::string generatePython();

  // Write the stubs where the tooling expects them. Creates directories as
  // needed; false only on a write failure.
  //
  // `projectRoot` is the project directory; the file lands in
  // <projectRoot>/.phantom/stubs/PhEngine.pyi -- alongside the rest of the
  // project's machine-managed state, not in the asset tree.
  static bool writePython(const std::string &projectRoot);

  // Where writePython() puts it.
  static std::string pythonStubPath(const std::string &projectRoot);
};
