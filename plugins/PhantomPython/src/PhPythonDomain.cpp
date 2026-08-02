#include "PhPythonDomain.hpp"
#include "PhPythonBindings.hpp"
#include <PhScriptType.hpp>

#include <PhLog.hpp>
#include <PhObject.hpp>
#include <PhScriptInstance.hpp>
#include <PhTypeInfo.hpp>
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
    // What the engine calls it, which the binding puts on the class. Never its
    // Python name: a bound class is PhComponent3d and the type it stands for is
    // Component3d, and reading the prefix back off would be the naming rule
    // written a second time, in the one place that must not disagree with it.
    if (!py::hasattr(entry, "_cpp_type"))
      continue;
    const std::string name = entry.attr("_cpp_type").cast<std::string>();
    if (PhTypeRegistry::getTypeByName(name))
      return name;
  }
  return {};
}

// The engine's name for a class a script named. The binding spells every
// reflected type Ph<name>; a script writes what it sees.
std::string engineNameOf(const std::string &pythonName) {
  return pythonName.starts_with("Ph") ? pythonName.substr(2) : pythonName;
}

// An engine value written as the numbers that make it:
//
//     vec: PhVector2f = [1.0, 2.0]
//     vec: PhVector2f = PhVector2f(1.0, 2.0)
//
// Both arrive here as the type the script named and the literals it gave. A
// scalar never comes this way -- a float is a float and needs no annotation to
// say so -- so this is only asked when the literal cannot be a value on its
// own.
PhVariant valueOfDeclaredType(const std::string &declared,
                              const py::object &literal, PhTypeInfo *&type) {
  PhTypeInfo *engineType =
      PhTypeRegistry::getTypeByName(engineNameOf(declared));
  if (!engineType || engineType->getConstructorCount() == 0)
    return {};

  std::vector<PhVariant> arguments;
  if (py::isinstance<py::list>(literal) || py::isinstance<py::tuple>(literal))
    for (const py::handle &element : literal)
      arguments.push_back(PhPythonBindings::toPhVariant(
          py::reinterpret_borrow<py::object>(element)));
  else
    arguments.push_back(PhPythonBindings::toPhVariant(literal));

  PhVariant created = engineType->create(arguments);
  if (!created.isValid())
    return {};
  type = engineType;
  return created;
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

// The classes a script defines, read out of its syntax tree.
//
// `ast` is Python's own parser, so this understands exactly the language the
// interpreter does -- and parsing runs none of it. Only the shape the editor
// needs comes back: what the classes are called, what they extend, which
// members are exported and what methods exist.
py::object describerFunction() {
  static py::object describe;
  if (!describe.is_none() && describe)
    return describe;

  py::dict globals;
  globals["__builtins__"] = py::module_::import("builtins");
  py::exec(R"PY(
import ast


def _dotted_name(node):
    # Foo, PhEngine.Math.Foo -> Foo. Which module a name was imported from is
    # the script author's business; the engine knows the type by one name.
    if isinstance(node, ast.Name):
        return node.id
    if isinstance(node, ast.Attribute):
        return node.attr
    return None


def _is_export_call(node):
    # export(...), ph.export(...), PhEngine.export(...) -- the name is what
    # marks it, since the module it came from is a matter of taste.
    if not isinstance(node, ast.Call):
        return False
    if isinstance(node.func, ast.Name):
        return node.func.id == "export"
    if isinstance(node.func, ast.Attribute):
        return node.func.attr == "export"
    return False


def phantom_describe_script(code):
    classes = []
    for node in ast.parse(code).body:
        if not isinstance(node, ast.ClassDef):
            continue

        bases = []
        for base in node.bases:
            if isinstance(base, ast.Name):
                bases.append(base.id)
            elif isinstance(base, ast.Attribute):
                bases.append(base.attr)   # PhEngine.PhComponent3d -> PhComponent3d

        properties = []
        methods = []
        for item in node.body:
            if isinstance(item, (ast.FunctionDef, ast.AsyncFunctionDef)):
                if item.name.startswith("_"):
                    continue
                methods.append({
                    "name": item.name,
                    # self is the object, not a parameter the engine passes.
                    "parameterCount": max(0, len(item.args.args) - 1),
                })
                continue

            # An exported member is a class-level assignment with a value the
            # editor can show. A name that cannot be evaluated without running
            # anything is left as ordinary script state.
            targets = []
            declared = None
            if isinstance(item, ast.AnnAssign) and isinstance(item.target, ast.Name):
                targets = [item.target.id]
                # vec: PhVector2f = [1.0, 2.0] -- the annotation is what says
                # which engine type those numbers are. Nothing else could: a
                # list of two floats is a list of two floats.
                declared = _dotted_name(item.annotation)
            elif isinstance(item, ast.Assign):
                targets = [t.id for t in item.targets if isinstance(t, ast.Name)]
            if not targets or item.value is None:
                continue

            # export(90.0, min=0, max=180) says the same thing as a bare value,
            # plus what the editor should do with it. Read, never called: the
            # keywords are literals and the tree already holds them.
            value = item.value
            meta = {}
            explicit = _is_export_call(value)
            if explicit:
                if not value.args:
                    continue
                for keyword in value.keywords:
                    if keyword.arg is None:
                        continue
                    try:
                        meta[keyword.arg] = ast.literal_eval(keyword.value)
                    except Exception:
                        pass
                value = value.args[0]

            # PhVector2f(1.0, 2.0) says the type and the numbers in one go.
            # Read, never called: describing a script runs none of it, so the
            # arguments have to be literals and the name has to be the type.
            if isinstance(value, ast.Call):
                called = _dotted_name(value.func)
                try:
                    arguments = [ast.literal_eval(a) for a in value.args]
                except Exception:
                    continue
                if not called:
                    continue
                declared = called
                default = arguments
            else:
                try:
                    default = ast.literal_eval(value)
                except Exception:
                    continue
            for name in targets:
                # A leading underscore is Python for "mine", and it is how a
                # script keeps state the panel has no business showing. Saying
                # export() outright beats it: a member the author asked for by
                # name is not one to skip because of how it is spelled.
                if name.startswith("_") and not explicit:
                    continue
                properties.append({"name": name, "default": default,
                                   "type": declared or "", "meta": meta})

        classes.append({
            "name": node.name,
            "bases": bases,
            "properties": properties,
            "methods": methods,
        })
    return classes
)PY",
           globals);
  describe = globals["phantom_describe_script"];
  return describe;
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
      PhVariant result =
          PhPythonBindings::toPhVariant(_self.attr(key.c_str())(*arguments));
      // The script has finished speaking: an unfinished line is shown now
      // rather than waiting for a newline the next call might never write.
      PhPythonBindings::flushOutput();
      return result;
    } catch (const std::exception &e) {
      // A throwing hook must not take the frame down with it.
      PhPythonBindings::flushOutput();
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
  // Kept so the module can be executed later: describing it does not run it,
  // and by the time something needs it to run the caller only has an id.
  PhScriptModuleSource source;
  py::object globals; // null until executed
  std::vector<PhScriptClass> classes;
  bool executed = false;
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

// Turn the parsed shapes into what the engine understands. The base a script
// really extends may be reached through another class in the same file, so the
// chain is followed here rather than demanding the user name an engine base
// directly on every class.
std::vector<PhScriptClass>
PhPythonDomain::describeSource(const PhScriptModuleSource &source) {
  py::object described = describerFunction()(py::str(source.code));

  struct Parsed {
    std::vector<std::string> bases;
    PhScriptClass cls;
  };
  std::vector<Parsed> parsed;

  for (const auto &entryHandle : described) {
    py::dict entry =
        py::reinterpret_borrow<py::object>(entryHandle).cast<py::dict>();
    Parsed item;
    item.cls.name = entry["name"].cast<std::string>();
    item.cls.moduleId = source.id;

    for (const auto &baseHandle : entry["bases"])
      item.bases.push_back(py::str(baseHandle).cast<std::string>());

    for (const auto &propertyHandle : entry["properties"]) {
      py::dict member =
          py::reinterpret_borrow<py::object>(propertyHandle).cast<py::dict>();
      py::object value = member["default"];
      PhTypeInfo *type = typeOfDefault(value);
      PhVariant defaultValue =
          type ? PhPythonBindings::toPhVariant(value) : PhVariant();
      // Not a scalar, so the annotation is the only thing that can say what it
      // is. A member whose type nothing names is left as plain script state.
      if (!type && member.contains("type")) {
        const std::string declared = member["type"].cast<std::string>();
        if (declared.empty()) {
          // nothing to go on
        } else if (value.is_none()) {
          // obj: PhObject = None -- a reference, empty for now. There is
          // nothing to build: what the member holds is whatever the editor
          // points it at, and until then the honest value is no value.
          type = PhTypeRegistry::getTypeByName(engineNameOf(declared));
        } else {
          defaultValue = valueOfDeclaredType(declared, value, type);
        }
      }
      if (!type)
        continue; // not a kind the editor can show; plain script state
      PhScriptProperty property;
      property.name = member["name"].cast<std::string>();
      property.type = type;
      property.defaultValue = std::move(defaultValue);
      if (member.contains("meta"))
        for (const auto &[keyHandle, metaHandle] :
             member["meta"].cast<py::dict>())
          property.metadata.emplace_back(
              py::str(keyHandle).cast<std::string>(),
              PhPythonBindings::toPhVariant(
                  py::reinterpret_borrow<py::object>(metaHandle)));
      item.cls.properties.push_back(std::move(property));
    }

    for (const auto &methodHandle : entry["methods"]) {
      py::dict member =
          py::reinterpret_borrow<py::object>(methodHandle).cast<py::dict>();
      PhScriptMethod method;
      method.name = member["name"].cast<std::string>();
      method.parameterCount = member["parameterCount"].cast<size_t>();
      item.cls.methods.push_back(std::move(method));
    }
    parsed.push_back(std::move(item));
  }

  const std::vector<std::string> &allowed = PhScriptType::allowedBaseTypes();
  // Read from the source text rather than from a class object, so the name is
  // as the script wrote it: PhComponent3d, which is Component3d to the engine.
  auto isEngineBase = [&allowed](const std::string &name) {
    return std::ranges::find(allowed, engineNameOf(name)) != allowed.end();
  };

  // A class extending a sibling gets that sibling's base, following as far as
  // the file goes. A cycle simply runs out of steps rather than hanging.
  auto engineBaseOf = [&](const std::string &className) -> std::string {
    std::string current = className;
    for (size_t step = 0; step < parsed.size() + 1; ++step) {
      const auto it = std::ranges::find_if(parsed, [&current](const Parsed &p) {
        return p.cls.name == current;
      });
      if (it == parsed.end())
        return {};
      for (const std::string &base : it->bases)
        if (isEngineBase(base))
          return engineNameOf(base); // what the engine registers it under
      if (it->bases.empty())
        return {};
      current = it->bases.front();
    }
    return {};
  };

  std::vector<PhScriptClass> classes;
  for (Parsed &item : parsed) {
    item.cls.baseTypeName = engineBaseOf(item.cls.name);
    if (item.cls.baseTypeName.empty())
      continue; // not something the engine can host
    classes.push_back(std::move(item.cls));
  }
  return classes;
}

PhScriptModuleResult
PhPythonDomain::loadModule(const PhScriptModuleSource &source) {
  py::gil_scoped_acquire gil;

  // Described, not run.
  //
  // Python has no way to hand back a class object without executing the module
  // that defines it, so the shape of a script is read out of its syntax tree
  // instead. That is what lets the editor list a script's classes, show their
  // exported properties and save them without the script ever running: a script
  // runs when the user asks it to, or when the scene it is attached to does.
  std::vector<PhScriptClass> classes;
  try {
    classes = describeSource(source);
  } catch (const std::exception &e) {
    // The previously loaded module stays; a typo must not take a scene down.
    return PhScriptModuleResult::fail(e.what());
  }

  // Whatever ran before came from code that no longer exists.
  retractExecution(source.id);

  for (const PhScriptClass &cls : classesOf(source.id))
    _impl->classes.erase(cls.name);

  Module module;
  module.source = source;
  module.classes = classes;
  _impl->modules[source.id] = std::move(module);
  return PhScriptModuleResult::ok(source.id, classes);
}

// Run the module, for the first time or after an edit.
//
// Every caller of this is a place where running is the point: building an
// instance, or another script importing this one (which is itself already
// running). Nothing that merely inspects a script comes through here.
bool PhPythonDomain::ensureExecuted(const std::string &moduleId) {
  auto it = _impl->modules.find(moduleId);
  if (it == _impl->modules.end())
    return false;
  if (it->second.executed)
    return true;

  const PhScriptModuleSource &source = it->second.source;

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
    PH_LOG_ERROR("Script module {} failed to run: {}", moduleId, e.what());
    return false;
  }

  // The executed namespace is what importers see.
  if (moduleObject)
    moduleObject.attr("__dict__").attr("update")(globals);

  // The classes were named by the description; here they become real objects.
  for (const PhScriptClass &cls : it->second.classes) {
    if (!globals.contains(py::str(cls.name)))
      continue;
    py::object value = globals[py::str(cls.name)];
    if (py::isinstance<py::type>(value))
      _impl->classes[cls.name] = value;
  }

  it->second.globals = globals;
  it->second.executed = true;
  if (!importName.empty())
    _impl->moduleImportNames[source.id] = importName;
  return true;
}

// Undo an execution, so the next one starts from the new code.
void PhPythonDomain::retractExecution(const std::string &moduleId) {
  auto it = _impl->modules.find(moduleId);
  if (it == _impl->modules.end() || !it->second.executed)
    return;

  if (auto name = _impl->moduleImportNames.find(moduleId);
      name != _impl->moduleImportNames.end()) {
    py::module_::import("sys").attr("modules").attr("pop")(
        py::str(name->second), py::none());
    _impl->moduleImportNames.erase(name);
  }
  it->second.globals = py::object();
  it->second.executed = false;
}

bool PhPythonDomain::unloadModule(const std::string &moduleId) {
  py::gil_scoped_acquire gil;
  auto it = _impl->modules.find(moduleId);
  if (it == _impl->modules.end())
    return false;
  for (const PhScriptClass &cls : it->second.classes)
    _impl->classes.erase(cls.name);
  retractExecution(moduleId);
  _impl->modules.erase(moduleId);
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
  globals["phantom_load_script_module"] =
      py::cpp_function([this](const std::string &name) -> py::object {
        auto source = resolveModule(name);
        if (!source)
          return py::none();
        // An import wants the module itself, so this one really does run it --
        // the script doing the importing is already running.
        const PhScriptModuleResult result = loadModule(*source);
        if (!result.success) {
          PH_LOG_ERROR("Script import '{}' failed: {}", name,
                       result.diagnostic);
          return py::none();
        }
        if (!ensureExecuted(result.moduleId))
          return py::none();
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

  const PhScriptClass *described = nullptr;
  for (const auto &[id, module] : _impl->modules)
    for (const PhScriptClass &cls : module.classes)
      if (cls.name == className)
        described = &cls;
  if (!described)
    return nullptr;

  // Building an object is the moment the script has to run, so this is where
  // its module is executed -- not when it was described.
  if (!ensureExecuted(described->moduleId))
    return nullptr;

  auto it = _impl->classes.find(className);
  if (it == _impl->classes.end())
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
