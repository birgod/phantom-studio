#include "PhPythonBindings.hpp"
#include <PhEnumInfo.hpp>
#include <PhScriptTypes.hpp>
#include <PhType.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <Python.h>
#include <filesystem>
#include <pybind11/embed.h>
#include <pybind11/functional.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

namespace py = pybind11;
using namespace py::literals;

namespace {
PyThreadState *g_mainThreadState = nullptr;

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
} // namespace

void PhPythonBindings::initialize() {
  if (Py_IsInitialized())
    return;

  Py_Initialize();

  try {
    py::module sys = py::module::import("sys");
    py::list path = sys.attr("path");

    std::filesystem::path exe_path = std::filesystem::current_path();

    path.append((exe_path / "lib" / "python3.12").string());
    path.append((exe_path / "lib" / "python3.12" / "lib-dynload").string());
    path.append((exe_path / "lib" / "python3.12" / "site-packages").string());
    path.append((exe_path / "python_modules").string());
    path.append((exe_path / "scripts").string());

  } catch (const std::exception &) {
  }

  py::module_::import("__main__");

  try {
    initializeModule();
  } catch (const std::exception &) {
  }

  g_mainThreadState = PyEval_SaveThread();
}

void PhPythonBindings::finalize() {
  if (!Py_IsInitialized())
    return;

  if (g_mainThreadState) {
    PyEval_RestoreThread(g_mainThreadState);
    g_mainThreadState = nullptr;
  }

  Py_Finalize();
}

PhScriptResult PhPythonBindings::runString(const std::string &code) {
  if (!Py_IsInitialized()) {
    return PhScriptResult::fail("Python interpreter not initialized");
  }

  py::gil_scoped_acquire gil;
  PythonStreamCapture capture;

  try {
    capture.begin();
    py::exec(code);
    PhScriptResult result = PhScriptResult::ok();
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

  case PhVariant::ValueType::OBJECT_SHARED:
  case PhVariant::ValueType::OBJECT_WEAK: {
    auto objRef = var.getObjectRef();
    if (!objRef) {
      return py::none();
    }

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
          py::module_ m = py::module_::import("PhEngine");
          py::object pyClass = m.attr(ti->getName().c_str());

          py::object instance = pyClass();
          instance.attr("_cpp_ptr") = py::capsule(objRef.get(), "cpp_ptr");
          auto *holder = new std::shared_ptr<void>(objRef);
          instance.attr("_cpp_holder") =
              py::capsule(holder, "cpp_holder", [](void *p) {
                delete static_cast<std::shared_ptr<void> *>(p);
              });

          return instance;
        } catch (const std::exception &) {
          return py::none();
        }
      }
    }
    return py::none();
  }

  default:
    return py::none();
  }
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

  // Check for Python list -> vector conversion
  if (py::isinstance<py::list>(obj)) {
    auto list = obj.cast<py::list>();
    if (list.empty()) {
      // Return empty vector<PhVariant>
      return PhVariant(std::make_shared<std::vector<PhVariant>>());
    }

    // Try to detect element type from first element
    auto firstElem = list[0];

    if (py::isinstance<py::int_>(firstElem)) {
      std::vector<int> vec;
      vec.reserve(list.size());
      for (const auto &item : list) {
        vec.push_back(item.cast<int>());
      }
      return PhVariant(std::make_shared<std::vector<int>>(vec));
    } else if (py::isinstance<py::float_>(firstElem)) {
      std::vector<double> vec;
      vec.reserve(list.size());
      for (const auto &item : list) {
        vec.push_back(item.cast<double>());
      }
      return PhVariant(std::make_shared<std::vector<double>>(vec));
    } else if (py::isinstance<py::str>(firstElem)) {
      std::vector<std::string> vec;
      vec.reserve(list.size());
      for (const auto &item : list) {
        vec.push_back(item.cast<std::string>());
      }
      return PhVariant(std::make_shared<std::vector<std::string>>(vec));
    } else {
      // Generic: convert to vector<PhVariant>
      std::vector<PhVariant> vec;
      vec.reserve(list.size());
      for (const auto &item : list) {
        vec.push_back(toPhVariant(item.cast<py::object>()));
      }
      return PhVariant(std::make_shared<std::vector<PhVariant>>(vec));
    }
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
      std::string typeName =
          obj.attr("__class__").attr("__name__").cast<std::string>();
      auto *typeInfo = PhTypeRegistry::getTypeByName(typeName);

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

  return PhVariant();
}

void PhPythonBindings::bindEnum(PhEnumInfo *enumInfo, py::module_ &m) {
  if (!enumInfo)
    return;

  py::dict enum_dict;

  for (const auto &[name, value] : enumInfo->getValues()) {
    enum_dict[name.c_str()] = py::int_(value);
  }

  py::object enum_type = py::module_::import("enum").attr("IntEnum");
  py::object enum_class = enum_type(enumInfo->getName().c_str(), enum_dict);

  enum_class.attr("to_string") = py::cpp_function(
      [enumInfo](int64_t value) { return enumInfo->toString(value); });

  enum_class.attr("from_string") = py::cpp_function(
      [enumInfo](const std::string &str) { return enumInfo->fromString(str); });

  m.attr(enumInfo->getName().c_str()) = enum_class;
}

py::object
PhPythonBindings::bindType(PhTypeInfo *typeInfo, py::module_ &m,
                           std::unordered_set<PhTypeInfo *> &processed) {
  if (!typeInfo || typeInfo->isContainer() || processed.count(typeInfo)) {
    return py::none();
  }
  processed.insert(typeInfo);

  try {
    py::object existing = m.attr(typeInfo->getName().c_str());
    if (!existing.is_none()) {
      return existing;
    }
  } catch (...) {
  }

  for (auto *enumInfo : typeInfo->getInnerEnums()) {
    bindEnum(enumInfo, m);
  }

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
  class_dict["__module__"] = "PhEngine";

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
    class_dict["__init__"] =
        py::cpp_function([typeInfo](py::args args, py::kwargs kwargs) {
          if (args.size() == 0) {
            throw std::runtime_error("__init__ requires self argument");
          }

          py::object self = args[0].cast<py::object>();

          std::vector<PhVariant> variants;
          for (size_t i = 1; i < args.size(); ++i) {
            variants.push_back(toPhVariant(args[i].cast<py::object>()));
          }

          PhVariant instance = typeInfo->create(variants);
          if (!instance.isValid()) {
            throw std::runtime_error("Failed to create instance of " +
                                     typeInfo->getName());
          }

          auto shared = instance.getObjectRef();
          if (shared) {
            self.attr("_cpp_ptr") = py::capsule(shared.get(), "cpp_ptr");
            auto *holder = new std::shared_ptr<void>(shared);
            self.attr("_cpp_holder") =
                py::capsule(holder, "cpp_holder", [](void *p) {
                  delete static_cast<std::shared_ptr<void> *>(p);
                });
          }
        });
  }

  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    const PhPropertyInfo *propInfo = typeInfo->getPropertyAt(i);
    if (!propInfo)
      continue;

    auto prop_name = propInfo->getName();

    auto getter = py::cpp_function([propInfo](py::object self) -> py::object {
      if (!py::hasattr(self, "_cpp_ptr")) {
        return py::none();
      }
      py::capsule capsule = self.attr("_cpp_ptr").cast<py::capsule>();
      void *ptr = capsule;
      return toPyObject(propInfo->getGetter()(ptr));
    });

    if (!propInfo->isReadOnly() && propInfo->getSetter()) {
      auto setter =
          py::cpp_function([propInfo](py::object self, py::object value) {
            if (!py::hasattr(self, "_cpp_ptr")) {
              return;
            }
            void *ptr = self.attr("_cpp_ptr").cast<py::capsule>();
            propInfo->getSetter()(ptr, toPhVariant(value));
          });

      py::object property_func =
          py::module_::import("builtins").attr("property");
      class_dict[prop_name.c_str()] = property_func(getter, setter);
    } else {
      py::object property_func =
          py::module_::import("builtins").attr("property");
      class_dict[prop_name.c_str()] = property_func(getter);
    }
  }

  for (size_t i = 0; i < typeInfo->getMethodCount(); ++i) {
    const PhMethodInfo *methodInfo = typeInfo->getMethodAt(i);
    if (!methodInfo)
      continue;

    if (methodInfo->isStatic()) {
      auto method = py::cpp_function([methodInfo](py::args args) -> py::object {
        std::vector<PhVariant> variants;
        for (const auto &arg : args) {
          variants.push_back(toPhVariant(arg.cast<py::object>()));
        }
        PhVariant result = methodInfo->call(nullptr, variants);
        return toPyObject(result);
      });

      py::object staticmethod_func =
          py::module_::import("builtins").attr("staticmethod");
      class_dict[methodInfo->getName().c_str()] = staticmethod_func(method);
    } else {
      auto method = py::cpp_function(
          [methodInfo](py::object self, py::args args) -> py::object {
            if (!py::hasattr(self, "_cpp_ptr")) {
              return py::none();
            }
            py::capsule capsule = self.attr("_cpp_ptr").cast<py::capsule>();
            void *ptr = capsule;

            std::vector<PhVariant> variants;
            for (const auto &arg : args) {
              variants.push_back(toPhVariant(arg.cast<py::object>()));
            }

            PhVariant result = methodInfo->call(ptr, variants);
            return toPyObject(result);
          });

      class_dict[methodInfo->getName().c_str()] = method;
    }
  }

  py::object metaclass = py::module_::import("builtins").attr("type");
  py::object cls =
      metaclass(typeInfo->getName().c_str(), py::tuple(bases), class_dict);

  m.attr(typeInfo->getName().c_str()) = cls;

  return cls;
}

void PhPythonBindings::initializeModule() {
  try {
    py::module_::import("PhEngine");
  } catch (const std::exception &) {
  }
}

void PhPythonBindings::bindAllTypes(py::module_ &m) {
  static bool types_bound = false;
  if (types_bound)
    return;
  types_bound = true;

  std::unordered_set<PhTypeInfo *> processed;

  for (auto *enumInfo : PhTypeRegistry::getAllEnums()) {
    if (!enumInfo->isInnerEnum()) {
      bindEnum(enumInfo, m);
    }
  }

  for (auto *typeInfo : PhTypeRegistry::getAllTypes()) {
    try {
      bindType(typeInfo, m, processed);
    } catch (const std::exception &) {
    }
  }
}

PYBIND11_EMBEDDED_MODULE(PhEngine, m) {
  m.doc() = "PhantomStudio Engine Python bindings";

  try {
    PhPythonBindings::bindAllTypes(m);
  } catch (const std::exception &) {
  }
}
