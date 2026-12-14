#include "PhPythonBindings.hpp"

#include "reflection/PhModuleInfo.hpp"
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <core/PhObjectAffinity.hpp>
#include <reflection/PhContainerInfo.hpp>
#include <reflection/PhEnumInfo.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhSignalInfo.hpp>
#include <reflection/PhType.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhTypeTraits.hpp>
#include <reflection/PhVariant.hpp>
#include <scripting/PhScriptClass.hpp>
#include <scripting/PhScriptHandle.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptOutput.hpp>
#include <scripting/PhScriptTypes.hpp>
#include "PhPythonRuntime.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <unordered_set>
#include <utility>

#include <Python.h>
#if !defined(_WIN32)
#include <dlfcn.h>
#endif
#include <pybind11/embed.h>
#include <pybind11/functional.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

namespace py = pybind11;
using namespace py::literals;

namespace {

// A reflected name against the name a script actually wrote.
//
// The engine's own spelling always matches, so a tool or a saved expression
// holding one keeps working; so does the Python spelling, which is what the
// stub told the author to write. Compared rather than converted back, because
// snakeCase is one-way -- `to_rgba8` cannot be turned into `toRGBA8`.
bool matchesMemberName(const std::string &engineName,
                       const std::string &written) {
  return engineName == written ||
         PhScriptNaming::snakeCase(engineName) == written;
}

PyThreadState *g_mainThreadState = nullptr;

// The Python submodule for each reflected module, built before any type is
// bound. This is how bindType finds where a type belongs.
//
// Dropped in finalize(), before Py_Finalize(): these hold references, and a
// static holding one past the interpreter's end decrefs a dead object as the
// process unwinds.
std::map<std::string, py::module_> g_moduleObjects;

// Where a type belongs. The root is only for the handful that declare no
// module -- containers and the like, which nobody imports by name.
// The Python spelling of a reflected type or enum: the vendor prefix, put back.
//
// Reflection drops it (Vector3f, not PhVector3f) because a module is what says
// where a type comes from. A script does not read it that way: `from
// PhantomEngine import *` and a bare Object, Image or Timer sits beside the
// builtins and beside whatever the script itself defines. The engine's own name
// is on the class as `_cpp_type`, so nothing that looks a type up by name has
// to know about this.
std::string pythonName(const std::string &reflectedName) {
  return "Ph" + reflectedName;
}

py::module_ moduleFor(PhTypeInfo *type, const py::module_ &root) {
  PhModuleInfo *module = type ? type->getModule() : nullptr;
  if (!module)
    return root;
  auto it = g_moduleObjects.find(module->getName());
  return it == g_moduleObjects.end() ? root : it->second;
}

// Everything a script prints, once the streams below are installed.
PhScriptOutput g_output("python");
std::map<std::string, py::object> g_pythonScopes;

PhTypeInfo *pythonObjectType(py::object object);
void *cppObjectPointer(py::object object, PhTypeInfo *targetType = nullptr);

// The handle a wrapper of an engine object carries (see
// PhPythonBindings::watch); null for a value the wrapper owns.
std::shared_ptr<PhScriptHandle> scriptHandleOf(const py::object &object) {
  if (!py::hasattr(object, "_cpp_handle"))
    return nullptr;
  auto capsule = object.attr("_cpp_handle").cast<py::capsule>();
  auto *held =
      static_cast<std::shared_ptr<PhScriptHandle> *>(capsule.get_pointer());
  return held ? *held : nullptr;
}

void attachScriptHandle(py::object &wrapper,
                        std::shared_ptr<PhScriptHandle> handle) {
  if (!handle)
    return;
  wrapper.attr("_cpp_handle") =
      py::capsule(new std::shared_ptr<PhScriptHandle>(std::move(handle)),
                  "cpp_handle", [](void *p) {
                    delete static_cast<std::shared_ptr<PhScriptHandle> *>(p);
                  });
}

// What scripts connected to the engine's signals (`scenes.opened.connect(f)`).
// Cut before the interpreter goes: a signal told after Py_Finalize would call
// into a dead interpreter. A connection to an object that is gone is dropped
// without disconnecting -- there is nothing left to disconnect from.
struct PhScriptConnection {
  const PhSignalInfo *signal = nullptr;
  void *object = nullptr;
  uint64_t id = 0;
  // Null for what has no handle (a subsystem): it outlives the interpreter.
  std::shared_ptr<PhScriptHandle> handle;
};
std::mutex g_connectionsMutex;
std::vector<PhScriptConnection> g_connections;
// Cleared before the connections are cut: a signal under way on another
// thread then calls no further into Python.
std::atomic<bool> g_signalsOpen{false};

// Whether a wrapper still stands for something: false once the engine object
// it stands for is gone, which is what `if node:` asks.
bool wrapperIsAlive(const py::object &object) {
  try {
    const auto handle = scriptHandleOf(object);
    return !handle || handle->isAlive();
  } catch (const std::exception &) {
    return false;
  }
}

struct PythonStreamCapture {
  py::object sys = py::none();
  py::object oldStdout = py::none();
  py::object oldStderr = py::none();
  py::object stdoutBuffer = py::none();
  py::object stderrBuffer = py::none();
  bool active = false;

  void begin() {
    sys = py::module_::import("sys");
    py::object io = py::module_::import("io");

    oldStdout = sys.attr("stdout");
    oldStderr = sys.attr("stderr");
    stdoutBuffer = io.attr("StringIO")();
    stderrBuffer = io.attr("StringIO")();

    sys.attr("stdout") = stdoutBuffer;
    sys.attr("stderr") = stderrBuffer;
    active = true;
  }

  std::string output() const {
    if (stdoutBuffer.is_none())
      return {};
    return stdoutBuffer.attr("getvalue")().cast<std::string>();
  }

  std::string error() const {
    if (stderrBuffer.is_none())
      return {};
    return stderrBuffer.attr("getvalue")().cast<std::string>();
  }

  void end() {
    if (!active || sys.is_none())
      return;

    if (!oldStdout.is_none())
      sys.attr("stdout") = oldStdout;
    if (!oldStderr.is_none())
      sys.attr("stderr") = oldStderr;
    active = false;
  }
};

py::object compilePythonStringWithExpressionResult(const std::string &code) {
  py::object builtins = py::module_::import("builtins");
  py::module_ ast = py::module_::import("ast");
  py::object module = ast.attr("parse")(code, "<phantom-python>", "exec");
  py::list body = module.attr("body");

  if (!body.empty()) {
    py::object last = body[body.size() - 1];
    if (py::isinstance(last, ast.attr("Expr"))) {
      py::list targets;
      targets.append(
          ast.attr("Name")("id"_a = "__phantom_last_expression_result",
                           "ctx"_a = ast.attr("Store")()));
      py::object assignment = ast.attr("Assign")(
          "targets"_a = targets, "value"_a = last.attr("value"));
      ast.attr("copy_location")(assignment, last);
      body[body.size() - 1] = assignment;
      ast.attr("fix_missing_locations")(module);
    }
  }

  return builtins.attr("compile")(module, "<phantom-python>", "exec");
}

std::string pythonScopeName(const PhScriptContext *context) {
  if (!context || !context->hasValue(PhScriptContext::ScopeName))
    return {};
  return context->value(PhScriptContext::ScopeName).toString();
}

void ensureDefaultGlobals(py::dict globals) {
  py::str engineName("PhantomEngine");
  py::module_ engine = py::module_::import("PhantomEngine");
  PhPythonBindings::bindAllTypes(engine);
  if (!globals.contains(engineName))
    globals[engineName] = engine;
}

py::dict globalsForScope(const std::string &scopeName) {
  if (scopeName.empty()) {
    py::dict globals = py::module_::import("__main__").attr("__dict__");
    ensureDefaultGlobals(globals);
    return globals;
  }

  auto it = g_pythonScopes.find(scopeName);
  if (it == g_pythonScopes.end() || it->second.is_none()) {
    py::dict globals;
    globals["__name__"] = "__phantom_scope_" + scopeName;
    globals["__builtins__"] = py::module_::import("builtins");
    ensureDefaultGlobals(globals);
    it = g_pythonScopes.emplace(scopeName, globals).first;
  }

  py::dict globals = it->second.cast<py::dict>();
  ensureDefaultGlobals(globals);
  return globals;
}

PhScriptResult runPythonString(const std::string &code,
                               const PhScriptContext *context) {
  if (!Py_IsInitialized()) {
    return PhScriptResult::fail("Python interpreter not initialized");
  }

  py::gil_scoped_acquire gil;
  PythonStreamCapture capture;

  try {
    capture.begin();
    const std::string scopeName = pythonScopeName(context);
    py::dict globals = globalsForScope(scopeName);
    py::dict contextDict;
    py::object sentinel = py::module_::import("builtins").attr("object")();
    std::vector<std::pair<std::string, py::object>> previousGlobals;
    std::vector<std::string> missingGlobals;
    std::unordered_set<std::string> scopedGlobalNames;

    auto setScopedGlobal = [&](const std::string &name, py::object value) {
      py::str key(name);
      if (!scopedGlobalNames.contains(name)) {
        scopedGlobalNames.insert(name);
        if (globals.contains(key)) {
          previousGlobals.emplace_back(name, globals[key]);
        } else {
          missingGlobals.push_back(name);
        }
      }
      globals[key] = value;
    };

    auto restoreGlobals = [&]() {
      for (const auto &name : missingGlobals) {
        globals.attr("pop")(py::str(name), py::none());
      }
      for (const auto &[name, value] : previousGlobals) {
        globals[py::str(name)] = value;
      }
    };

    setScopedGlobal("result", sentinel);
    setScopedGlobal("__phantom_last_expression_result", sentinel);
    if (context) {
      for (const auto &entry : context->values) {
        if (entry.name == PhScriptContext::ScopeName)
          continue;
        py::object value = PhPythonBindings::toPyObject(entry.value);
        contextDict[py::str(entry.name)] = value;
        if (entry.name != "context" && entry.name != "result")
          setScopedGlobal(entry.name, value);
      }
      setScopedGlobal("context", contextDict);
    }
    PhVariant returnValue;
    try {
      py::object compiled = compilePythonStringWithExpressionResult(code);
      py::module_::import("builtins").attr("exec")(compiled, globals);
      py::object pyResult = globals[py::str("result")];
      if (!pyResult.is(sentinel)) {
        returnValue = PhPythonBindings::toPhVariant(pyResult);
      } else {
        py::object expressionResult =
            globals[py::str("__phantom_last_expression_result")];
        if (!expressionResult.is(sentinel) && !expressionResult.is_none())
          returnValue = PhPythonBindings::toPhVariant(expressionResult);
      }
      restoreGlobals();
    } catch (...) {
      try {
        restoreGlobals();
      } catch (...) {
      }
      throw;
    }
    PhScriptResult result = PhScriptResult::ok();
    result.value = std::move(returnValue);
    result.output = capture.output();
    result.error = capture.error();
    capture.end();
    return result;
  } catch (const py::error_already_set &e) {
    PhScriptResult result = PhScriptResult::fail(
        std::string("Python execution failed: ") + e.what());
    try {
      result.output = capture.output();
      result.error = capture.error();
      capture.end();
    } catch (...) {
    }
    return result;
  } catch (const std::exception &e) {
    PhScriptResult result = PhScriptResult::fail(
        std::string("Python execution failed: ") + e.what());
    try {
      result.output = capture.output();
      result.error = capture.error();
      capture.end();
    } catch (...) {
    }
    return result;
  }
}

// `owner` / `ownerType` name the object the call is on, so it runs on the
// thread that object belongs to. Without the GIL while it waits: that thread
// may run a Python hook of its own on the way.
py::object callReflectedMethod(const PhMethodInfo *methodInfo, void *object,
                               const std::vector<PhVariant> &args,
                               void *owner = nullptr,
                               const PhTypeInfo *ownerType = nullptr,
                               const PhScriptHandle *handle = nullptr) {
  PhInvokeResult result;
  {
    py::gil_scoped_release release;
    const auto work = [&] {
      // Asked again where the object lives: it may have gone on its own
      // thread since this one looked.
      if (handle)
        handle->resolve();
      result = methodInfo->tryCall(object, args);
    };
    if (handle)
      phRunWhereOwned(handle->reference(), work);
    else
      phRunWhereOwned(owner, ownerType, work);
  }
  if (!result.success) {
    throw std::runtime_error(result.diagnostic);
  }
  return PhPythonBindings::toPyObject(result.value);
}

PhVariant toPhVariantForExpectedType(py::object object,
                                     const std::type_info *expectedType) {
  if (expectedType && py::isinstance<py::str>(object)) {
    if (auto *enumInfo = PhTypeRegistry::getEnumInfo(expectedType)) {
      return enumInfo->toVariant(
          enumInfo->fromString(object.cast<std::string>()));
    }
  }

  if (expectedType && py::hasattr(object, "_cpp_ptr")) {
    if (auto *targetType = PhTypeRegistry::getType(expectedType)) {
      if (auto *sourceType = pythonObjectType(object)) {
        if (sourceType == targetType)
          return PhPythonBindings::toPhVariant(object);

        if (sourceType->isDerivedFrom(targetType)) {
          if (void *ptr = cppObjectPointer(object, targetType))
            return PhVariant::fromRawPtr(ptr, &targetType->getTypeInfo());
        }
      }
    }
  }

  if (expectedType && *expectedType == typeid(PhScriptContext) &&
      py::isinstance<py::dict>(object)) {
    auto context = std::make_shared<PhScriptContext>();
    py::dict dict = object.cast<py::dict>();
    for (const auto &[key, value] : dict) {
      context->setValue(
          py::str(key).cast<std::string>(),
          PhPythonBindings::toPhVariant(value.cast<py::object>()));
    }
    return PhVariant(std::move(context));
  }

  if (expectedType && *expectedType == typeid(std::vector<PhVariant>) &&
      (py::isinstance<py::list>(object) || py::isinstance<py::tuple>(object))) {
    py::sequence sequence = object.cast<py::sequence>();
    std::vector<PhVariant> values;
    values.reserve(sequence.size());
    for (const auto &item : sequence) {
      values.push_back(PhPythonBindings::toPhVariant(item.cast<py::object>()));
    }
    return PhVariant(
        std::make_shared<std::vector<PhVariant>>(std::move(values)));
  }

  if (expectedType &&
      *expectedType == typeid(std::map<std::string, PhVariant>) &&
      py::isinstance<py::dict>(object)) {
    py::dict dict = object.cast<py::dict>();
    std::map<std::string, PhVariant> values;
    for (const auto &[key, value] : dict) {
      values[py::str(key).cast<std::string>()] =
          PhPythonBindings::toPhVariant(value.cast<py::object>());
    }
    return PhVariant(
        std::make_shared<std::map<std::string, PhVariant>>(std::move(values)));
  }

  return PhPythonBindings::toPhVariant(object);
}

PhVariant toPhVariantForParameter(const PhParameterInfo *parameterInfo,
                                  py::object value,
                                  const std::type_info *expectedType);

// A class stands for the name it carries:
//
//     engine.getSubsystem(PhSceneServer)
//     engine.getSubsystem("SceneServer")
//
// say the same thing, and the first says it in the form a checker can follow.
// Only where the method declared that its first parameter names a type, so an
// ordinary string parameter is never quietly handed a class.
py::object asTypeName(const PhMethodInfo *methodInfo, size_t index,
                      py::object value) {
  if (index != 0 || !methodInfo ||
      !methodInfo->hasMetadata(PhMeta::ReturnsTypeNamedBy) ||
      !PyType_Check(value.ptr()) || !py::hasattr(value, "_cpp_type"))
    return value;
  return value.attr("_cpp_type");
}

std::vector<PhVariant> buildKeywordArguments(
    const std::vector<PhParameterInfo> &parameters, py::args args,
    py::kwargs kwargs, const std::string &callableName,
    const std::vector<const std::type_info *> *types = nullptr,
    const PhMethodInfo *methodInfo = nullptr) {
  std::vector<PhVariant> result;
  result.reserve(parameters.size());

  if (args.size() > parameters.size()) {
    throw std::runtime_error(
        std::format("{} expects at most {} arguments, got {}", callableName,
                    parameters.size(), args.size()));
  }

  std::unordered_set<std::string> consumedKeywords;
  for (size_t i = 0; i < parameters.size(); ++i) {
    // The Python spelling, because that is what the stub told the author to
    // write and what every other member of this API answers to.
    const std::string parameterName =
        PhScriptNaming::snakeCase(parameters[i].getName());
    const bool hasKeyword =
        !parameterName.empty() && kwargs.contains(py::str(parameterName));

    if (i < args.size()) {
      if (hasKeyword) {
        throw std::runtime_error(
            std::format("{} got multiple values for argument '{}'",
                        callableName, parameterName));
      }
      const std::type_info *expectedType =
          types && i < types->size() ? (*types)[i] : nullptr;
      result.push_back(toPhVariantForParameter(
          &parameters[i], asTypeName(methodInfo, i, args[i].cast<py::object>()),
          expectedType));
      continue;
    }

    if (hasKeyword) {
      const std::type_info *expectedType =
          types && i < types->size() ? (*types)[i] : nullptr;
      result.push_back(toPhVariantForParameter(
          &parameters[i],
          asTypeName(methodInfo, i,
                     kwargs[py::str(parameterName)].cast<py::object>()),
          expectedType));
      consumedKeywords.insert(parameterName);
      continue;
    }

    if (parameters[i].hasDefaultValue()) {
      result.push_back(parameters[i].getDefaultValue());
      continue;
    }

    break;
  }

  for (const auto &item : kwargs) {
    std::string key = py::str(item.first);
    bool known = false;
    for (const auto &parameter : parameters) {
      if (matchesMemberName(parameter.getName(), key)) {
        known = true;
        break;
      }
    }
    if (!known) {
      throw std::runtime_error(std::format(
          "{} got an unexpected keyword argument '{}'", callableName, key));
    }
    if (!consumedKeywords.contains(key)) {
      throw std::runtime_error(std::format(
          "{} could not bind keyword argument '{}'", callableName, key));
    }
  }

  return result;
}

std::vector<PhVariant> buildMethodArguments(const PhMethodInfo *methodInfo,
                                            py::args args, py::kwargs kwargs) {
  if (!kwargs || kwargs.empty()) {
    std::vector<PhVariant> result;
    result.reserve(args.size());
    const auto &types = methodInfo->getParameterTypes();
    const auto &parameters = methodInfo->getParameters();
    size_t index = 0;
    for (const auto &arg : args) {
      const std::type_info *expectedType =
          index < types.size() ? types[index] : nullptr;
      const PhParameterInfo *parameterInfo =
          index < parameters.size() ? &parameters[index] : nullptr;
      result.push_back(toPhVariantForParameter(
          parameterInfo, asTypeName(methodInfo, index, arg.cast<py::object>()),
          expectedType));
      ++index;
    }
    return result;
  }

  return buildKeywordArguments(methodInfo->getParameters(), args, kwargs,
                               "Method '" + methodInfo->getName() + "'",
                               &methodInfo->getParameterTypes(), methodInfo);
}

std::vector<PhVariant>
buildPositionalArguments(const std::vector<PhParameterInfo> &parameters,
                         const std::vector<const std::type_info *> &types,
                         py::args args) {
  std::vector<PhVariant> result;
  result.reserve(args.size());
  size_t index = 0;
  for (const auto &arg : args) {
    const std::type_info *expectedType =
        index < types.size() ? types[index] : nullptr;
    const PhParameterInfo *parameterInfo =
        index < parameters.size() ? &parameters[index] : nullptr;
    result.push_back(toPhVariantForParameter(
        parameterInfo, arg.cast<py::object>(), expectedType));
    ++index;
  }
  return result;
}

bool argumentsMatchTypes(const std::vector<PhVariant> &args,
                         const std::vector<const std::type_info *> &types) {
  for (size_t i = 0; i < args.size() && i < types.size(); ++i) {
    if (types[i] && !args[i].canConvertTo(*types[i]))
      return false;
  }
  return true;
}

bool callableAcceptsArguments(const std::vector<PhParameterInfo> &parameters,
                              py::args args, py::kwargs kwargs) {
  if (args.size() > parameters.size())
    return false;

  for (size_t i = 0; i < parameters.size(); ++i) {
    const std::string &name = parameters[i].getName();
    const bool hasKeyword = !name.empty() && kwargs.contains(py::str(name));
    if (i < args.size()) {
      if (hasKeyword)
        return false;
      continue;
    }
    if (hasKeyword || parameters[i].hasDefaultValue())
      continue;
    return false;
  }

  for (const auto &item : kwargs) {
    const std::string key = py::str(item.first);
    const bool known = std::any_of(parameters.begin(), parameters.end(),
                                   [&key](const PhParameterInfo &parameter) {
                                     return parameter.getName() == key;
                                   });
    if (!known)
      return false;
  }

  return true;
}

std::vector<PhVariant> buildConstructorArguments(PhTypeInfo *typeInfo,
                                                 py::args args,
                                                 py::kwargs kwargs) {
  if (!kwargs || kwargs.empty()) {
    std::string firstError;
    bool arityMatched = false;
    for (size_t i = 0; i < typeInfo->getConstructorCount(); ++i) {
      const PhConstructorInfo *constructorInfo = typeInfo->getConstructorAt(i);
      if (!constructorInfo)
        continue;

      const size_t parameterCount = constructorInfo->getParameterCount();
      const auto &defaults = constructorInfo->getDefaultArguments();
      const size_t requiredParams = defaults.size() <= parameterCount
                                        ? parameterCount - defaults.size()
                                        : parameterCount;
      if (args.size() < requiredParams || args.size() > parameterCount)
        continue;

      arityMatched = true;
      try {
        std::vector<PhVariant> converted = buildPositionalArguments(
            constructorInfo->getParameters(),
            constructorInfo->getParameterTypes(), args);
        if (argumentsMatchTypes(converted,
                                constructorInfo->getParameterTypes()))
          return converted;
      } catch (const std::exception &e) {
        if (firstError.empty())
          firstError = e.what();
      }
    }

    if (arityMatched && !firstError.empty())
      throw std::runtime_error(firstError);

    std::vector<PhVariant> raw;
    raw.reserve(args.size());
    for (const auto &arg : args)
      raw.push_back(PhPythonBindings::toPhVariant(arg.cast<py::object>()));
    return raw;
  }

  std::string firstError;
  for (size_t i = 0; i < typeInfo->getConstructorCount(); ++i) {
    const PhConstructorInfo *constructorInfo = typeInfo->getConstructorAt(i);
    if (!constructorInfo)
      continue;

    try {
      if (!callableAcceptsArguments(constructorInfo->getParameters(), args,
                                    kwargs))
        continue;
      std::vector<PhVariant> converted =
          buildKeywordArguments(constructorInfo->getParameters(), args, kwargs,
                                "Constructor '" + typeInfo->getName() + "'",
                                &constructorInfo->getParameterTypes());
      if (argumentsMatchTypes(converted, constructorInfo->getParameterTypes()))
        return converted;
    } catch (const std::exception &e) {
      if (firstError.empty())
        firstError = e.what();
    }
  }

  throw std::runtime_error(firstError.empty()
                               ? "Type '" + typeInfo->getName() +
                                     "' has no constructor matching keywords"
                               : firstError);
}

// The Python class that stands in for a reflected type. Script classes have no
// class in PhantomEngine -- theirs lives in the script's own module -- so the
// wrapper is the nearest bound ancestor. The reported `_cpp_type` still names
// the real type, which is what typeName / isA / property lookup go by.
py::object boundClassFor(py::module_ &module, PhTypeInfo *typeInfo) {
  for (PhTypeInfo *type = typeInfo; type != nullptr;) {
    py::module_ home = moduleFor(type, module);
    const std::string spelled = pythonName(type->getName());
    if (py::hasattr(home, spelled.c_str()))
      return home.attr(spelled.c_str());
    const PhBaseClassInfo *base =
        type->getBaseClassCount() > 0 ? type->getBaseClassAt(0) : nullptr;
    type = base ? base->getType() : nullptr;
  }
  // PhObject lives in Core like everything else, so it is reached the same way
  // rather than off the root.
  return moduleFor(PhTypeRegistry::getTypeByName("Object"), module)
      .attr("PhObject");
}

py::object wrapReflectedObject(PhTypeInfo *typeInfo,
                               const std::shared_ptr<void> &object) {
  if (!typeInfo || !object)
    return py::none();

  py::module_ module = py::module_::import("PhantomEngine");
  py::object pyClass = boundClassFor(module, typeInfo);
  py::object instance = py::reinterpret_steal<py::object>(
      PyType_GenericNew(reinterpret_cast<PyTypeObject *>(pyClass.ptr()),
                        py::tuple().ptr(), py::dict().ptr()));

  instance.attr("_cpp_ptr") = py::capsule(object.get(), "cpp_ptr");
  instance.attr("_cpp_type") = py::str(typeInfo->getName());
  auto *holder = new std::shared_ptr<void>(object);
  instance.attr("_cpp_holder") = py::capsule(holder, "cpp_holder", [](void *p) {
    delete static_cast<std::shared_ptr<void> *>(p);
  });
  return instance;
}

py::object wrapBorrowedReflectedObject(PhTypeInfo *typeInfo, void *object) {
  if (!typeInfo || !object)
    return py::none();
  // Made before the type is narrowed below: the handle finds the PhObject from
  // the pointer as the type it was handed over as.
  auto handle = std::make_shared<PhScriptHandle>(object, typeInfo);

  if (auto *objectType = PhTypeRegistry::getTypeByName("Object")) {
    if (typeInfo == objectType || typeInfo->isDerivedFrom(objectType)) {
      void *objectPtr = typeInfo == objectType
                            ? object
                            : typeInfo->castTo(object, objectType);
      if (objectPtr) {
        auto *phantomObject = static_cast<PhObject *>(objectPtr);
        if (auto *dynamicType =
                PhTypeRegistry::getTypeByName(phantomObject->getTypeName())) {
          if (dynamicType->isDerivedFrom(typeInfo))
            typeInfo = dynamicType;
        }
      }
    }
  }

  py::module_ module = py::module_::import("PhantomEngine");
  py::object pyClass = boundClassFor(module, typeInfo);
  py::object instance = py::reinterpret_steal<py::object>(
      PyType_GenericNew(reinterpret_cast<PyTypeObject *>(pyClass.ptr()),
                        py::tuple().ptr(), py::dict().ptr()));

  instance.attr("_cpp_ptr") = py::capsule(object, "cpp_ptr");
  instance.attr("_cpp_type") = py::str(typeInfo->getName());
  instance.attr("_cpp_borrowed") = py::bool_(true);
  if (handle->isObject())
    attachScriptHandle(instance, std::move(handle));
  return instance;
}

PhTypeInfo *pythonObjectType(py::object object) {
  try {
    if (py::hasattr(object, "_cpp_type")) {
      std::string typeName = object.attr("_cpp_type").cast<std::string>();
      if (auto *typeInfo = PhTypeRegistry::getTypeByName(typeName))
        return typeInfo;
    }

    std::string typeName =
        object.attr("__class__").attr("__name__").cast<std::string>();
    return PhTypeRegistry::getTypeByName(typeName);
  } catch (const std::exception &) {
    return nullptr;
  }
}

void *cppObjectPointer(py::object object, PhTypeInfo *targetType) {
  if (!py::hasattr(object, "_cpp_ptr")) {
    return nullptr;
  }

  // A borrowed engine object is asked whether it is still there; gone, this
  // raises (ReferenceError on the Python side) instead of handing back the
  // pointer it had.
  void *ptr = nullptr;
  if (const auto handle = scriptHandleOf(object))
    ptr = handle->resolve();
  else
    ptr = object.attr("_cpp_ptr").cast<py::capsule>();
  if (!ptr || !targetType)
    return ptr;

  PhTypeInfo *sourceType = pythonObjectType(object);
  if (!sourceType || sourceType == targetType)
    return ptr;

  if (sourceType->isDerivedFrom(targetType)) {
    if (void *basePtr = sourceType->castTo(ptr, targetType))
      return basePtr;
  }
  return ptr;
}

std::string reflectedTypeName(const std::type_info *type) {
  if (!type)
    return "<unknown>";

  // Enums are ordinary registry entries whose name is the enum name, so one
  // lookup covers every declared type.
  if (auto *typeInfo = PhTypeRegistry::getType(type))
    return typeInfo->getName();
  // Through the engine, never type->name() here: on MSVC that leaves the
  // engine's type_info pointing into this module once it is unloaded.
  return PhTypeTraits::nameOf(*type);
}

std::string lowerText(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return text;
}

std::string pythonTypeName(const std::type_info *type) {
  if (!type || *type == typeid(void))
    return "None";
  if (*type == typeid(bool))
    return "bool";
  if (*type == typeid(float) || *type == typeid(double))
    return "float";
  if (*type == typeid(std::string))
    return "str";
  if (*type == typeid(int8_t) || *type == typeid(int16_t) ||
      *type == typeid(int32_t) || *type == typeid(int64_t) ||
      *type == typeid(uint8_t) || *type == typeid(uint16_t) ||
      *type == typeid(uint32_t) || *type == typeid(uint64_t) ||
      *type == typeid(size_t))
    return "int";
  std::string reflectedName = reflectedTypeName(type);
  if (lowerText(reflectedName).find("string") != std::string::npos)
    return "str";
  return reflectedName;
}

std::string containerKindName(PhContainerType type) {
  switch (type) {
  case PhContainerType::Sequential:
    return "sequential";
  case PhContainerType::Associative:
    return "associative";
  case PhContainerType::Set:
    return "set";
  }
  return "unknown";
}

std::string optionalAttributeText(const py::object &object,
                                  const char *attributeName) {
  try {
    if (!py::hasattr(object, attributeName))
      return {};
    py::object value = object.attr(attributeName);
    if (value.is_none())
      return {};
    return py::str(value).cast<std::string>();
  } catch (const std::exception &) {
    return {};
  }
}

std::string reflectedObjectRepr(PhTypeInfo *typeInfo,
                                const py::object &object) {
  std::string typeName = typeInfo ? typeInfo->getName() : "<unknown>";
  try {
    if (py::hasattr(object, "_cpp_type"))
      typeName = object.attr("_cpp_type").cast<std::string>();
  } catch (const std::exception &) {
  }

  std::string text = "<PhantomEngine." + typeName;
  const std::string name = optionalAttributeText(object, "name");
  if (!name.empty())
    text += " name='" + name + "'";
  const std::string id = optionalAttributeText(object, "id");
  if (!id.empty())
    text += " id='" + id + "'";
  try {
    if (!wrapperIsAlive(object))
      return "<PhantomEngine." + typeName + " destroyed>";
    if (py::hasattr(object, "_cpp_borrowed"))
      text += " borrowed";
  } catch (const std::exception &) {
  }
  text += ">";
  return text;
}

std::string parameterName(const PhParameterInfo &parameter, size_t index) {
  // The Python spelling, because this is what a signature offers an author to
  // type -- as a keyword argument, it is the name that has to work.
  if (!parameter.getName().empty())
    return PhScriptNaming::snakeCase(parameter.getName());
  return "arg" + std::to_string(index);
}

std::string parameterDoc(const PhParameterInfo &parameter, size_t index) {
  std::string text = parameterName(parameter, index) + ": " +
                     pythonTypeName(parameter.getTypeId());
  if (parameter.hasDefaultValue())
    text += " = ...";
  return text;
}

std::string signatureText(const std::string &name,
                          const std::vector<PhParameterInfo> &parameters,
                          const std::type_info *returnType, bool includeSelf) {
  std::string text = name + "(";
  bool first = true;
  if (includeSelf) {
    text += "self";
    first = false;
  }
  for (size_t i = 0; i < parameters.size(); ++i) {
    if (!first)
      text += ", ";
    text += parameterDoc(parameters[i], i);
    first = false;
  }
  text += ") -> " + pythonTypeName(returnType);
  return text;
}

std::string textSignature(const std::vector<PhParameterInfo> &parameters,
                          bool includeSelf) {
  std::string text = "(";
  bool first = true;
  if (includeSelf) {
    text += "self";
    first = false;
  }
  for (size_t i = 0; i < parameters.size(); ++i) {
    if (!first)
      text += ", ";
    text += parameterName(parameters[i], i);
    first = false;
  }
  text += ")";
  return text;
}

std::string constructorSignature(const PhTypeInfo *typeInfo,
                                 const PhConstructorInfo *constructorInfo) {
  if (!typeInfo || !constructorInfo)
    return {};
  return signatureText(typeInfo->getName(), constructorInfo->getParameters(),
                       &typeid(void), false);
}

std::string methodDoc(const PhMethodInfo *methodInfo, bool includeSelf) {
  if (!methodInfo)
    return {};
  return signatureText(PhScriptNaming::snakeCase(methodInfo->getName()),
                       methodInfo->getParameters(),
                       methodInfo->getReturnTypeId(), includeSelf) +
         "\n\nReflected " +
         std::string(methodInfo->isStatic() ? "static" : "instance") +
         " method.";
}

std::string propertyDoc(const PhPropertyInfo *propertyInfo) {
  if (!propertyInfo)
    return {};
  std::string text =
      propertyInfo->getName() + ": " +
      (propertyInfo->getType() ? propertyInfo->getType()->getName()
                               : std::string("<unknown>"));
  text += "\n\nReflected ";
  text += propertyInfo->isReadOnly() ? "read-only" : "read/write";
  text += " property.";
  return text;
}

std::string typeDoc(const PhTypeInfo *typeInfo) {
  if (!typeInfo)
    return {};

  std::string text = typeInfo->getName() + "\n\nReflected Phantom type.";

  if (typeInfo->getConstructorCount() > 0) {
    text += "\n\nConstructors:";
    for (size_t i = 0; i < typeInfo->getConstructorCount(); ++i) {
      text += "\n  " +
              constructorSignature(typeInfo, typeInfo->getConstructorAt(i));
    }
  }

  if (typeInfo->getPropertyCount() > 0) {
    text += "\n\nProperties:";
    for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
      const PhPropertyInfo *propertyInfo = typeInfo->getPropertyAt(i);
      if (propertyInfo) {
        text += "\n  " + PhScriptNaming::snakeCase(propertyInfo->getName()) +
                ": " +
                (propertyInfo->getType() ? propertyInfo->getType()->getName()
                                         : std::string("<unknown>"));
      }
    }
  }

  if (typeInfo->getMethodCount() > 0) {
    text += "\n\nMethods:";
    for (size_t i = 0; i < typeInfo->getMethodCount(); ++i) {
      const PhMethodInfo *methodInfo = typeInfo->getMethodAt(i);
      if (methodInfo) {
        text += "\n  " +
                signatureText(PhScriptNaming::snakeCase(methodInfo->getName()),
                              methodInfo->getParameters(),
                              methodInfo->getReturnTypeId(), false);
      }
    }
  }

  return text;
}

py::dict describeEnumInfo(const PhEnumInfo *enumInfo);
const PhEnumInfo *enumInfoForParameter(const PhParameterInfo *parameterInfo);

py::dict describeParameter(const PhParameterInfo &parameter) {
  py::dict result;
  // The Python spelling: a script reads these to build a call.
  result["name"] = PhScriptNaming::snakeCase(parameter.getName());
  result["type"] = reflectedTypeName(parameter.getTypeId());
  result["pythonType"] = pythonTypeName(parameter.getTypeId());
  result["hasDefault"] = parameter.hasDefaultValue();
  result["default"] =
      parameter.hasDefaultValue()
          ? PhPythonBindings::toPyObject(parameter.getDefaultValue())
          : py::none();
  if (const PhEnumInfo *enumInfo = enumInfoForParameter(&parameter)) {
    result["enumName"] = enumInfo->getName();
    result["enumFlags"] = enumInfo->isFlags();
    result["enumValues"] = describeEnumInfo(enumInfo)["values"];
    result["enum"] = describeEnumInfo(enumInfo);
  } else {
    result["enumName"] = py::none();
    result["enumFlags"] = false;
    result["enumValues"] = py::dict();
    result["enum"] = py::none();
  }
  py::dict metadata;
  for (const auto &key : parameter.getMetadataKeys())
    metadata[py::str(key)] =
        PhPythonBindings::toPyObject(parameter.getMetadata(key));
  result["metadata"] = metadata;
  py::list metadataKeys;
  for (const auto &key : parameter.getMetadataKeys())
    metadataKeys.append(key);
  result["metadataKeys"] = metadataKeys;
  return result;
}

py::list describeParameters(const std::vector<PhParameterInfo> &parameters) {
  py::list result;
  for (const auto &parameter : parameters)
    result.append(describeParameter(parameter));
  return result;
}

py::dict describeConstructor(const PhTypeInfo *typeInfo,
                             const PhConstructorInfo *constructorInfo) {
  py::dict result;
  if (!typeInfo || !constructorInfo)
    return result;

  result["parameters"] = describeParameters(constructorInfo->getParameters());
  result["signature"] =
      signatureText(typeInfo->getName(), constructorInfo->getParameters(),
                    &typeid(void), false);
  result["textSignature"] =
      textSignature(constructorInfo->getParameters(), false);
  return result;
}

py::dict describeEnumInfo(const PhEnumInfo *enumInfo);
PhTypeInfo *typeInfoFromPythonSpecifier(const py::object &object);

const PhEnumInfo *enumInfoFromMetadata(const PhVariant &value) {
  if (!value.isValid())
    return nullptr;
  const std::string enumName = value.toString();
  if (enumName.empty())
    return nullptr;
  return PhTypeRegistry::getEnumInfoByName(enumName);
}

const PhEnumInfo *enumInfoForProperty(const PhPropertyInfo *propertyInfo) {
  if (!propertyInfo)
    return nullptr;

  if (auto *type = propertyInfo->getType()) {
    if (auto *enumInfo = type->getEnumInfo())
      return enumInfo;
  }

  return enumInfoFromMetadata(propertyInfo->getMetadata("enum"));
}

const PhEnumInfo *enumInfoForParameter(const PhParameterInfo *parameterInfo) {
  if (!parameterInfo)
    return nullptr;

  if (auto *enumInfo = PhTypeRegistry::getEnumInfo(parameterInfo->getTypeId()))
    return enumInfo;

  return enumInfoFromMetadata(parameterInfo->getMetadata("enum"));
}

PhVariant toPhVariantForParameter(const PhParameterInfo *parameterInfo,
                                  py::object value,
                                  const std::type_info *expectedType) {
  if (const PhEnumInfo *enumInfo = enumInfoForParameter(parameterInfo);
      enumInfo && py::isinstance<py::str>(value)) {
    return enumInfo->toVariant(enumInfo->fromString(value.cast<std::string>()));
  }

  return toPhVariantForExpectedType(value, expectedType);
}

PhVariant toPhVariantForProperty(const PhPropertyInfo *propertyInfo,
                                 py::object value) {
  if (const PhEnumInfo *enumInfo = enumInfoForProperty(propertyInfo);
      enumInfo && py::isinstance<py::str>(value)) {
    return enumInfo->toVariant(enumInfo->fromString(value.cast<std::string>()));
  }

  return toPhVariantForExpectedType(
      value, propertyInfo && propertyInfo->getType()
                 ? &propertyInfo->getType()->getTypeInfo()
                 : nullptr);
}

py::dict describeProperty(const PhPropertyInfo *propertyInfo,
                          const PhTypeInfo *declaringType = nullptr) {
  py::dict result;
  if (!propertyInfo)
    return result;

  result["name"] = PhScriptNaming::snakeCase(propertyInfo->getName());
  result["declaringType"] = declaringType ? declaringType->getName() : "";
  result["type"] = propertyInfo->getType() ? propertyInfo->getType()->getName()
                                           : "<unknown>";
  result["pythonType"] =
      propertyInfo->getType()
          ? pythonTypeName(&propertyInfo->getType()->getTypeInfo())
          : "<unknown>";
  if (const PhEnumInfo *enumInfo = enumInfoForProperty(propertyInfo)) {
    result["enumName"] = enumInfo->getName();
    result["enumFlags"] = enumInfo->isFlags();
    result["enumValues"] = describeEnumInfo(enumInfo)["values"];
    result["enum"] = describeEnumInfo(enumInfo);
  } else {
    result["enumName"] = py::none();
    result["enumFlags"] = false;
    result["enumValues"] = py::dict();
    result["enum"] = py::none();
  }
  result["readOnly"] = propertyInfo->isReadOnly();
  result["doc"] = propertyDoc(propertyInfo);
  py::dict metadata;
  for (const auto &key : propertyInfo->getMetadataKeys())
    metadata[py::str(key)] =
        PhPythonBindings::toPyObject(propertyInfo->getMetadata(key));
  result["metadata"] = metadata;
  py::list metadataKeys;
  for (const auto &key : propertyInfo->getMetadataKeys())
    metadataKeys.append(key);
  result["metadataKeys"] = metadataKeys;
  return result;
}

py::dict describeMethod(const PhMethodInfo *methodInfo,
                        const PhTypeInfo *declaringType = nullptr) {
  py::dict result;
  if (!methodInfo)
    return result;

  result["name"] = PhScriptNaming::snakeCase(methodInfo->getName());
  result["declaringType"] = declaringType ? declaringType->getName() : "";
  result["returnType"] = reflectedTypeName(methodInfo->getReturnTypeId());
  result["pythonReturnType"] = pythonTypeName(methodInfo->getReturnTypeId());
  result["const"] = methodInfo->isConst();
  result["static"] = methodInfo->isStatic();
  result["parameters"] = describeParameters(methodInfo->getParameters());
  const bool includeSelf = !methodInfo->isStatic();
  result["signature"] =
      signatureText(methodInfo->getName(), methodInfo->getParameters(),
                    methodInfo->getReturnTypeId(), includeSelf);
  result["textSignature"] =
      textSignature(methodInfo->getParameters(), includeSelf);
  result["doc"] = methodDoc(methodInfo, includeSelf);
  py::dict metadata;
  for (const auto &key : methodInfo->getMetadataKeys())
    metadata[py::str(key)] =
        PhPythonBindings::toPyObject(methodInfo->getMetadata(key));
  result["metadata"] = metadata;
  py::list metadataKeys;
  for (const auto &key : methodInfo->getMetadataKeys())
    metadataKeys.append(key);
  result["metadataKeys"] = metadataKeys;
  return result;
}

py::dict describeSignal(const PhSignalInfo *signalInfo,
                        const PhTypeInfo *declaringType = nullptr) {
  py::dict result;
  if (!signalInfo)
    return result;

  result["name"] = PhScriptNaming::snakeCase(signalInfo->getName());
  result["declaringType"] = declaringType ? declaringType->getName() : "";
  result["eventType"] = reflectedTypeName(signalInfo->getEventTypeId());
  result["pythonEventType"] = pythonTypeName(signalInfo->getEventTypeId());
  return result;
}

void appendPropertyDescriptions(PhTypeInfo *typeInfo, py::list &result,
                                std::set<std::string> &seen,
                                std::unordered_set<PhTypeInfo *> &visited) {
  if (!typeInfo || visited.count(typeInfo))
    return;
  visited.insert(typeInfo);

  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    const PhPropertyInfo *propertyInfo = typeInfo->getPropertyAt(i);
    if (propertyInfo && seen.insert(propertyInfo->getName()).second)
      result.append(describeProperty(propertyInfo, typeInfo));
  }

  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *baseInfo = typeInfo->getBaseClassAt(i);
    if (baseInfo)
      appendPropertyDescriptions(baseInfo->getType(), result, seen, visited);
  }
}

void appendMethodDescriptions(PhTypeInfo *typeInfo, py::list &result,
                              std::set<std::string> &seen,
                              std::unordered_set<PhTypeInfo *> &visited) {
  if (!typeInfo || visited.count(typeInfo))
    return;
  visited.insert(typeInfo);

  for (size_t i = 0; i < typeInfo->getMethodCount(); ++i) {
    const PhMethodInfo *methodInfo = typeInfo->getMethodAt(i);
    if (methodInfo && seen.insert(methodInfo->getName()).second)
      result.append(describeMethod(methodInfo, typeInfo));
  }

  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *baseInfo = typeInfo->getBaseClassAt(i);
    if (baseInfo)
      appendMethodDescriptions(baseInfo->getType(), result, seen, visited);
  }
}

void appendSignalDescriptions(PhTypeInfo *typeInfo, py::list &result,
                              std::set<std::string> &seen,
                              std::unordered_set<PhTypeInfo *> &visited) {
  if (!typeInfo || visited.count(typeInfo))
    return;
  visited.insert(typeInfo);

  for (size_t i = 0; i < typeInfo->getSignalCount(); ++i) {
    const PhSignalInfo *signalInfo = typeInfo->getSignalAt(i);
    if (signalInfo && seen.insert(signalInfo->getName()).second)
      result.append(describeSignal(signalInfo, typeInfo));
  }

  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *baseInfo = typeInfo->getBaseClassAt(i);
    if (baseInfo)
      appendSignalDescriptions(baseInfo->getType(), result, seen, visited);
  }
}

void collectPropertyNames(PhTypeInfo *typeInfo, std::set<std::string> &names,
                          std::unordered_set<PhTypeInfo *> &visited) {
  if (!typeInfo || visited.count(typeInfo))
    return;
  visited.insert(typeInfo);

  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    const PhPropertyInfo *propertyInfo = typeInfo->getPropertyAt(i);
    if (propertyInfo)
      names.insert(propertyInfo->getName());
  }

  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *baseInfo = typeInfo->getBaseClassAt(i);
    if (baseInfo)
      collectPropertyNames(baseInfo->getType(), names, visited);
  }
}

void collectMethodNames(PhTypeInfo *typeInfo, std::set<std::string> &names,
                        std::unordered_set<PhTypeInfo *> &visited) {
  if (!typeInfo || visited.count(typeInfo))
    return;
  visited.insert(typeInfo);

  for (size_t i = 0; i < typeInfo->getMethodCount(); ++i) {
    const PhMethodInfo *methodInfo = typeInfo->getMethodAt(i);
    if (methodInfo)
      names.insert(methodInfo->getName());
  }

  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *baseInfo = typeInfo->getBaseClassAt(i);
    if (baseInfo)
      collectMethodNames(baseInfo->getType(), names, visited);
  }
}

py::list sortedNameList(const std::set<std::string> &names) {
  py::list result;
  for (const auto &name : names)
    result.append(name);
  return result;
}

// Every member of a type and its bases, in the engine's spelling.
std::set<std::string> engineMemberNames(PhTypeInfo *typeInfo) {
  std::set<std::string> names;
  std::unordered_set<PhTypeInfo *> visited;
  collectPropertyNames(typeInfo, names, visited);
  visited.clear();
  collectMethodNames(typeInfo, names, visited);
  return names;
}

std::set<std::string> pythonNames(const std::set<std::string> &engineNames) {
  std::set<std::string> names;
  for (const std::string &name : engineNames)
    names.insert(PhScriptNaming::snakeCase(name));
  return names;
}

// A name as a script wrote it, back to the engine's own spelling.
//
// Exact first, so the engine's own name always works -- an editor tool or a
// saved expression may hold one. Then by conversion, which is how a script
// that wrote `get_node` reaches `getNode`. Searched rather than inverted,
// because snakeCase is one-way: `to_rgba8` cannot be turned back into
// `toRGBA8`.
//
// Unresolved names are returned unchanged, so the caller reports "no such
// member" naming what the script actually wrote.
std::string engineMemberName(PhTypeInfo *typeInfo, const std::string &name) {
  if (!typeInfo)
    return name;
  const std::set<std::string> names = engineMemberNames(typeInfo);
  if (names.contains(name))
    return name;
  for (const std::string &candidate : names)
    if (PhScriptNaming::snakeCase(candidate) == name)
      return candidate;
  return name;
}

py::list reflectedPropertyNames(PhTypeInfo *typeInfo) {
  std::set<std::string> names;
  std::unordered_set<PhTypeInfo *> visited;
  collectPropertyNames(typeInfo, names, visited);
  return sortedNameList(pythonNames(names));
}

py::list reflectedMethodNames(PhTypeInfo *typeInfo) {
  std::set<std::string> names;
  std::unordered_set<PhTypeInfo *> visited;
  collectMethodNames(typeInfo, names, visited);
  return sortedNameList(pythonNames(names));
}

py::dict describeTypeInfo(const PhTypeInfo *typeInfo) {
  py::dict result;
  if (!typeInfo)
    return result;

  result["name"] = typeInfo->getName();
  result["doc"] = typeDoc(typeInfo);
  result["size"] = typeInfo->getSize();
  result["alignment"] = typeInfo->getAlignment();
  result["abstract"] = typeInfo->isAbstract();
  result["singleton"] = typeInfo->isSingleton();
  result["container"] = typeInfo->isContainer();
  result["enum"] = typeInfo->isEnum();
  result["enumInfo"] = py::none();
  result["enumValues"] = py::dict();
  result["enumValueList"] = py::list();
  result["containerKind"] = py::none();
  result["elementType"] = py::none();
  result["keyType"] = py::none();
  result["valueType"] = py::none();
  result["pythonElementType"] = py::none();
  result["pythonKeyType"] = py::none();
  result["pythonValueType"] = py::none();

  if (typeInfo->isContainer()) {
    if (auto *containerInfo = typeInfo->getContainerInfo()) {
      result["containerKind"] = containerKindName(containerInfo->getType());
      if (auto *elementType = containerInfo->getElementTypeId()) {
        result["elementType"] = reflectedTypeName(elementType);
        result["pythonElementType"] = pythonTypeName(elementType);
      }
      if (auto *keyType = containerInfo->getKeyTypeId()) {
        result["keyType"] = reflectedTypeName(keyType);
        result["pythonKeyType"] = pythonTypeName(keyType);
      }
      if (auto *valueType = containerInfo->getValueTypeId()) {
        result["valueType"] = reflectedTypeName(valueType);
        result["pythonValueType"] = pythonTypeName(valueType);
      }
    }
  }

  if (typeInfo->isEnum()) {
    if (auto *enumInfo = typeInfo->getEnumInfo()) {
      const py::dict enumDescription = describeEnumInfo(enumInfo);
      result["enumInfo"] = enumDescription;
      result["enumValues"] = enumDescription["values"];
      result["enumValueList"] = enumDescription["valueList"];
    }
  }

  py::list bases;
  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *baseInfo = typeInfo->getBaseClassAt(i);
    if (baseInfo && baseInfo->getType())
      bases.append(baseInfo->getType()->getName());
  }
  result["bases"] = bases;
  result["baseTypes"] = bases;

  py::list constructors;
  for (size_t i = 0; i < typeInfo->getConstructorCount(); ++i)
    constructors.append(
        describeConstructor(typeInfo, typeInfo->getConstructorAt(i)));
  result["constructors"] = constructors;

  py::list properties;
  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i)
    properties.append(describeProperty(typeInfo->getPropertyAt(i), typeInfo));
  result["properties"] = properties;

  py::list methods;
  for (size_t i = 0; i < typeInfo->getMethodCount(); ++i)
    methods.append(describeMethod(typeInfo->getMethodAt(i), typeInfo));
  result["methods"] = methods;

  py::list signals;
  for (size_t i = 0; i < typeInfo->getSignalCount(); ++i)
    signals.append(describeSignal(typeInfo->getSignalAt(i), typeInfo));
  result["signals"] = signals;

  py::list allProperties;
  std::set<std::string> seenProperties;
  std::unordered_set<PhTypeInfo *> visitedPropertyTypes;
  appendPropertyDescriptions(const_cast<PhTypeInfo *>(typeInfo), allProperties,
                             seenProperties, visitedPropertyTypes);
  result["allProperties"] = allProperties;

  py::list allMethods;
  std::set<std::string> seenMethods;
  std::unordered_set<PhTypeInfo *> visitedMethodTypes;
  appendMethodDescriptions(const_cast<PhTypeInfo *>(typeInfo), allMethods,
                           seenMethods, visitedMethodTypes);
  result["allMethods"] = allMethods;

  py::list allSignals;
  std::set<std::string> seenSignals;
  std::unordered_set<PhTypeInfo *> visitedSignalTypes;
  appendSignalDescriptions(const_cast<PhTypeInfo *>(typeInfo), allSignals,
                           seenSignals, visitedSignalTypes);
  result["allSignals"] = allSignals;

  py::list metadataKeys;
  py::dict metadata;
  for (const auto &[key, value] : typeInfo->getAllMetadata()) {
    metadataKeys.append(key);
    metadata[py::str(key)] = PhPythonBindings::toPyObject(value);
  }
  result["metadataKeys"] = metadataKeys;
  result["metadata"] = metadata;

  return result;
}

PhTypeInfo *typeInfoFromPythonSpecifier(const py::object &object) {
  try {
    if (py::isinstance<py::str>(object)) {
      return PhTypeRegistry::getTypeByName(object.cast<std::string>());
    }
    return pythonObjectType(object);
  } catch (const std::exception &) {
    return nullptr;
  }
}

const PhPropertyInfo *findPropertyInfo(PhTypeInfo *typeInfo,
                                       const std::string &name,
                                       PhTypeInfo **declaringType = nullptr) {
  if (!typeInfo)
    return nullptr;

  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    const PhPropertyInfo *propertyInfo = typeInfo->getPropertyAt(i);
    if (propertyInfo && matchesMemberName(propertyInfo->getName(), name)) {
      if (declaringType)
        *declaringType = typeInfo;
      return propertyInfo;
    }
  }

  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *baseInfo = typeInfo->getBaseClassAt(i);
    if (baseInfo) {
      if (auto *propertyInfo =
              findPropertyInfo(baseInfo->getType(), name, declaringType))
        return propertyInfo;
    }
  }
  return nullptr;
}

const PhMethodInfo *findMethodInfo(PhTypeInfo *typeInfo,
                                   const std::string &name,
                                   PhTypeInfo **declaringType = nullptr) {
  if (!typeInfo)
    return nullptr;

  for (size_t i = 0; i < typeInfo->getMethodCount(); ++i) {
    const PhMethodInfo *methodInfo = typeInfo->getMethodAt(i);
    if (methodInfo && matchesMemberName(methodInfo->getName(), name)) {
      if (declaringType)
        *declaringType = typeInfo;
      return methodInfo;
    }
  }

  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *baseInfo = typeInfo->getBaseClassAt(i);
    if (baseInfo) {
      if (auto *methodInfo =
              findMethodInfo(baseInfo->getType(), name, declaringType))
        return methodInfo;
    }
  }
  return nullptr;
}

const PhMethodInfo *findMethodInfo(PhTypeInfo *typeInfo,
                                   const std::string &name, void *object,
                                   void **adjustedObject) {
  if (!typeInfo)
    return nullptr;

  if (auto *methodInfo = typeInfo->getMethod(name)) {
    if (adjustedObject)
      *adjustedObject = object;
    return methodInfo;
  }

  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *baseInfo = typeInfo->getBaseClassAt(i);
    if (!baseInfo || !baseInfo->getType())
      continue;
    void *baseObject = object ? baseInfo->cast(object) : nullptr;
    if (auto *methodInfo = findMethodInfo(baseInfo->getType(), name, baseObject,
                                          adjustedObject))
      return methodInfo;
  }
  return nullptr;
}

PhTypeInfo *reflectedObjectType(PhTypeInfo *fallbackTypeInfo,
                                const py::object &object) {
  if (auto *typeInfo = pythonObjectType(object))
    return typeInfo;
  return fallbackTypeInfo;
}

// The engine object `instance` is, if it is one.
PhObject *asEngineObject(void *instance, PhTypeInfo *type) {
  static PhTypeInfo *objectType = PhTypeRegistry::getType<PhObject>();
  return instance && type && objectType
             ? static_cast<PhObject *>(type->castTo(instance, objectType))
             : nullptr;
}

// The one way a script reads or writes a reflected property: on the thread
// that owns the object, with the GIL let go meanwhile (that thread may need it
// for a script hook). `owner` is the object as `property` takes it.
// ⚠️ Every path in (attribute, item, bulk) comes through these, or a script
// reaches a scene's object from the wrong thread.
py::object readProperty(const py::object &object, void *owner,
                        PhTypeInfo *ownerType, const PhPropertyInfo &property) {
  const auto handle = scriptHandleOf(object);
  PhPropertyResult result;
  {
    py::gil_scoped_release release;
    const auto work = [&] {
      if (handle)
        handle->resolve();
      result = property.tryGetValue(owner);
    };
    if (handle)
      phRunWhereOwned(handle->reference(), work);
    else
      phRunWhereOwned(owner, ownerType, work);
  }
  if (!result.success)
    throw std::runtime_error(result.diagnostic);
  return PhPythonBindings::toPyObject(result.value);
}

void writeProperty(const py::object &object, void *owner, PhTypeInfo *ownerType,
                   const PhPropertyInfo &property, const py::object &value) {
  const PhVariant converted = toPhVariantForProperty(&property, value);
  const auto handle = scriptHandleOf(object);
  PhPropertyResult result;
  {
    py::gil_scoped_release release;
    const auto work = [&] {
      if (handle)
        handle->resolve();
      result = property.trySetValue(owner, converted);
      // A resource's users follow a script's write as they do a person's.
      if (result.success)
        if (auto *object = asEngineObject(owner, ownerType))
          phPropertyEdited(object);
    };
    if (handle)
      phRunWhereOwned(handle->reference(), work);
    else
      phRunWhereOwned(owner, ownerType, work);
  }
  if (!result.success)
    throw std::runtime_error(result.diagnostic);
}

py::object getReflectedProperty(PhTypeInfo *fallbackTypeInfo, py::object object,
                                const std::string &name) {
  PhTypeInfo *typeInfo = reflectedObjectType(fallbackTypeInfo, object);
  if (!typeInfo || !py::hasattr(object, "_cpp_ptr")) {
    throw std::runtime_error("Object is not a reflected Phantom instance");
  }

  void *ptr = cppObjectPointer(object, typeInfo);
  void *adjustedPtr = nullptr;
  PhPropertyInfo *propertyInfo = typeInfo->findProperty(
      engineMemberName(typeInfo, name), ptr, &adjustedPtr);
  if (!propertyInfo) {
    throw std::runtime_error("Type '" + typeInfo->getName() +
                             "' has no property '" + name + "'");
  }
  return readProperty(object, adjustedPtr, typeInfo, *propertyInfo);
}

void setReflectedProperty(PhTypeInfo *fallbackTypeInfo, py::object object,
                          const std::string &name, py::object value) {
  PhTypeInfo *typeInfo = reflectedObjectType(fallbackTypeInfo, object);
  if (!typeInfo || !py::hasattr(object, "_cpp_ptr")) {
    throw std::runtime_error("Object is not a reflected Phantom instance");
  }

  void *ptr = cppObjectPointer(object, typeInfo);
  void *adjustedPtr = nullptr;
  PhPropertyInfo *propertyInfo = typeInfo->findProperty(
      engineMemberName(typeInfo, name), ptr, &adjustedPtr);
  if (!propertyInfo) {
    throw std::runtime_error("Type '" + typeInfo->getName() +
                             "' has no property '" + name + "'");
  }
  writeProperty(object, adjustedPtr, typeInfo, *propertyInfo, value);
}

bool hasReflectedProperty(PhTypeInfo *fallbackTypeInfo, py::object object,
                          const std::string &name) {
  PhTypeInfo *typeInfo = reflectedObjectType(fallbackTypeInfo, object);
  if (!typeInfo || !py::hasattr(object, "_cpp_ptr"))
    return false;

  void *ptr = cppObjectPointer(object, typeInfo);
  void *adjustedPtr = nullptr;
  return typeInfo->findProperty(engineMemberName(typeInfo, name), ptr,
                                &adjustedPtr) != nullptr;
}

py::object callReflectedObjectMethod(PhTypeInfo *fallbackTypeInfo,
                                     py::object object, const std::string &name,
                                     py::args args, py::kwargs kwargs) {
  PhTypeInfo *typeInfo = reflectedObjectType(fallbackTypeInfo, object);
  if (!typeInfo || !py::hasattr(object, "_cpp_ptr")) {
    throw std::runtime_error("Object is not a reflected Phantom instance");
  }

  void *ptr = cppObjectPointer(object, typeInfo);
  void *adjustedPtr = nullptr;
  const PhMethodInfo *methodInfo = findMethodInfo(
      typeInfo, engineMemberName(typeInfo, name), ptr, &adjustedPtr);
  if (!methodInfo) {
    throw std::runtime_error("Type '" + typeInfo->getName() +
                             "' has no method '" + name + "'");
  }

  std::vector<PhVariant> variants =
      buildMethodArguments(methodInfo, args, kwargs);
  if (methodInfo->isStatic())
    return callReflectedMethod(methodInfo, nullptr, variants);
  return callReflectedMethod(methodInfo, adjustedPtr, variants, ptr, typeInfo,
                             scriptHandleOf(object).get());
}

bool hasReflectedMethod(PhTypeInfo *fallbackTypeInfo, py::object object,
                        const std::string &name) {
  PhTypeInfo *typeInfo = reflectedObjectType(fallbackTypeInfo, object);
  if (!typeInfo || !py::hasattr(object, "_cpp_ptr"))
    return false;

  void *ptr = cppObjectPointer(object, typeInfo);
  void *adjustedPtr = nullptr;
  return findMethodInfo(typeInfo, engineMemberName(typeInfo, name), ptr,
                        &adjustedPtr) != nullptr;
}

py::object createReflectedObject(const std::string &name, py::args args,
                                 py::kwargs kwargs) {
  auto *typeInfo = PhTypeRegistry::getTypeByName(name);
  if (!typeInfo)
    throw std::runtime_error("Unknown reflected type '" + name + "'");
  if (typeInfo->isAbstract())
    throw std::runtime_error("Reflected type '" + name + "' is abstract");
  if (typeInfo->getConstructorCount() == 0)
    throw std::runtime_error("Reflected type '" + name +
                             "' has no reflected constructor");

  std::vector<PhVariant> variants =
      buildConstructorArguments(typeInfo, args, kwargs);
  PhCreateResult createResult;
  {
    py::gil_scoped_release release;
    createResult = typeInfo->tryCreate(variants);
  }
  if (!createResult.success)
    throw std::runtime_error(createResult.diagnostic);
  return PhPythonBindings::toPyObject(createResult.value);
}

void collectMemberNames(PhTypeInfo *typeInfo, std::set<std::string> &names,
                        std::unordered_set<PhTypeInfo *> &visited) {
  if (!typeInfo || visited.count(typeInfo))
    return;
  visited.insert(typeInfo);

  // The Python spelling, because dir() answers what a script may write.
  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    const PhPropertyInfo *propertyInfo = typeInfo->getPropertyAt(i);
    if (propertyInfo)
      names.insert(PhScriptNaming::snakeCase(propertyInfo->getName()));
  }

  for (size_t i = 0; i < typeInfo->getMethodCount(); ++i) {
    const PhMethodInfo *methodInfo = typeInfo->getMethodAt(i);
    if (methodInfo)
      names.insert(PhScriptNaming::snakeCase(methodInfo->getName()));
  }

  for (auto *enumInfo : typeInfo->getInnerEnums()) {
    if (enumInfo)
      names.insert(enumInfo->getName());
  }

  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *baseInfo = typeInfo->getBaseClassAt(i);
    if (baseInfo)
      collectMemberNames(baseInfo->getType(), names, visited);
  }
}

py::list reflectedObjectDir(PhTypeInfo *fallbackTypeInfo,
                            const py::object &object) {
  PhTypeInfo *typeInfo = pythonObjectType(object);
  if (!typeInfo)
    typeInfo = fallbackTypeInfo;

  std::set<std::string> names;
  std::unordered_set<PhTypeInfo *> visited;
  collectMemberNames(typeInfo, names, visited);

  names.insert("__class__");
  names.insert("__doc__");
  names.insert("__module__");
  names.insert("__repr__");
  names.insert("__str__");
  names.insert("call");
  names.insert("get_property");
  names.insert("has_method");
  names.insert("has_property");
  names.insert("method_names");
  names.insert("property_names");
  names.insert("set_property");

  py::list result;
  for (const auto &name : names)
    result.append(name);
  return result;
}

py::dict describeEnumInfo(const PhEnumInfo *enumInfo) {
  py::dict result;
  if (!enumInfo)
    return result;

  result["name"] = enumInfo->getName();
  result["flags"] = enumInfo->isFlags();
  result["inner"] = enumInfo->isInnerEnum();
  if (auto *parent = enumInfo->getParentType())
    result["parent"] = parent->getName();
  else
    result["parent"] = py::none();

  py::dict values;
  py::list valueList;
  for (const auto &enumValue : enumInfo->getValues()) {
    const std::string &name = enumValue.getName();
    const int64_t value = enumValue.getValue();
    values[name.c_str()] = value;
    py::dict item;
    item["name"] = name;
    item["value"] = value;
    valueList.append(item);
  }
  result["values"] = values;
  result["valueList"] = valueList;
  return result;
}

py::list filteredTypeNames(py::object base, bool constructibleOnly,
                           bool includeAbstract, bool includeEnums) {
  PhTypeInfo *baseType = nullptr;
  if (!base.is_none()) {
    baseType = typeInfoFromPythonSpecifier(base);
    if (!baseType)
      throw std::runtime_error("Base is not a reflected Phantom type");
  }

  std::vector<std::string> names;
  for (auto *typeInfo : PhTypeRegistry::getAllTypes()) {
    if (!typeInfo || typeInfo->isContainer() ||
        typeInfo->getKind() == PhTypeKind::Primitive)
      continue;
    if (baseType && typeInfo != baseType && !typeInfo->isDerivedFrom(baseType))
      continue;
    if (!includeEnums && typeInfo->isEnum())
      continue;
    if (!includeAbstract && typeInfo->isAbstract())
      continue;
    if (constructibleOnly &&
        (typeInfo->isAbstract() ||
         (!typeInfo->isSingleton() && typeInfo->getConstructorCount() == 0))) {
      continue;
    }
    names.push_back(typeInfo->getName());
  }

  std::sort(names.begin(), names.end());
  py::list result;
  for (const auto &name : names)
    result.append(name);
  return result;
}

std::vector<std::string> sortedEnumNames() {
  std::vector<std::string> names;
  for (auto *enumInfo : PhTypeRegistry::getAllEnums()) {
    if (enumInfo)
      names.push_back(enumInfo->getName());
  }
  std::sort(names.begin(), names.end());
  return names;
}

size_t clampCursor(const std::string &code, int64_t cursor) {
  if (cursor < 0)
    return code.size();
  return std::min(static_cast<size_t>(cursor), code.size());
}

bool isCompletionChar(char value) {
  const auto ch = static_cast<unsigned char>(value);
  return std::isalnum(ch) || value == '_' || value == '.';
}

std::pair<size_t, std::string> completionPrefix(const std::string &code,
                                                int64_t cursor) {
  const size_t end = clampCursor(code, cursor);
  size_t begin = end;
  while (begin > 0 && isCompletionChar(code[begin - 1]))
    --begin;
  return {begin, code.substr(begin, end - begin)};
}

std::string completionDisplay(const std::string &candidate,
                              const std::string &prefix) {
  if (candidate.size() >= prefix.size() &&
      candidate.compare(0, prefix.size(), prefix) == 0) {
    return candidate.substr(prefix.size());
  }

  const size_t dot = candidate.rfind('.');
  if (dot != std::string::npos && dot + 1 < candidate.size())
    return candidate.substr(dot + 1);
  return candidate;
}

std::string firstDocLine(const std::string &doc) {
  size_t begin = 0;
  while (begin < doc.size()) {
    const size_t end = doc.find('\n', begin);
    const std::string line = doc.substr(
        begin, end == std::string::npos ? std::string::npos : end - begin);
    if (!line.empty())
      return line;
    if (end == std::string::npos)
      break;
    begin = end + 1;
  }
  return {};
}

std::string completionExpression(const std::string &candidate) {
  if (candidate.size() >= 2 && candidate.ends_with("()"))
    return candidate.substr(0, candidate.size() - 2);
  if (!candidate.empty() && candidate.back() == '(')
    return candidate.substr(0, candidate.size() - 1);
  return candidate;
}

struct ReflectedCompletionMember {
  PhTypeInfo *ownerType = nullptr;
  const PhMethodInfo *methodInfo = nullptr;
  const PhPropertyInfo *propertyInfo = nullptr;
};

ReflectedCompletionMember
reflectedCompletionMember(const std::string &expression,
                          const py::dict &globals) {
  ReflectedCompletionMember result;
  const size_t dot = expression.rfind('.');
  if (dot == std::string::npos || dot == 0 || dot + 1 >= expression.size())
    return result;

  const std::string ownerExpression = expression.substr(0, dot);
  const std::string memberName = expression.substr(dot + 1);

  try {
    py::object owner =
        py::module_::import("builtins").attr("eval")(ownerExpression, globals);
    PhTypeInfo *ownerType = pythonObjectType(owner);
    if (!ownerType)
      return result;

    result.ownerType = ownerType;
    result.methodInfo = findMethodInfo(ownerType, memberName);
    result.propertyInfo = findPropertyInfo(ownerType, memberName);
  } catch (const py::error_already_set &) {
    return result;
  } catch (const std::exception &) {
    return result;
  }

  return result;
}

std::string reflectedCompletionDetail(const std::string &expression,
                                      const py::dict &globals) {
  const ReflectedCompletionMember member =
      reflectedCompletionMember(expression, globals);
  if (member.methodInfo) {
    return signatureText(
        PhScriptNaming::snakeCase(member.methodInfo->getName()),
        member.methodInfo->getParameters(),
        member.methodInfo->getReturnTypeId(), !member.methodInfo->isStatic());
  }

  if (member.propertyInfo)
    return firstDocLine(propertyDoc(member.propertyInfo));

  return {};
}

std::string pythonCompletionKind(const std::string &expression,
                                 const py::dict &globals) {
  try {
    py::object object =
        py::module_::import("builtins").attr("eval")(expression, globals);
    if (PyModule_Check(object.ptr()))
      return "module";

    if (PyType_Check(object.ptr())) {
      try {
        const std::string name = object.attr("__name__").cast<std::string>();
        if (PhTypeRegistry::getTypeByName(name))
          return "type";
        if (PhTypeRegistry::getEnumInfoByName(name))
          return "enum";
      } catch (const std::exception &) {
      }
      return "type";
    }

    if (PyCallable_Check(object.ptr()))
      return "function";
  } catch (const py::error_already_set &) {
    return {};
  } catch (const std::exception &) {
    return {};
  }
  return {};
}

std::string completionKind(const std::string &candidate,
                           const py::dict &globals) {
  const std::string expression = completionExpression(candidate);
  const ReflectedCompletionMember member =
      reflectedCompletionMember(expression, globals);
  if (member.methodInfo)
    return "method";
  if (member.propertyInfo)
    return "property";
  const std::string pythonKind = pythonCompletionKind(expression, globals);
  if (!pythonKind.empty())
    return pythonKind;
  return !candidate.empty() && candidate.back() == '(' ? "method" : "symbol";
}

std::string completionDetail(const std::string &candidate,
                             const py::dict &globals) {
  try {
    const std::string expression = completionExpression(candidate);
    if (expression.empty())
      return candidate;

    const std::string reflectedDetail =
        reflectedCompletionDetail(expression, globals);
    if (!reflectedDetail.empty())
      return reflectedDetail;

    py::object object =
        py::module_::import("builtins").attr("eval")(expression, globals);
    py::object doc = py::getattr(object, "__doc__", py::none());
    if (doc.is_none())
      return candidate;

    const std::string line = firstDocLine(doc.cast<std::string>());
    return line.empty() ? candidate : line;
  } catch (const py::error_already_set &) {
    return candidate;
  } catch (const std::exception &) {
    return candidate;
  }
}
} // namespace

namespace {

uint64_t connectScriptSignal(PhTypeInfo *typeInfo,
                             const PhSignalInfo *signalInfo, py::object self,
                             py::object callable) {
  if (!PyCallable_Check(callable.ptr()))
    throw py::type_error("connect() takes something to call");
  void *object = cppObjectPointer(self, typeInfo);
  // Released with the GIL held, whichever thread lets go of it last.
  auto held = std::shared_ptr<py::object>(new py::object(std::move(callable)),
                                          [](py::object *callable) {
                                            if (!Py_IsInitialized())
                                              return;
                                            py::gil_scoped_acquire gil;
                                            delete callable;
                                          });
  const uint64_t id =
      signalInfo->connect(object, [signalInfo, held](const void *event) {
        if (!g_signalsOpen)
          return;
        const PhVariant value = signalInfo->copyEvent(event);
        py::gil_scoped_acquire gil;
        try {
          (*held)(PhPythonBindings::toPyObject(value));
        } catch (py::error_already_set &error) {
          PH_LOG_ERROR("Python: a callback of '{}' raised: {}",
                       signalInfo->getName(), error.what());
        }
      });
  const std::lock_guard lock(g_connectionsMutex);
  g_connections.push_back({signalInfo, object, id, scriptHandleOf(self)});
  return id;
}

void disconnectScriptSignal(PhTypeInfo *typeInfo,
                            const PhSignalInfo *signalInfo, py::object self,
                            uint64_t id) {
  void *object = cppObjectPointer(self, typeInfo);
  signalInfo->disconnect(object, id);
  const std::lock_guard lock(g_connectionsMutex);
  std::erase_if(g_connections, [&](const PhScriptConnection &each) {
    return each.signal == signalInfo && each.id == id;
  });
}

} // namespace

bool PhPythonBindings::initialize(const PhPythonRuntime &runtime) {
  g_signalsOpen = true;
  if (Py_IsInitialized())
    return true;

  // Py_Initialize() as it was, but told where Python is rather than left to
  // guess from the host's executable, which is not Python's.
  PyConfig config;
  PyConfig_InitPythonConfig(&config);
  config.parse_argv = 0;
  const auto set = [&config](wchar_t **field, const std::filesystem::path &path,
                             const char *what) {
    if (path.empty())
      return true;
    const PyStatus status =
        PyConfig_SetString(&config, field, path.wstring().c_str());
    if (PyStatus_Exception(status)) {
      PH_LOG_ERROR("Python: could not set its {}: {}", what,
                   status.err_msg ? status.err_msg : "");
      return false;
    }
    return true;
  };
  if (!set(&config.home, runtime.home, "home") ||
      !set(&config.executable, runtime.executable, "executable")) {
    PyConfig_Clear(&config);
    return false;
  }
#if !defined(_WIN32)
  // The plugin and the libpython preloaded for it are opened RTLD_LOCAL, and
  // an extension module Python opens later (math, _socket) looks the
  // interpreter's symbols up globally: it would not find them ("undefined
  // symbol: PyLong_..."). Made global, they resolve. A statically linked
  // interpreter has none to promote and this does nothing.
  if (Dl_info info{};
      dladdr(reinterpret_cast<void *>(&Py_InitializeFromConfig), &info) &&
      info.dli_fname)
    dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_GLOBAL);
#endif
  const PyStatus status = Py_InitializeFromConfig(&config);
  PyConfig_Clear(&config);
  if (PyStatus_Exception(status)) {
    PH_LOG_ERROR("Python: {} would not start: {}", runtime.description,
                 status.err_msg ? status.err_msg : "");
    return false;
  }

  try {
    py::module sys = py::module::import("sys");
    py::list path = sys.attr("path");

    std::filesystem::path exe_path = std::filesystem::current_path();
    path.append((exe_path / "python_modules").string());
    path.append((exe_path / "scripts").string());

    // site.addsitedir, as a virtual environment's own python.exe would: its
    // .pth files apply too.
    py::module_ site = py::module_::import("site");
    for (const auto &packages : runtime.sitePackages)
      site.attr("addsitedir")(packages);
  } catch (const std::exception &error) {
    PH_LOG_WARN("Python: setting up sys.path: {}", error.what());
  }

  py::module_::import("__main__");

  try {
    initializeModule();
  } catch (const std::exception &) {
  }

  installOutputStreams();

  g_mainThreadState = PyEval_SaveThread();
  return true;
}

void PhPythonBindings::addSitePackages(const std::vector<std::string> &paths) {
  if (!Py_IsInitialized() || paths.empty())
    return;

  // initialize() released the GIL on its way out, so take it back.
  py::gil_scoped_acquire gil;
  try {
    py::list path = py::module_::import("sys").attr("path");
    for (const auto &entry : paths)
      path.append(entry);
    // A folder filled after Python first looked at it would otherwise keep
    // the finder that saw it empty.
    py::module_::import("importlib").attr("invalidate_caches")();
  } catch (const std::exception &) {
  }
}

bool PhPythonBindings::importedFrom(const std::string &folder) {
  if (!Py_IsInitialized())
    return false;
  py::gil_scoped_acquire gil;
  try {
    const py::str prefix(folder);
    for (auto item :
         py::module_::import("sys").attr("modules").attr("copy")().attr(
             "values")()) {
      py::object file = py::getattr(item, "__file__", py::none());
      if (py::isinstance<py::str>(file) &&
          file.attr("startswith")(prefix).cast<bool>())
        return true;
    }
  } catch (const std::exception &) {
  }
  return false;
}

void PhPythonBindings::removeSitePackages(
    const std::vector<std::string> &paths) {
  if (!Py_IsInitialized() || paths.empty())
    return;

  py::gil_scoped_acquire gil;
  try {
    py::list path = py::module_::import("sys").attr("path");
    for (const auto &entry : paths) {
      const py::str text(entry);
      while (path.contains(text))
        path.attr("remove")(text);
    }
  } catch (const std::exception &) {
  }
}

void PhPythonBindings::finalize() {
  if (!Py_IsInitialized())
    return;

  if (g_mainThreadState) {
    PyEval_RestoreThread(g_mainThreadState);
    g_mainThreadState = nullptr;
  }

  // Before the interpreter goes, no signal calls into it any more.
  g_signalsOpen = false;
  {
    std::vector<PhScriptConnection> connections;
    {
      const std::lock_guard lock(g_connectionsMutex);
      connections.swap(g_connections);
    }
    for (const auto &connection : connections)
      if (!connection.handle || connection.handle->isAlive())
        connection.signal->disconnect(connection.object, connection.id);
  }

  // With the GIL back and before the interpreter goes: these hold references,
  // and releasing one either without the GIL or after Py_Finalize decrefs into
  // a dead interpreter.
  g_moduleObjects.clear();
  g_pythonScopes.clear();
  Py_Finalize();
}

PhScriptResult PhPythonBindings::runString(const std::string &code) {
  return runPythonString(code, nullptr);
}

PhScriptResult
PhPythonBindings::runStringWithContext(const std::string &code,
                                       const PhScriptContext &context) {
  return runPythonString(code, &context);
}

PhScriptCompletionResult PhPythonBindings::complete(const std::string &code,
                                                    int64_t cursor) {
  return completeWithContext(code, cursor, {});
}

PhScriptCompletionResult
PhPythonBindings::completeWithContext(const std::string &code, int64_t cursor,
                                      const PhScriptContext &context) {
  if (!Py_IsInitialized()) {
    return PhScriptCompletionResult::fail("Python interpreter not initialized");
  }

  py::gil_scoped_acquire gil;

  try {
    auto [replacementStart, prefix] = completionPrefix(code, cursor);
    const size_t replacementEnd = clampCursor(code, cursor);

    py::dict globals = globalsForScope(pythonScopeName(&context));
    if (!globals.contains(py::str("PhantomEngine"))) {
      globals["PhantomEngine"] = py::module_::import("PhantomEngine");
    }

    py::object completer =
        py::module_::import("rlcompleter").attr("Completer")(globals);

    std::set<std::string> unique;
    // rlcompleter is asked for one candidate per state until it returns None.
    // The bound only guards against a pathological completer; it must stay well
    // above the number of names in the module, which is one per reflected type
    // plus the module-level functions and submodules.
    constexpr int kMaxCompletionStates = 8192;
    for (int state = 0; state < kMaxCompletionStates; ++state) {
      py::object item = completer.attr("complete")(prefix, state);
      if (item.is_none())
        break;
      unique.insert(item.cast<std::string>());
    }

    std::vector<PhScriptCompletion> items;
    items.reserve(unique.size());
    for (const std::string &candidate : unique) {
      PhScriptCompletion item;
      item.text = candidate;
      item.display = completionDisplay(candidate, prefix);
      item.detail = completionDetail(candidate, globals);
      item.kind = completionKind(candidate, globals);
      item.replacementStart = static_cast<int64_t>(replacementStart);
      item.replacementEnd = static_cast<int64_t>(replacementEnd);
      items.push_back(std::move(item));
    }

    return PhScriptCompletionResult::ok(std::move(items));
  } catch (const py::error_already_set &e) {
    return PhScriptCompletionResult::fail(
        std::string("Python completion failed: ") + e.what());
  } catch (const std::exception &e) {
    return PhScriptCompletionResult::fail(
        std::string("Python completion failed: ") + e.what());
  }
}

void PhPythonBindings::executeString(const std::string &code) {
  PhScriptResult result = runString(code);
  if (!result.success)
    throw std::runtime_error(result.diagnostic);
}

py::object PhPythonBindings::toPyObject(const PhVariant &var) {
  if (!var.isValid())
    return py::none();
  if (var.isNull())
    return py::none();

  switch (var.getValueType()) {
  case PhVariant::ValueType::BOOL:
    return py::bool_(var.toBool());

  case PhVariant::ValueType::INT8:
  case PhVariant::ValueType::INT16:
  case PhVariant::ValueType::INT32:
  case PhVariant::ValueType::INT64:
  case PhVariant::ValueType::UINT8:
  case PhVariant::ValueType::UINT16:
  case PhVariant::ValueType::UINT32:
  case PhVariant::ValueType::UINT64:
    return py::int_(var.toInteger());

  case PhVariant::ValueType::FLOAT:
  case PhVariant::ValueType::DOUBLE:
    return py::float_(var.toReal());

  case PhVariant::ValueType::STRING:
    return py::str(var.toString());

  case PhVariant::ValueType::OBJECT_SHARED: {
    auto objRef = var.getObjectRef();
    if (!objRef) {
      return py::none();
    }

    if (auto values = var.getAs<std::vector<PhVariant>>()) {
      py::list result;
      for (const auto &item : *values)
        result.append(toPyObject(item));
      return result;
    }
    if (auto values = var.getAs<std::vector<int>>())
      return py::cast(*values);
    if (auto values = var.getAs<std::vector<double>>())
      return py::cast(*values);
    if (auto values = var.getAs<std::vector<std::string>>())
      return py::cast(*values);
    if (auto values = var.getAs<std::map<std::string, PhVariant>>()) {
      py::dict result;
      for (const auto &[key, value] : *values)
        result[py::str(key)] = toPyObject(value);
      return result;
    }
    if (auto values = var.getAs<std::map<std::string, int>>())
      return py::cast(*values);

    // Check if it's a container type
    auto *typeInfo = PhTypeRegistry::getType(&var.getTypeInfo());
    if (typeInfo && typeInfo->isContainer()) {
      auto *containerInfo = typeInfo->getContainerInfo();

      if (containerInfo->getType() == PhContainerType::Sequential) {
        // Convert to Python list
        py::list result;
        size_t size = containerInfo->getSize(objRef.get());
        for (size_t i = 0; i < size; ++i) {
          PhVariant item = containerInfo->getAt(objRef.get(), i);
          result.append(toPyObject(item));
        }
        return result;
      } else if (containerInfo->getType() == PhContainerType::Associative) {
        // Convert to Python dict
        py::dict result;
        auto keys = containerInfo->getKeys(objRef.get());
        for (const auto &keyVar : keys) {
          PhVariant valueVar = containerInfo->getValue(objRef.get(), keyVar);
          result[toPyObject(keyVar)] = toPyObject(valueVar);
        }
        return result;
      }
    }

    // Regular object handling
    for (auto *ti : PhTypeRegistry::getAllTypes()) {
      if (ti->getTypeIndex() == var.getTypeIndex()) {
        try {
          return wrapReflectedObject(ti, objRef);
        } catch (const std::exception &) {
          return py::none();
        }
      }
    }
    return py::none();
  }

  case PhVariant::ValueType::OBJECT_RAW: {
    void *rawPtr = var.getRawPtr();
    if (!rawPtr)
      return py::none();

    auto *typeInfo = PhTypeRegistry::getType(&var.getTypeInfo());
    if (!typeInfo)
      return py::none();

    try {
      return wrapBorrowedReflectedObject(typeInfo, rawPtr);
    } catch (const std::exception &) {
      return py::none();
    }
  }

  default:
    return py::none();
  }
}

void PhPythonBindings::watch(py::object &wrapper, PhObject *object) {
  attachScriptHandle(wrapper, PhScriptHandle::watching(object));
}

PhVariant PhPythonBindings::toPhVariant(const py::object &obj) {
  if (obj.is_none())
    return PhVariant(nullptr);

  if (py::isinstance<py::bool_>(obj))
    return PhVariant(obj.cast<bool>());

  if (py::isinstance<py::int_>(obj))
    return PhVariant(obj.cast<int64_t>());

  if (py::isinstance<py::float_>(obj))
    return PhVariant(obj.cast<double>());

  if (py::isinstance<py::str>(obj))
    return PhVariant(obj.cast<std::string>());

  // Check for Python list/tuple -> vector conversion
  if (py::isinstance<py::list>(obj) || py::isinstance<py::tuple>(obj)) {
    auto sequence = obj.cast<py::sequence>();
    if (sequence.empty()) {
      return PhVariant(std::make_shared<std::vector<PhVariant>>());
    }

    auto genericVector = [&]() {
      std::vector<PhVariant> vec;
      vec.reserve(sequence.size());
      for (const auto &item : sequence)
        vec.push_back(toPhVariant(item.cast<py::object>()));
      return PhVariant(std::make_shared<std::vector<PhVariant>>(vec));
    };

    auto firstElem = sequence[0];

    try {
      if (py::isinstance<py::bool_>(firstElem)) {
        return genericVector();
      }

      if (py::isinstance<py::int_>(firstElem)) {
        std::vector<int> vec;
        vec.reserve(sequence.size());
        for (const auto &item : sequence) {
          if (py::isinstance<py::bool_>(item))
            return genericVector();
          vec.push_back(item.cast<int>());
        }
        return PhVariant(std::make_shared<std::vector<int>>(vec));
      }

      if (py::isinstance<py::float_>(firstElem)) {
        std::vector<double> vec;
        vec.reserve(sequence.size());
        for (const auto &item : sequence) {
          if (!py::isinstance<py::float_>(item))
            return genericVector();
          vec.push_back(item.cast<double>());
        }
        return PhVariant(std::make_shared<std::vector<double>>(vec));
      }

      if (py::isinstance<py::str>(firstElem)) {
        std::vector<std::string> vec;
        vec.reserve(sequence.size());
        for (const auto &item : sequence) {
          if (!py::isinstance<py::str>(item))
            return genericVector();
          vec.push_back(item.cast<std::string>());
        }
        return PhVariant(std::make_shared<std::vector<std::string>>(vec));
      }
    } catch (const py::cast_error &) {
      return genericVector();
    }

    return genericVector();
  }

  // Check for Python dict -> map conversion
  if (py::isinstance<py::dict>(obj)) {
    auto dict = obj.cast<py::dict>();

    if (dict.empty()) {
      return PhVariant(std::make_shared<std::map<std::string, PhVariant>>());
    }

    // Try string keys with int values (most common)
    try {
      std::map<std::string, int> map;
      for (const auto &[key, value] : dict) {
        map[key.cast<std::string>()] = value.cast<int>();
      }
      return PhVariant(std::make_shared<std::map<std::string, int>>(map));
    } catch (...) {
      // Fall back to generic map
      std::map<std::string, PhVariant> map;
      for (const auto &[key, value] : dict) {
        map[key.cast<std::string>()] = toPhVariant(value.cast<py::object>());
      }
      return PhVariant(std::make_shared<std::map<std::string, PhVariant>>(map));
    }
  }

  // Check for wrapped C++ object
  if (py::hasattr(obj, "_cpp_ptr") && py::hasattr(obj, "_cpp_holder")) {
    try {
      auto *typeInfo = pythonObjectType(obj);
      if (!typeInfo)
        return PhVariant();

      auto holder = obj.attr("_cpp_holder").cast<py::capsule>();
      auto *sharedPtr =
          static_cast<std::shared_ptr<void> *>(static_cast<void *>(holder));

      if (sharedPtr && *sharedPtr) {
        return PhVariant::fromSharedPtr(*sharedPtr, &typeInfo->getTypeInfo());
      }
    } catch (const std::exception &) {
    }
  }

  if (py::hasattr(obj, "_cpp_ptr")) {
    try {
      auto *typeInfo = pythonObjectType(obj);
      if (!typeInfo)
        return PhVariant();

      void *ptr = cppObjectPointer(obj);
      return PhVariant::fromRawPtr(ptr, &typeInfo->getTypeInfo());
    } catch (const PhObjectGoneError &) {
      throw; // handing on a destroyed object is the script's error to see
    } catch (const std::exception &) {
    }
  }

  return PhVariant();
}

void PhPythonBindings::bindEnum(PhEnumInfo *enumInfo, py::module_ &m) {
  if (!enumInfo)
    return;

  const std::string spelled = pythonName(enumInfo->getName());
  try {
    py::object existing = m.attr(spelled.c_str());
    if (!existing.is_none())
      return;
  } catch (const std::exception &) {
  }

  py::dict enum_dict;

  for (const auto &enumValue : enumInfo->getValues()) {
    enum_dict[enumValue.getName().c_str()] = py::int_(enumValue.getValue());
  }

  py::object enum_type = py::module_::import("enum").attr("IntEnum");
  py::object enum_class = enum_type(spelled.c_str(), enum_dict);

  enum_class.attr("to_string") = py::cpp_function(
      [enumInfo](int64_t value) { return enumInfo->toString(value); });

  enum_class.attr("from_string") = py::cpp_function(
      [enumInfo](const std::string &str) { return enumInfo->fromString(str); });

  // What the engine calls it, for anything going the other way.
  enum_class.attr("_cpp_type") = py::str(enumInfo->getName());
  m.attr(spelled.c_str()) = enum_class;
}

py::object
PhPythonBindings::bindType(PhTypeInfo *typeInfo, py::module_ &m,
                           std::unordered_set<PhTypeInfo *> &processed) {
  // An enum has a type entry too -- that is where its module is recorded --
  // but it is bound by the enum passes. Binding it here as well would put a
  // class with no values under the same name, and which of the two a script
  // sees would depend on the order the registry happens to be in.
  if (!typeInfo || typeInfo->isContainer() || typeInfo->isEnum()) {
    return py::none();
  }

  // Its own module, not the caller's: a base class in another module is bound
  // where *it* belongs, so one pass over the registry places everything.
  py::module_ target = moduleFor(typeInfo, m);

  const std::string spelled = pythonName(typeInfo->getName());
  try {
    py::object existing = target.attr(spelled.c_str());
    if (!existing.is_none()) {
      return existing;
    }
  } catch (...) {
  }

  if (processed.count(typeInfo)) {
    return py::none();
  }
  processed.insert(typeInfo);

  for (auto *enumInfo : typeInfo->getInnerEnums())
    PhPythonBindings::bindEnum(enumInfo, target);

  py::list bases;
  for (size_t i = 0; i < typeInfo->getBaseClassCount(); ++i) {
    const PhBaseClassInfo *baseInfo = typeInfo->getBaseClassAt(i);
    if (baseInfo && baseInfo->getType() && baseInfo->getType() != typeInfo) {
      py::object base = bindType(baseInfo->getType(), m, processed);
      if (!base.is_none()) {
        bases.append(base);
      }
    }
  }

  if (bases.size() == 0) {
    bases.append(py::module_::import("builtins").attr("object"));
  }

  py::dict class_dict;
  class_dict["__module__"] =
      typeInfo->getModule()
          ? "PhantomEngine." + typeInfo->getModule()->getName()
          : std::string("PhantomEngine");
  class_dict["__doc__"] = typeDoc(typeInfo);
  py::dict reprGlobals;
  reprGlobals["__phantom_repr_invoke"] =
      py::cpp_function([typeInfo](py::object self) -> std::string {
        return reflectedObjectRepr(typeInfo, self);
      });
  py::exec("def __phantom_repr(self):\n"
           "    return __phantom_repr_invoke(self)\n",
           reprGlobals);
  class_dict["__repr__"] = reprGlobals["__phantom_repr"];
  // False once the engine object is gone, so a script keeping one can ask
  // `if self.target:` before using it (Unity's destroyed object compares to
  // null the same way).
  py::dict boolGlobals;
  boolGlobals["__phantom_alive"] = py::cpp_function(
      [](py::object self) -> bool { return wrapperIsAlive(self); });
  py::exec("def __phantom_bool(self):\n"
           "    return __phantom_alive(self)\n",
           boolGlobals);
  class_dict["__bool__"] = boolGlobals["__phantom_bool"];
  class_dict["__str__"] = reprGlobals["__phantom_repr"];
  py::dict dirGlobals;
  dirGlobals["__phantom_dir_invoke"] =
      py::cpp_function([typeInfo](py::object self) -> py::list {
        return reflectedObjectDir(typeInfo, self);
      });
  py::exec("def __phantom_dir(self):\n"
           "    return __phantom_dir_invoke(self)\n",
           dirGlobals);
  class_dict["__dir__"] = dirGlobals["__phantom_dir"];

  if (typeInfo->isSingleton()) {
    class_dict["_instance"] = py::none();

    class_dict["__new__"] =
        py::cpp_function([typeInfo](py::object cls, py::args args,
                                    py::kwargs kwargs) -> py::object {
          py::object cached = cls.attr("_instance");
          if (!cached.is_none()) {
            return cached;
          }

          py::object self = py::reinterpret_steal<py::object>(
              PyType_GenericNew(reinterpret_cast<PyTypeObject *>(cls.ptr()),
                                py::tuple().ptr(), py::dict().ptr()));

          PhVariant instance = typeInfo->getInstance();
          if (!instance.isValid()) {
            throw std::runtime_error("Failed to get singleton instance of " +
                                     typeInfo->getName());
          }

          auto shared = instance.getObjectRef();
          if (shared) {
            self.attr("_cpp_ptr") = py::capsule(shared.get(), "cpp_ptr");
            self.attr("_cpp_type") = py::str(typeInfo->getName());
            auto *holder = new std::shared_ptr<void>(shared);
            self.attr("_cpp_holder") =
                py::capsule(holder, "cpp_holder", [](void *p) {
                  delete static_cast<std::shared_ptr<void> *>(p);
                });
          }

          cls.attr("_instance") = self;
          return self;
        });

    class_dict["__init__"] = py::cpp_function([](py::args, py::kwargs) {});

  } else {
    class_dict["__new__"] = py::cpp_function(
        [typeInfo](py::object cls, py::args args, py::kwargs kwargs) {
          std::vector<PhVariant> variants =
              buildConstructorArguments(typeInfo, args, kwargs);

          PhCreateResult createResult = typeInfo->tryCreate(variants);
          if (!createResult.success) {
            throw std::runtime_error(createResult.diagnostic);
          }

          py::object self = py::reinterpret_steal<py::object>(
              PyType_GenericNew(reinterpret_cast<PyTypeObject *>(cls.ptr()),
                                py::tuple().ptr(), py::dict().ptr()));

          auto shared = createResult.value.getObjectRef();
          if (shared) {
            self.attr("_cpp_ptr") = py::capsule(shared.get(), "cpp_ptr");
            self.attr("_cpp_type") = py::str(typeInfo->getName());
            auto *holder = new std::shared_ptr<void>(shared);
            self.attr("_cpp_holder") =
                py::capsule(holder, "cpp_holder", [](void *p) {
                  delete static_cast<std::shared_ptr<void> *>(p);
                });
          }

          return self;
        });

    class_dict["__init__"] = py::cpp_function([](py::args, py::kwargs) {});
  }

  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    const PhPropertyInfo *propInfo = typeInfo->getPropertyAt(i);
    if (!propInfo)
      continue;

    // The Python spelling. Types, enum values and module constants keep
    // theirs -- PI would become `pi` and an enum value unrecognisable.
    const std::string prop_name =
        PhScriptNaming::snakeCase(propInfo->getName());

    auto getter =
        py::cpp_function([typeInfo, propInfo](py::object self) -> py::object {
          if (!py::hasattr(self, "_cpp_ptr")) {
            throw std::runtime_error("Missing C++ instance for property '" +
                                     propInfo->getName() + "'");
          }
          return readProperty(self, cppObjectPointer(self, typeInfo), typeInfo,
                              *propInfo);
        });

    if (!propInfo->isReadOnly() && propInfo->getSetter()) {
      auto setter = py::cpp_function(
          [typeInfo, propInfo](py::object self, py::object value) {
            if (!py::hasattr(self, "_cpp_ptr")) {
              throw std::runtime_error("Missing C++ instance for property '" +
                                       propInfo->getName() + "'");
            }
            writeProperty(self, cppObjectPointer(self, typeInfo), typeInfo,
                          *propInfo, value);
          });

      py::object property_func =
          py::module_::import("builtins").attr("property");
      class_dict[prop_name.c_str()] = property_func(
          getter, setter, py::none(), py::str(propertyDoc(propInfo)));
    } else {
      py::object property_func =
          py::module_::import("builtins").attr("property");
      class_dict[prop_name.c_str()] = property_func(
          getter, py::none(), py::none(), py::str(propertyDoc(propInfo)));
    }
  }

  py::dict propertyMagicGlobals;
  propertyMagicGlobals["__phantom_getitem_invoke"] = py::cpp_function(
      [typeInfo](py::object self, const std::string &name) -> py::object {
        return getReflectedProperty(typeInfo, self, name);
      });
  propertyMagicGlobals["__phantom_setitem_invoke"] = py::cpp_function(
      [typeInfo](py::object self, const std::string &name, py::object value) {
        setReflectedProperty(typeInfo, self, name, value);
      });
  propertyMagicGlobals["__phantom_contains_invoke"] = py::cpp_function(
      [typeInfo](py::object self, const std::string &name) -> bool {
        return hasReflectedProperty(typeInfo, self, name);
      });
  py::exec("def __phantom_getitem(self, name):\n"
           "    return __phantom_getitem_invoke(self, name)\n"
           "def __phantom_setitem(self, name, value):\n"
           "    return __phantom_setitem_invoke(self, name, value)\n"
           "def __phantom_contains(self, name):\n"
           "    return __phantom_contains_invoke(self, name)\n",
           propertyMagicGlobals);
  class_dict["__getitem__"] = propertyMagicGlobals["__phantom_getitem"];
  class_dict["__setitem__"] = propertyMagicGlobals["__phantom_setitem"];
  class_dict["__contains__"] = propertyMagicGlobals["__phantom_contains"];

  py::dict genericReflectionGlobals;
  genericReflectionGlobals["__phantom_get_property_invoke"] = py::cpp_function(
      [typeInfo](py::object self, const std::string &name) -> py::object {
        return getReflectedProperty(typeInfo, self, name);
      });
  genericReflectionGlobals["__phantom_set_property_invoke"] = py::cpp_function(
      [typeInfo](py::object self, const std::string &name, py::object value) {
        setReflectedProperty(typeInfo, self, name, value);
      });
  genericReflectionGlobals["__phantom_has_property_invoke"] = py::cpp_function(
      [typeInfo](py::object self, const std::string &name) -> bool {
        return hasReflectedProperty(typeInfo, self, name);
      });
  genericReflectionGlobals["__phantom_call_invoke"] = py::cpp_function(
      [typeInfo](py::object self, const std::string &name, py::args args,
                 py::kwargs kwargs) -> py::object {
        return callReflectedObjectMethod(typeInfo, self, name, args, kwargs);
      });
  genericReflectionGlobals["__phantom_has_method_invoke"] = py::cpp_function(
      [typeInfo](py::object self, const std::string &name) -> bool {
        return hasReflectedMethod(typeInfo, self, name);
      });
  genericReflectionGlobals["__phantom_property_names_invoke"] =
      py::cpp_function([typeInfo](py::object self) -> py::list {
        return reflectedPropertyNames(reflectedObjectType(typeInfo, self));
      });
  genericReflectionGlobals["__phantom_method_names_invoke"] =
      py::cpp_function([typeInfo](py::object self) -> py::list {
        return reflectedMethodNames(reflectedObjectType(typeInfo, self));
      });
  py::exec("def __phantom_get_property(self, name):\n"
           "    return __phantom_get_property_invoke(self, name)\n"
           "def __phantom_set_property(self, name, value):\n"
           "    return __phantom_set_property_invoke(self, name, value)\n"
           "def __phantom_has_property(self, name):\n"
           "    return __phantom_has_property_invoke(self, name)\n"
           "def __phantom_call(self, name, *args, **kwargs):\n"
           "    return __phantom_call_invoke(self, name, *args, **kwargs)\n"
           "def __phantom_has_method(self, name):\n"
           "    return __phantom_has_method_invoke(self, name)\n"
           "def __phantom_property_names(self):\n"
           "    return __phantom_property_names_invoke(self)\n"
           "def __phantom_method_names(self):\n"
           "    return __phantom_method_names_invoke(self)\n",
           genericReflectionGlobals);
  class_dict["get_property"] =
      genericReflectionGlobals["__phantom_get_property"];
  class_dict["set_property"] =
      genericReflectionGlobals["__phantom_set_property"];
  class_dict["has_property"] =
      genericReflectionGlobals["__phantom_has_property"];
  class_dict["call"] = genericReflectionGlobals["__phantom_call"];
  class_dict["has_method"] = genericReflectionGlobals["__phantom_has_method"];
  // Properties, not methods: these shadow the reflected `propertyNames` and
  // `methodNames`, which are declared with readonly_property, and a member
  // that answers to the same name has to answer in the same shape. They exist
  // at all because they take the name a script wrote -- `type_name` -- where
  // the reflected pair look up the engine's own spelling.
  py::object property_func = py::module_::import("builtins").attr("property");
  class_dict["property_names"] =
      property_func(genericReflectionGlobals["__phantom_property_names"]);
  class_dict["method_names"] =
      property_func(genericReflectionGlobals["__phantom_method_names"]);

  for (size_t i = 0; i < typeInfo->getMethodCount(); ++i) {
    const PhMethodInfo *methodInfo = typeInfo->getMethodAt(i);
    if (!methodInfo)
      continue;

    if (methodInfo->isStatic()) {
      auto method = py::cpp_function(
          [methodInfo](py::args args, py::kwargs kwargs) -> py::object {
            std::vector<PhVariant> variants =
                buildMethodArguments(methodInfo, args, kwargs);
            return callReflectedMethod(methodInfo, nullptr, variants);
          });
      try {
        method.attr("__doc__") = methodDoc(methodInfo, false);
        method.attr("__text_signature__") =
            textSignature(methodInfo->getParameters(), false);
      } catch (const std::exception &) {
      }

      py::object staticmethod_func =
          py::module_::import("builtins").attr("staticmethod");
      class_dict[PhScriptNaming::snakeCase(methodInfo->getName()).c_str()] =
          staticmethod_func(method);
    } else {
      py::dict methodGlobals;
      methodGlobals["__phantom_invoke"] = py::cpp_function(
          [typeInfo, methodInfo](py::object self, py::args args,
                                 py::kwargs kwargs) -> py::object {
            if (!py::hasattr(self, "_cpp_ptr")) {
              throw std::runtime_error("Missing C++ instance for method '" +
                                       methodInfo->getName() + "'");
            }
            void *ptr = cppObjectPointer(self, typeInfo);

            std::vector<PhVariant> variants =
                buildMethodArguments(methodInfo, args, kwargs);

            return callReflectedMethod(methodInfo, ptr, variants, ptr, typeInfo,
                                       scriptHandleOf(self).get());
          });
      py::exec("def __phantom_method(self, *args, **kwargs):\n"
               "    return __phantom_invoke(self, *args, **kwargs)\n",
               methodGlobals);

      py::object method = methodGlobals["__phantom_method"];
      method.attr("__name__") = py::str(methodInfo->getName());
      method.attr("__qualname__") =
          py::str(typeInfo->getName() + "." + methodInfo->getName());
      method.attr("__doc__") = methodDoc(methodInfo, true);
      method.attr("__text_signature__") =
          textSignature(methodInfo->getParameters(), true);
      class_dict[PhScriptNaming::snakeCase(methodInfo->getName()).c_str()] =
          method;
    }
  }

  // Signals, as `obj.opened.connect(f)` -> id and `obj.opened.disconnect(id)`.
  // The callback is given a copy of the event, on whichever thread told it.
  for (size_t i = 0; i < typeInfo->getSignalCount(); ++i) {
    const PhSignalInfo *signalInfo = typeInfo->getSignalAt(i);
    if (!signalInfo)
      continue;
    auto getter = py::cpp_function([typeInfo,
                                    signalInfo](py::object self) -> py::object {
      py::object bound = py::module_::import("types").attr("SimpleNamespace")();
      bound.attr("connect") =
          py::cpp_function([typeInfo, signalInfo, self](py::object callable) {
            return connectScriptSignal(typeInfo, signalInfo, self,
                                       std::move(callable));
          });
      bound.attr("disconnect") =
          py::cpp_function([typeInfo, signalInfo, self](uint64_t id) {
            disconnectScriptSignal(typeInfo, signalInfo, self, id);
          });
      return bound;
    });
    class_dict[PhScriptNaming::snakeCase(signalInfo->getName()).c_str()] =
        py::module_::import("builtins")
            .attr("property")(
                getter, py::none(), py::none(),
                py::str("Signal: connect(callback) -> id, disconnect(id). The "
                        "callback gets a " +
                        reflectedTypeName(signalInfo->getEventTypeId()) + "."));
  }

  py::object metaclass = py::module_::import("builtins").attr("type");
  py::object cls = metaclass(spelled.c_str(), py::tuple(bases), class_dict);
  // The engine's own name, on the class rather than derived from it: the script
  // domain asks a base class what it is, and reading a prefix back off a name
  // would be the same rule written a second time.
  cls.attr("_cpp_type") = py::str(typeInfo->getName());

  // Its module and nowhere else. An alias at the root would give every type two
  // spellings, and two spellings is two things to keep true: a script says
  // where a name came from, the same way `using PhantomEngine.Scene3d;` does on
  // the C# side.
  target.attr(spelled.c_str()) = cls;

  return cls;
}

static void definePhantomEngineModule(py::module_ &m);

// Made here rather than with PYBIND11_EMBEDDED_MODULE: that adds an entry to
// PyImport_Inittab, which Py_Finalize keeps. Once this plugin is unmapped the
// entry points into freed memory, and the next Py_Initialize in the process (an
// engine started again) reads its name and crashes.
void PhPythonBindings::initializeModule() {
  static PyModuleDef definition;
  try {
    py::module_ module = py::module_::create_extension_module(
        "PhantomEngine", nullptr, &definition);
    definePhantomEngineModule(module);
    py::module_::import("sys").attr("modules")["PhantomEngine"] = module;
  } catch (const std::exception &error) {
    PH_LOG_ERROR("Python: the PhantomEngine module: {}", error.what());
  }
}

// Send print() to the engine log instead of the process stdout.
//
// Without this a script's output only exists in the terminal the editor was
// launched from -- which for a GUI build is nowhere at all. The console's own
// capture still swaps these out while it runs a statement, so what the user
// typed is answered in the console rather than the log.
void PhPythonBindings::flushOutput() { g_output.flush(); }

void PhPythonBindings::installOutputStreams() {
  try {
    py::module_ engine = py::module_::import("PhantomEngine");
    engine.def("phantom_write_output", [](int stream, const std::string &text) {
      g_output.write(stream == 1 ? PhScriptOutput::Stream::Error
                                 : PhScriptOutput::Stream::Out,
                     text);
    });
    engine.def("phantom_flush_output", [] { g_output.flush(); });

    // A file-like object is what sys.stdout has to be; anything a library does
    // with it beyond write/flush (isatty, encoding) has to answer too.
    py::exec(R"(
import sys
import PhantomEngine


class _PhantomScriptStream:
    def __init__(self, stream):
        self._stream = stream
        self.encoding = "utf-8"
        self.errors = "replace"

    def write(self, text):
        PhantomEngine.phantom_write_output(self._stream, text)
        return len(text)

    def writelines(self, lines):
        for line in lines:
            self.write(line)

    def flush(self):
        PhantomEngine.phantom_flush_output()

    def isatty(self):
        return False

    def readable(self):
        return False

    def writable(self):
        return True

    def seekable(self):
        return False


sys.stdout = _PhantomScriptStream(0)
sys.stderr = _PhantomScriptStream(1)
)");
  } catch (const std::exception &e) {
    // Not fatal: scripts still run, their output just stays where it was.
    PH_LOG_WARN("Python output is not routed to the log: {}", e.what());
  }
}

void PhPythonBindings::bindAllTypes(py::module_ &m) {
  std::unordered_set<PhTypeInfo *> processed;

  for (auto *enumInfo : PhTypeRegistry::getAllEnums()) {
    if (!enumInfo || enumInfo->isInnerEnum())
      continue;
    // An enum's module is recorded on its type entry (PhEnum::module() calls
    // addType), so the same lookup places it.
    py::module_ target =
        moduleFor(PhTypeRegistry::getTypeByName(enumInfo->getName()), m);
    PhPythonBindings::bindEnum(enumInfo, target);
  }

  for (auto *typeInfo : PhTypeRegistry::getAllTypes()) {
    // Primitives map to Python builtins; binding them would shadow int / float
    // / str inside the module.
    if (typeInfo && typeInfo->getKind() == PhTypeKind::Primitive)
      continue;
    try {
      bindType(typeInfo, m, processed);
    } catch (const std::exception &) {
    }
  }
}

// Projects reflected modules onto Python submodules: a type declared in Scene3d
// is PhantomEngine.Scene3d.PhComponent3d, a constant in Math is
// PhantomEngine.Math.PI, a free function PhantomEngine.Math.deg2rad(x).
//
// A type lives in its module and nowhere else -- no flat PhantomEngine.X --
// so a script always says where a name came from, and a module name can never
// be shadowed by a type of the same name. Module names carry no vendor prefix,
// so the PhantomEngine module is the only namespace this layer adds. Free
// functions are static PhMethodInfo, so the existing method-call path handles
// them unchanged.
void PhPythonBindings::bindAllModules(py::module_ &m) {
  std::vector<PhModuleInfo *> modules = PhTypeRegistry::getAllModules();
  // Parents before children, so a submodule always has somewhere to attach.
  std::ranges::sort(modules, {},
                    [](PhModuleInfo *module) { return module->getName(); });

  std::unordered_map<std::string, py::module_> bound;
  for (PhModuleInfo *module : modules) {
    if (!module || module->getName().empty())
      continue;

    const std::string &path = module->getName();

    py::module_ parent = m;
    if (const size_t dot = path.rfind('.'); dot != std::string::npos) {
      auto it = bound.find(path.substr(0, dot));
      if (it == bound.end())
        continue;
      parent = it->second;
    }

    const std::string shortName = path.substr(path.rfind('.') + 1);
    py::module_ target = parent.def_submodule(shortName.c_str());
    bound.emplace(path, target);
    // Where bindType will put this module's types. Built first, because a type
    // has nowhere to go until its module exists.
    g_moduleObjects.insert_or_assign(path, target);

    for (const PhConstantInfo &constant : module->getConstants()) {
      target.attr(constant.getName().c_str()) =
          PhPythonBindings::toPyObject(constant.getValue());
    }

    for (const PhMethodInfo &function : module->getFunctions()) {
      const PhMethodInfo *info = module->getFunction(function.getName());
      target.def(
          PhScriptNaming::snakeCase(function.getName()).c_str(),
          [info](py::args args, py::kwargs kwargs) -> py::object {
            return callReflectedMethod(
                info, nullptr, buildMethodArguments(info, args, kwargs));
          },
          methodDoc(info, false).c_str());
    }
  }
}

static void definePhantomEngineModule(py::module_ &m) {
  m.doc() = "PhantomStudio Engine Python bindings";

  // An engine object a script kept past its end: Python's own word for a
  // reference whose referent is gone.
  py::register_exception_translator([](std::exception_ptr error) {
    try {
      if (error)
        std::rethrow_exception(error);
    } catch (const PhObjectGoneError &gone) {
      PyErr_SetString(PyExc_ReferenceError, gone.what());
    }
  });

  // Modules first: a type is bound into its own module, which has to exist by
  // then.
  try {
    PhPythonBindings::bindAllModules(m);
  } catch (const std::exception &) {
  }

  try {
    PhPythonBindings::bindAllTypes(m);
  } catch (const std::exception &) {
  }

  // Declares an exported member with editor hints:
  //
  //     speed: float = export(90.0, min=0.0, max=180.0, widget="slider")
  //
  // At runtime it is the identity on its first argument, so the class attribute
  // ends up being the value and nothing about the object changes. The hints are
  // read from the syntax tree, not from calling this -- describing a script
  // still runs none of it.
  m.def(
      "export",
      [](const py::args &args, const py::kwargs &) -> py::object {
        return args.empty() ? py::none()
                            : py::reinterpret_borrow<py::object>(args[0]);
      },
      "Declare an exported member with editor hints.");

  // Declares a pin on a node the graph evaluates:
  //
  //     a: float = input_port(0.0)
  //     sum: float = output_port()
  //     trigger: PhExec = input_port()
  //
  // The same identity trick as export(), for the same reason: the member is an
  // ordinary attribute, and the graph moves values through it around process().
  // Which pins exist is read from the syntax tree.
  const auto declarePort = [](const py::args &args,
                              const py::kwargs &) -> py::object {
    return args.empty() ? py::none()
                        : py::reinterpret_borrow<py::object>(args[0]);
  };
  m.def("input_port", declarePort,
        "Declare an input pin, with the value an unconnected one reads as.");
  m.def("output_port", declarePort, "Declare an output pin.");

  // What an exec pin is annotated with. It carries no value -- it says when to
  // run, not what to run on -- so there is nothing for the class to hold and
  // nothing for this to be but a name.
  //
  // In SceneGraph rather than at the root, because it is a *type* and types
  // live in the module they belong to. Only a graph node has pins, and the
  // root is for the verbs a script declares itself with (export, input_port)
  // plus the modules themselves.
  if (const auto it = g_moduleObjects.find("SceneGraph");
      it != g_moduleObjects.end())
    py::class_<PhScriptExec>(it->second, "PhExec");

  m.def("list_modules", []() {
    std::vector<std::string> names;
    for (PhModuleInfo *module : PhTypeRegistry::getAllModules())
      if (module && !module->getName().empty())
        names.push_back(module->getName());
    std::ranges::sort(names);
    return names;
  });

  m.def("list_types", &filteredTypeNames, py::arg("base") = py::none(),
        py::arg("constructible_only") = false,
        py::arg("include_abstract") = true, py::arg("include_enums") = true);

  m.def("has_type", [](const std::string &name) {
    return PhTypeRegistry::getTypeByName(name) != nullptr;
  });

  m.def("create_object", &createReflectedObject);

  m.def("create_object_with_properties",
        [](const std::string &name, py::dict properties, py::args args,
           py::kwargs kwargs) -> py::object {
          py::object object = createReflectedObject(name, args, kwargs);
          for (const auto &[key, value] : properties) {
            setReflectedProperty(nullptr, object,
                                 py::str(key).cast<std::string>(),
                                 value.cast<py::object>());
          }
          return object;
        });

  m.def("describe_type", [](const std::string &name) {
    auto *typeInfo = PhTypeRegistry::getTypeByName(name);
    if (!typeInfo)
      throw std::runtime_error("Unknown reflected type '" + name + "'");
    return describeTypeInfo(typeInfo);
  });

  m.def("describe_object", [](py::object object) {
    auto *typeInfo = pythonObjectType(object);
    if (!typeInfo)
      throw std::runtime_error("Object is not a reflected Phantom type");
    return describeTypeInfo(typeInfo);
  });

  m.def("get_property", [](py::object object, const std::string &name) {
    return getReflectedProperty(nullptr, object, name);
  });

  m.def("set_property",
        [](py::object object, const std::string &name, py::object value) {
          setReflectedProperty(nullptr, object, name, value);
        });

  m.def("get_properties", [](py::object object) {
    auto *typeInfo = pythonObjectType(object);
    if (!typeInfo)
      throw std::runtime_error("Object is not a reflected Phantom type");

    py::dict result;
    for (const auto &item : reflectedPropertyNames(typeInfo)) {
      const std::string name = py::str(item).cast<std::string>();
      result[py::str(name)] = getReflectedProperty(typeInfo, object, name);
    }
    return result;
  });

  m.def("get_properties", [](py::object object, py::object names) {
    auto *typeInfo = pythonObjectType(object);
    if (!typeInfo)
      throw std::runtime_error("Object is not a reflected Phantom type");
    if (!py::isinstance<py::list>(names) && !py::isinstance<py::tuple>(names))
      throw std::runtime_error("Property names must be a list or tuple");

    py::dict result;
    py::sequence sequence = names.cast<py::sequence>();
    for (const auto &item : sequence) {
      const std::string name = py::str(item).cast<std::string>();
      result[py::str(name)] = getReflectedProperty(typeInfo, object, name);
    }
    return result;
  });

  m.def("set_properties", [](py::object object, py::dict values) {
    for (const auto &[key, value] : values) {
      setReflectedProperty(nullptr, object, py::str(key).cast<std::string>(),
                           value.cast<py::object>());
    }
  });

  m.def("has_property", [](py::object object, const std::string &name) {
    return hasReflectedProperty(nullptr, object, name);
  });

  m.def("call_method", [](py::object object, const std::string &name,
                          py::args args, py::kwargs kwargs) {
    return callReflectedObjectMethod(nullptr, object, name, args, kwargs);
  });

  m.def("has_method", [](py::object object, const std::string &name) {
    return hasReflectedMethod(nullptr, object, name);
  });

  m.def("property_names", [](py::object target) {
    auto *typeInfo = typeInfoFromPythonSpecifier(target);
    if (!typeInfo)
      throw std::runtime_error("Target is not a reflected Phantom type");
    return reflectedPropertyNames(typeInfo);
  });

  m.def("method_names", [](py::object target) {
    auto *typeInfo = typeInfoFromPythonSpecifier(target);
    if (!typeInfo)
      throw std::runtime_error("Target is not a reflected Phantom type");
    return reflectedMethodNames(typeInfo);
  });

  m.def("describe_property", [](py::object target, const std::string &name) {
    auto *typeInfo = typeInfoFromPythonSpecifier(target);
    if (!typeInfo)
      throw std::runtime_error("Target is not a reflected Phantom type");
    PhTypeInfo *declaringType = nullptr;
    const PhPropertyInfo *propertyInfo =
        findPropertyInfo(typeInfo, name, &declaringType);
    if (!propertyInfo)
      throw std::runtime_error("Type '" + typeInfo->getName() +
                               "' has no property '" + name + "'");
    return describeProperty(propertyInfo, declaringType);
  });

  m.def("describe_method", [](py::object target, const std::string &name) {
    auto *typeInfo = typeInfoFromPythonSpecifier(target);
    if (!typeInfo)
      throw std::runtime_error("Target is not a reflected Phantom type");
    PhTypeInfo *declaringType = nullptr;
    const PhMethodInfo *methodInfo =
        findMethodInfo(typeInfo, name, &declaringType);
    if (!methodInfo)
      throw std::runtime_error("Type '" + typeInfo->getName() +
                               "' has no method '" + name + "'");
    return describeMethod(methodInfo, declaringType);
  });

  m.def("list_enums", []() { return sortedEnumNames(); });

  m.def("has_enum", [](const std::string &name) {
    return PhTypeRegistry::getEnumInfoByName(name) != nullptr;
  });

  m.def("describe_enum", [](const std::string &name) {
    auto *enumInfo = PhTypeRegistry::getEnumInfoByName(name);
    if (!enumInfo)
      throw std::runtime_error("Unknown reflected enum '" + name + "'");
    return describeEnumInfo(enumInfo);
  });
}
