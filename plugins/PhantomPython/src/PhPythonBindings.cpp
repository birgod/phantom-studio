#include "PhPythonBindings.hpp"
#include <PhEnumInfo.hpp>
#include <PhType.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <Python.h>
#include <filesystem>
#include <iostream>
#include <pybind11/embed.h>
#include <pybind11/functional.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

namespace py = pybind11;
using namespace py::literals;

void PhPythonBindings::initialize() {
  if (Py_IsInitialized()) {
    std::cout << "[PhPythonBindings] Python already initialized" << std::endl;
    return;
  }

  std::cout << "[PhPythonBindings] Initializing Python interpreter"
            << std::endl;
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

    std::cout << "[PhPythonBindings] Added Python paths:" << std::endl;
    std::cout << "  - " << (exe_path / "lib" / "python3.12").string()
              << std::endl;
    std::cout << "  - " << (exe_path / "python_modules").string() << std::endl;
    std::cout << "[PhPythonBindings] Python paths configured" << std::endl;

  } catch (const std::exception &e) {
    std::cerr << "[PhPythonBindings] Path setup error: " << e.what()
              << std::endl;
  }

  py::module_::import("__main__");

  try {
    initializeModule();
  } catch (const std::exception &e) {
    std::cerr << "[PhPythonBindings] Module initialization error: " << e.what()
              << std::endl;
  }
}

void PhPythonBindings::finalize() {
  if (!Py_IsInitialized()) {
    return;
  }

  std::cout << "[PhPythonBindings] Finalizing Python interpreter" << std::endl;
  Py_Finalize();
}

void PhPythonBindings::executeString(const std::string &code) {
  if (!Py_IsInitialized()) {
    throw std::runtime_error("Python interpreter not initialized");
  }

  try {
    py::exec(code);
  } catch (const py::error_already_set &e) {
    std::cerr << "Python error: " << e.what() << std::endl;
    throw;
  }
}

py::object PhPythonBindings::toPyObject(const PhVariant &var) {
  if (!var.isValid())
    return py::none();
  if (var.isNull())
    return py::none();
  if (var.isBool())
    return py::bool_(var.toBool());
  if (var.isInt())
    return py::int_(var.toInt());
  if (var.isInt64())
    return py::int_(var.toInt64());
  if (var.isFloat())
    return py::float_(var.toFloat());
  if (var.isDouble())
    return py::float_(var.toDouble());
  if (var.isString())
    return py::str(var.toString());

  return py::none();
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

  return PhVariant();
}

void PhPythonBindings::bindEnum(PhEnumInfo *enumInfo, py::module_ &m) {
  if (!enumInfo)
    return;

  py::dict enum_dict;

  for (const auto &[name, value] : enumInfo->getValues()) {
    enum_dict[name.c_str()] = py::int_(value);
  }

  enum_dict["_to_string"] = py::cpp_function(
      [enumInfo](int64_t value) { return enumInfo->toString(value); });

  enum_dict["_from_string"] = py::cpp_function(
      [enumInfo](const std::string &str) { return enumInfo->fromString(str); });

  py::object enum_type = py::module_::import("enum").attr("IntEnum");
  py::object enum_class = enum_type(enumInfo->getName().c_str(), enum_dict);

  m.attr(enumInfo->getName().c_str()) = enum_class;

  std::cout << "[PhPythonBindings] Bound enum: " << enumInfo->getName()
            << std::endl;
}

py::object
PhPythonBindings::bindType(PhTypeInfo *typeInfo, py::module_ &m,
                           std::unordered_set<PhTypeInfo *> &processed) {
  if (!typeInfo || processed.count(typeInfo)) {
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

    // Empty __init__ for singleton
    class_dict["__init__"] = py::cpp_function([](py::args, py::kwargs) {});

  } else {
    // Non-singleton __init__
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

  std::cout << "[PhPythonBindings] Bound type: " << typeInfo->getName()
            << std::endl;

  return cls;
}

void PhPythonBindings::initializeModule() {
  try {
    py::module_::import("PhEngine");
    std::cout << "[PhPythonBindings] PhEngine module imported successfully"
              << std::endl;
  } catch (const std::exception &e) {
    std::cerr << "[PhPythonBindings] Failed to import PhEngine module: "
              << e.what() << std::endl;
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
    } catch (const std::exception &e) {
      std::cerr << "[PhPythonBindings] Failed to bind type "
                << typeInfo->getName() << ": " << e.what() << std::endl;
    }
  }

  std::cout << "[PhPythonBindings] Type binding complete" << std::endl;
}

PYBIND11_EMBEDDED_MODULE(PhEngine, m) {
  m.doc() = "PhantomStudio Engine Python bindings";

  try {
    PhPythonBindings::bindAllTypes(m);
  } catch (const std::exception &e) {
    std::cerr << "[PYBIND11_EMBEDDED_MODULE] Error: " << e.what() << std::endl;
  }
}
