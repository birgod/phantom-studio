#pragma once

#include <cstdint>
#include <pybind11/pybind11.h>
#include <string>
#include <unordered_set>
#include <vector>

struct PhScriptCompletionResult;
struct PhScriptContext;
struct PhScriptResult;
class PhVariant;
class PhTypeInfo;
class PhEnumInfo;

class PhPythonBindings {
public:
  static void initialize();
  static void finalize();
  // Appends directories to sys.path after the interpreter is up. Used for the
  // Python payloads plugins ship in their bundles.
  static void addSitePackages(const std::vector<std::string> &paths);
  static PhScriptResult runString(const std::string &code);
  static PhScriptResult runStringWithContext(const std::string &code,
                                             const PhScriptContext &context);
  static PhScriptCompletionResult complete(const std::string &code,
                                           int64_t cursor);
  static PhScriptCompletionResult
  completeWithContext(const std::string &code, int64_t cursor,
                      const PhScriptContext &context);
  static void executeString(const std::string &code);

  static pybind11::object toPyObject(const PhVariant &var);
  static PhVariant toPhVariant(const pybind11::object &obj);

  static void bindAllTypes(pybind11::module_ &m);
  static void bindAllModules(pybind11::module_ &m);

private:
  static void initializeModule();
  // Route print() / stderr into the engine log.
  static void installOutputStreams();

public:
  // Show whatever a script printed without finishing the line. A call
  // returning is the end of what it had to say, so a trailing print(end="")
  // is not left waiting for a newline that may never come.
  static void flushOutput();

private:
  static void bindEnum(PhEnumInfo *enumInfo, pybind11::module_ &m);
  // An enum goes where its type does, and is aliased at the root under the
  // same rule as a type: reachable without naming a module, unless that would
  // shadow one.
  static void placeEnum(PhEnumInfo *enumInfo, pybind11::module_ &target,
                        pybind11::module_ &root);
  static pybind11::object bindType(PhTypeInfo *typeInfo, pybind11::module_ &m,
                                   std::unordered_set<PhTypeInfo *> &processed);
};
