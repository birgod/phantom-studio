#include "PhPythonBindings.hpp"
#include <PhClass.hpp>
#include <PhClassDB.hpp>
#include <PhEngine.hpp>
#include <PhObject.hpp>
#include <Python.h>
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

  // Initialize pybind11 after Python is initialized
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
    std::cout << "[PhPythonBindings] Python already finalized" << std::endl;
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
  if (var.isBool()) {
    return py::bool_(var.toBool());
  }
  if (var.isInt()) {
    return py::int_(var.toInt());
  }
  if (var.isInt64()) {
    return py::int_(var.toInt64());
  }
  if (var.isFloat()) {
    return py::float_(var.toFloat());
  }
  if (var.isDouble()) {
    return py::float_(var.toDouble());
  }
  if (var.isString()) {
    return py::str(var.toString());
  }
  if (var.isObjectRef()) {
    auto ptr = var.getObjectRef();
    if (!ptr) {
      return py::none();
    }
    return py::cast(ptr);
  }
  return py::none();
}

PhVariant PhPythonBindings::toPhVariant(const py::object &obj) {
  if (py::isinstance<py::bool_>(obj)) {
    return PhVariant(obj.cast<bool>());
  }
  if (py::isinstance<py::int_>(obj)) {
    return PhVariant(obj.cast<int64_t>());
  }
  if (py::isinstance<py::float_>(obj)) {
    return PhVariant(obj.cast<double>());
  }
  if (py::isinstance<py::str>(obj)) {
    return PhVariant(obj.cast<std::string>());
  }
  if (py::isinstance<PhClass>(obj)) {
    return PhVariant(obj.cast<std::shared_ptr<PhClass>>());
  }
  return PhVariant();
}

void PhPythonBindings::initializeModule() {
  try {
    // Import the embedded module to register it
    py::module_::import("PhEngine");
    std::cout << "[PhPythonBindings] PhEngine module imported successfully"
              << std::endl;
  } catch (const std::exception &e) {
    std::cerr << "[PhPythonBindings] Failed to import PhEngine module: "
              << e.what() << std::endl;
  }
}

py::object PhPythonBindings::bindClassRecursive(
    std::string_view name, py::module_ &m,
    std::unordered_map<std::string_view, py::object> &bound_classes) {

  // Return if already bound
  if (auto it = bound_classes.find(name); it != bound_classes.end()) {
    return it->second;
  }

  // Check if already registered in Python module
  try {
    py::object existing = m.attr(name.data());
    if (!existing.is_none()) {
      bound_classes[name] = existing;
      return existing;
    }
  } catch (...) {
    // Class not found, continue
  }

  const PhClassInfo *info =
      PhClassDB::getInstance().getClassInfo(std::string(name));
  if (!info) {
    throw std::runtime_error("Class not found in PhClassDB: " +
                             std::string(name));
  }

  // Get base class info
  const PhClassInfo *baseInfo =
      info->getBaseClassInfo ? info->getBaseClassInfo() : nullptr;

  // Handle base class binding
  py::object base_class;
  if (baseInfo && std::string(baseInfo->name) != std::string(name)) {
    // Only bind base if it's different from current class
    base_class = bindClassRecursive(baseInfo->name, m, bound_classes);
  } else {
    // Use PhClass as base
    base_class = py::type::of<PhClass>();
  }

  // Create Python class wrapper
  // We use a factory function to create a dynamic class
  py::dict class_dict;
  class_dict["__module__"] = "PhEngine";
  class_dict["__qualname__"] = py::str(name.data());

  // Create __init__ method
  if (info->isInstantiable()) {
    auto init_func = [info](py::object self, py::args args) -> py::object {
      std::shared_ptr<PhClass> instance;

      if (info->isSingleton() && args.size() == 0) {
        instance = const_cast<PhClassInfo *>(info)->getSingletonInstance();
      } else {
        std::vector<PhVariant> variants;
        variants.reserve(args.size());
        for (const auto &arg : args) {
          variants.push_back(toPhVariant(arg.cast<py::object>()));
        }

        auto ptr = info->factory(variants);
        if (!ptr) {
          throw std::runtime_error("Failed to create instance of " +
                                   std::string(info->name));
        }
        instance = std::move(ptr);
      }

      // Store the C++ instance in the Python object
      self.attr("_cpp_instance") = py::cast(instance);
      return py::none();
    };
    class_dict["__init__"] = py::cpp_function(init_func);
  }

  // Add properties
  for (const auto &[prop_name, prop_info] : info->properties) {
    auto getter = [prop_info](py::object self) -> py::object {
      auto instance =
          self.attr("_cpp_instance").cast<std::shared_ptr<PhClass>>();
      return toPyObject(prop_info.getter(instance.get()));
    };

    if (prop_info.setter) {
      auto setter = [prop_info](py::object self, py::object value) {
        auto instance =
            self.attr("_cpp_instance").cast<std::shared_ptr<PhClass>>();
        prop_info.setter(instance.get(), toPhVariant(value));
      };
      class_dict[prop_name.c_str()] = py::cpp_function(
          [getter, setter](py::object self,
                           py::object value = py::none()) -> py::object {
            if (value.is_none()) {
              return getter(self);
            } else {
              setter(self, value);
              return py::none();
            }
          });
    } else {
      class_dict[prop_name.c_str()] = py::cpp_function(getter);
    }
  }

  // Add methods
  for (const auto &[method_name, method_info] : info->methods) {
    auto method = [method_info](py::object self, py::args args) -> py::object {
      auto instance =
          self.attr("_cpp_instance").cast<std::shared_ptr<PhClass>>();

      std::vector<PhVariant> variants;
      variants.reserve(args.size());
      for (const auto &arg : args) {
        variants.push_back(toPhVariant(arg.cast<py::object>()));
      }

      PhVariant result = method_info.invoker(instance.get(), variants);
      return toPyObject(result);
    };
    class_dict[method_name.c_str()] = py::cpp_function(method);
  }

  // Create the class dynamically
  py::object metaclass = py::module_::import("builtins").attr("type");
  py::tuple bases = py::make_tuple(base_class);
  py::object cls = metaclass(name.data(), bases, class_dict);

  // Register in module
  m.attr(name.data()) = cls;
  bound_classes[name] = cls;

  return cls;
}

void PhPythonBindings::bindClasses(py::module_ &m) {
  static bool classes_bound = false;
  if (classes_bound) {
    std::cout << "[PhPythonBindings] Classes already bound" << std::endl;
    return;
  }
  classes_bound = true;

  std::unordered_map<std::string_view, py::object> bound_classes;
  auto class_names = PhClassDB::getInstance().getClassNames();

  std::cout << "[PhPythonBindings] Binding " << class_names.size() << " classes"
            << std::endl;

  for (const auto &name : class_names) {
    if (name != "PhClass") {
      try {
        bindClassRecursive(name, m, bound_classes);
        std::cout << "[PhPythonBindings] Successfully bound: " << name
                  << std::endl;
      } catch (const std::exception &e) {
        std::cerr << "[PhPythonBindings] Failed to bind class " << name << ": "
                  << e.what() << std::endl;
      }
    }
  }

  std::cout << "[PhPythonBindings] Class binding complete" << std::endl;
}

PYBIND11_EMBEDDED_MODULE(PhEngine, m) {
  m.doc() = "PhantomStudio Engine Python bindings";

  try {
    // Bind PhClass as base type
    static bool base_registered = false;
    if (!base_registered) {
      py::class_<PhClass, std::shared_ptr<PhClass>>(m, "PhClass")
          .def("__repr__",
               [](const PhClass &self) { return "<PhClass instance>"; });
      base_registered = true;
    }

    // Bind all registered classes
    PhPythonBindings::bindClasses(m);

  } catch (const std::exception &e) {
    std::cerr << "[PYBIND11_EMBEDDED_MODULE] Error: " << e.what() << std::endl;
  }
}
