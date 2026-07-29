#include "PhPythonDomain.hpp"
#include "PhPythonBindings.hpp"

#include <PhLog.hpp>
#include <PhObject.hpp>
#include <PhScriptInstance.hpp>
#include <PhTypeRegistry.hpp>

#include <pybind11/embed.h>
#include <pybind11/pybind11.h>

#include <filesystem>
#include <map>
#include <vector>

namespace py = pybind11;

namespace {

// A user class is "scriptable" when some class in its MRO is one of the
// generated engine classes. Those carry the reflected type's own name, so the
// declared base falls out of the walk.
std::string engineBaseOf(const py::object &cls) {
  py::object mro = cls.attr("__mro__");
  for (const py::handle &entry : mro) {
    if (entry.ptr() == cls.ptr())
      continue;
    if (!py::hasattr(entry, "__name__"))
      continue;
    const std::string name = entry.attr("__name__").cast<std::string>();
    if (PhTypeRegistry::getTypeByName(name))
      return name;
  }
  return {};
}

// The reflected type of an exported member, taken from its default value.
// Requiring a default is deliberate: it is what the property panel shows before
// the object runs, and what serialization diffs against.
PhTypeInfo *typeOfDefault(const py::object &value) {
  if (py::isinstance<py::bool_>(value))
    return PhTypeRegistry::getType<bool>();
  if (py::isinstance<py::int_>(value))
    return PhTypeRegistry::getType<int64_t>();
  if (py::isinstance<py::float_>(value))
    return PhTypeRegistry::getType<double>();
  if (py::isinstance<py::str>(value))
    return PhTypeRegistry::getType<std::string>();
  return nullptr;
}

bool isExportedName(const std::string &name) {
  return !name.empty() && name.front() != '_';
}

PhScriptClass describeClass(const std::string &name, const py::object &cls,
                            const std::string &moduleId,
                            const std::string &baseName) {
  PhScriptClass described;
  described.name = name;
  described.moduleId = moduleId;
  described.baseTypeName = baseName;

  py::dict members = cls.attr("__dict__").cast<py::dict>();
  for (const auto &[keyHandle, valueHandle] : members) {
    const std::string key = py::str(keyHandle).cast<std::string>();
    if (!isExportedName(key))
      continue;

    py::object value = py::reinterpret_borrow<py::object>(valueHandle);
    if (py::isinstance<py::function>(value) ||
        py::hasattr(value, "__call__")) {
      PhScriptMethod method;
      method.name = key;
      const py::object code = py::getattr(value, "__code__", py::none());
      if (!code.is_none() && py::hasattr(code, "co_argcount")) {
        const int argc = code.attr("co_argcount").cast<int>();
        method.parameterCount = argc > 0 ? size_t(argc - 1) : 0; // drop self
      }
      described.methods.push_back(method);
      continue;
    }

    PhTypeInfo *type = typeOfDefault(value);
    if (!type)
      continue; // not a kind the editor can show; left as plain Python state

    PhScriptProperty property;
    property.name = key;
    property.type = type;
    property.defaultValue = PhPythonBindings::toPhVariant(value);
    described.properties.push_back(property);
  }
  return described;
}

// Instance backed by a live Python object. Exported members are ordinary
// attributes, so reading one is an attribute lookup and nothing more.
class PhPythonInstance : public PhScriptInstance {
public:
  PhPythonInstance(py::object self, std::vector<std::string> exported)
      : _self(std::move(self)), _exported(std::move(exported)) {}

  ~PhPythonInstance() override {
    py::gil_scoped_acquire gil;
    _self = py::object();
  }

  bool hasMember(std::string_view name) const override {
    py::gil_scoped_acquire gil;
    return py::hasattr(_self, std::string(name).c_str());
  }

  PhVariant get(std::string_view name) const override {
    py::gil_scoped_acquire gil;
    const std::string key(name);
    if (!py::hasattr(_self, key.c_str()))
      return {};
    try {
      return PhPythonBindings::toPhVariant(_self.attr(key.c_str()));
    } catch (const std::exception &e) {
      PH_LOG_ERROR("Script get '{}' failed: {}", key, e.what());
      return {};
    }
  }

  bool set(std::string_view name, const PhVariant &value) override {
    py::gil_scoped_acquire gil;
    try {
      _self.attr(std::string(name).c_str()) =
          PhPythonBindings::toPyObject(value);
      return true;
    } catch (const std::exception &e) {
      PH_LOG_ERROR("Script set '{}' failed: {}", std::string(name), e.what());
      return false;
    }
  }

  PhVariant call(std::string_view name,
                 std::span<const PhVariant> args) override {
    py::gil_scoped_acquire gil;
    const std::string key(name);
    if (!py::hasattr(_self, key.c_str()))
      return {};
    try {
      py::tuple arguments(args.size());
      for (size_t i = 0; i < args.size(); ++i)
        arguments[i] = PhPythonBindings::toPyObject(args[i]);
      return PhPythonBindings::toPhVariant(
          _self.attr(key.c_str())(*arguments));
    } catch (const std::exception &e) {
      // A throwing hook must not take the frame down with it.
      PH_LOG_ERROR("Script call '{}' failed: {}", key, e.what());
      return {};
    }
  }

  std::vector<StateEntry> captureState() const override {
    std::vector<StateEntry> state;
    state.reserve(_exported.size());
    for (const std::string &name : _exported)
      state.emplace_back(name, get(name));
    return state;
  }

  void restoreState(std::span<const StateEntry> state) override {
    for (const auto &[name, value] : state)
      set(name, value);
  }

private:
  py::object _self;
  std::vector<std::string> _exported;
};

struct Module {
  py::object globals;
  std::vector<PhScriptClass> classes;
};

} // namespace

struct PhPythonDomain::Impl {
  std::map<std::string, Module> modules;
  // className -> the Python class object, for instantiate().
  std::map<std::string, py::object> classes;
  // moduleId -> the name it is importable as, so unloading can retract it.
  std::map<std::string, std::string> moduleImportNames;
  bool finderInstalled = false;
  std::string name = "python";
};

PhPythonDomain::PhPythonDomain() : _impl(std::make_unique<Impl>()) {}

PhPythonDomain::~PhPythonDomain() {
  py::gil_scoped_acquire gil;
  _impl->classes.clear();
  _impl->modules.clear();
}

const std::string &PhPythonDomain::languageName() const { return _impl->name; }

// Import name for a module, derived from where its asset lives: the folder
// tree the user sees is the package path they type.
static std::string importNameFor(const PhScriptModuleSource &source) {
  if (source.path.empty())
    return {};
  std::filesystem::path path(source.path);
  std::string name = path.stem().string();
  return name;
}

PhScriptModuleResult
PhPythonDomain::loadModule(const PhScriptModuleSource &source) {
  py::gil_scoped_acquire gil;

  py::dict globals;
  globals["__name__"] = source.id;
  globals["__file__"] = source.path;
  globals["__builtins__"] = py::module_::import("builtins");

  // Published before executing, so a module that imports a sibling which
  // imports it back finds a partially built module instead of looping.
  const std::string importName = importNameFor(source);
  installFinder();
  py::object moduleObject;
  if (!importName.empty()) {
    moduleObject = py::module_::import("types").attr("ModuleType")(importName);
    moduleObject.attr("__dict__").attr("update")(globals);
    py::module_::import("sys").attr("modules")[py::str(importName)] =
        moduleObject;
  }

  try {
    py::exec(source.code, globals);
  } catch (const std::exception &e) {
    if (!importName.empty())
      py::module_::import("sys").attr("modules").attr("pop")(
          py::str(importName), py::none());
    // The previously loaded module stays; a typo must not take a scene down.
    return PhScriptModuleResult::fail(e.what());
  }

  // The executed namespace is what importers see.
  if (moduleObject)
    moduleObject.attr("__dict__").attr("update")(globals);

  std::vector<PhScriptClass> classes;
  std::map<std::string, py::object> classObjects;
  for (const auto &[keyHandle, valueHandle] : globals) {
    const std::string key = py::str(keyHandle).cast<std::string>();
    py::object value = py::reinterpret_borrow<py::object>(valueHandle);
    if (!py::isinstance<py::type>(value))
      continue;
    // Only classes defined here, not ones imported from another module.
    if (py::hasattr(value, "__module__") &&
        value.attr("__module__").cast<std::string>() != source.id)
      continue;

    const std::string baseName = engineBaseOf(value);
    if (baseName.empty())
      continue;

    classes.push_back(describeClass(key, value, source.id, baseName));
    classObjects.emplace(key, value);
  }

  // Replace wholesale: classes that vanished from the source go with it.
  for (const PhScriptClass &cls : classesOf(source.id))
    _impl->classes.erase(cls.name);
  for (auto &[name, object] : classObjects)
    _impl->classes[name] = object;

  _impl->modules[source.id] = Module{globals, classes};
  if (!importName.empty())
    _impl->moduleImportNames[source.id] = importName;
  return PhScriptModuleResult::ok(source.id, classes);
}

bool PhPythonDomain::unloadModule(const std::string &moduleId) {
  py::gil_scoped_acquire gil;
  auto it = _impl->modules.find(moduleId);
  if (it == _impl->modules.end())
    return false;
  for (const PhScriptClass &cls : it->second.classes)
    _impl->classes.erase(cls.name);
  if (auto name = _impl->moduleImportNames.find(moduleId);
      name != _impl->moduleImportNames.end()) {
    py::module_::import("sys").attr("modules").attr("pop")(
        py::str(name->second), py::none());
    _impl->moduleImportNames.erase(name);
  }
  _impl->modules.erase(it);
  return true;
}

// An import Python cannot satisfy is offered to the resolver, which reaches the
// project's script assets. That is what lets one script asset import another
// without either of them being on sys.path.
void PhPythonDomain::installFinder() {
  if (_impl->finderInstalled)
    return;
  _impl->finderInstalled = true;

  py::dict globals;
  globals["phantom_load_script_module"] = py::cpp_function(
      [this](const std::string &name) -> py::object {
        auto source = resolveModule(name);
        if (!source)
          return py::none();
        // Loading registers it in sys.modules; hand that back to the import.
        const PhScriptModuleResult result = loadModule(*source);
        if (!result.success) {
          PH_LOG_ERROR("Script import '{}' failed: {}", name,
                       result.diagnostic);
          return py::none();
        }
        return py::module_::import("sys").attr("modules").attr("get")(
            py::str(name), py::none());
      });

  py::exec(R"PY(
import sys
import importlib.util

class _PhantomScriptLoader:
    # The module is already built and registered by the time the loader runs;
    # importlib just needs to be handed it.
    def create_module(self, spec):
        return sys.modules.get(spec.name)

    def exec_module(self, module):
        pass

class _PhantomScriptFinder:
    def find_spec(self, name, path=None, target=None):
        if name in sys.modules:
            return None
        module = phantom_load_script_module(name)
        if module is None:
            return None
        return importlib.util.spec_from_loader(name, _PhantomScriptLoader())

if not any(type(f).__name__ == "_PhantomScriptFinder" for f in sys.meta_path):
    sys.meta_path.insert(0, _PhantomScriptFinder())
)PY",
           globals);
}

std::vector<std::string> PhPythonDomain::moduleIds() const {
  std::vector<std::string> ids;
  ids.reserve(_impl->modules.size());
  for (const auto &[id, module] : _impl->modules)
    ids.push_back(id);
  return ids;
}

std::vector<PhScriptClass>
PhPythonDomain::classesOf(const std::string &moduleId) const {
  auto it = _impl->modules.find(moduleId);
  return it == _impl->modules.end() ? std::vector<PhScriptClass>{}
                                    : it->second.classes;
}

std::unique_ptr<PhScriptInstance>
PhPythonDomain::instantiate(const std::string &className, PhObject *host) {
  if (!host)
    return nullptr;

  py::gil_scoped_acquire gil;
  auto it = _impl->classes.find(className);
  if (it == _impl->classes.end())
    return nullptr;

  const PhScriptClass *described = nullptr;
  for (const auto &[id, module] : _impl->modules)
    for (const PhScriptClass &cls : module.classes)
      if (cls.name == className)
        described = &cls;
  if (!described)
    return nullptr;

  try {
    py::object cls = it->second;

    // Built without the generated __new__: that one would construct a second
    // C++ object, and this instance has to bind to the host that already
    // exists.
    py::object self = py::reinterpret_steal<py::object>(PyType_GenericNew(
        reinterpret_cast<PyTypeObject *>(cls.ptr()), nullptr, nullptr));
    self.attr("_cpp_ptr") = py::capsule(host, "cpp_ptr");
    // The host's own C++ type: attribute access for engine properties resolves
    // through it, while the script's own members stay plain Python attributes.
    self.attr("_cpp_type") = py::str(described->baseTypeName);

    // Exported members start at their declared defaults, per instance -- class
    // attributes would be shared by every object of the class.
    std::vector<std::string> exported;
    exported.reserve(described->properties.size());
    for (const PhScriptProperty &property : described->properties) {
      self.attr(property.name.c_str()) =
          PhPythonBindings::toPyObject(property.defaultValue);
      exported.push_back(property.name);
    }

    if (py::hasattr(self, "__init__"))
      self.attr("__init__")();

    return std::make_unique<PhPythonInstance>(std::move(self),
                                              std::move(exported));
  } catch (const std::exception &e) {
    PH_LOG_ERROR("Failed to instantiate script class {}: {}", className,
                 e.what());
    return nullptr;
  }
}

PhScriptResult PhPythonDomain::evaluate(const std::string &code,
                                        const PhScriptContext &context) {
  return PhPythonBindings::runStringWithContext(code, context);
}
