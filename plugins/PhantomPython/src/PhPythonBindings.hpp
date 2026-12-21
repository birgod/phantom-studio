#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include <pybind11/pybind11.h>

struct PhScriptCompletionResult;
struct PhScriptContext;
struct PhScriptResult;
class PhVariant;
class PhTypeInfo;
class PhEnumInfo;
class PhObject;

struct PhPythonRuntime;

class PhPythonBindings {
public:
  // Starts the interpreter `runtime` found (PhPythonRuntime::find). False,
  // with the log saying why, when Python would not start.
  static bool initialize(const PhPythonRuntime &runtime);
  static void finalize();
  // Appends directories to sys.path after the interpreter is up. Used for the
  // Python payloads plugins ship in their bundles.
  static void addSitePackages(const std::vector<std::string> &paths);
  static void removeSitePackages(const std::vector<std::string> &paths);
  // Whether a module loaded so far came from under `folder`.
  static bool importedFrom(const std::string &folder);
  static PhScriptResult runString(const std::string &code);
  static PhScriptResult runStringWithContext(const std::string &code,
                                             const PhScriptContext &context);
  static PhScriptCompletionResult complete(const std::string &code,
                                           int64_t cursor);
  static PhScriptCompletionResult
  completeWithContext(const std::string &code, int64_t cursor,
                      const PhScriptContext &context);
  static void executeString(const std::string &code);

  // `receiver` is the object whose script is being handed the value, when one
  // is: it gets the running Python script of an object rather than the bare
  // object (PhScriptHost::instanceFor).
  static pybind11::object toPyObject(const PhVariant &var,
                                     const PhObject *receiver = nullptr);
  static PhVariant toPhVariant(const pybind11::object &obj);
  // Gives a Python object that stands for an engine object a way to tell
  // whether the object is still there (PhScriptHandle): touching one that is
  // gone raises ReferenceError rather than reaching freed memory.
  static void watch(pybind11::object &wrapper, PhObject *object);

  static void bindAllTypes(pybind11::module_ &m);
  static void bindAllModules(pybind11::module_ &m);
  // Takes the classes of these reflected types out of PhantomEngine, before
  // the plugin that registered them is unloaded: a class holds its type's
  // PhTypeInfo, which goes with the plugin. A script still naming one gets an
  // AttributeError rather than freed memory.
  static void forgetTypes(const std::vector<std::string> &typeNames);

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
  // An enum goes where its type does, and nowhere else.
  static void bindEnum(PhEnumInfo *enumInfo, pybind11::module_ &m);
  static pybind11::object bindType(PhTypeInfo *typeInfo, pybind11::module_ &m,
                                   std::unordered_set<PhTypeInfo *> &processed);
};
