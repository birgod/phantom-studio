#pragma once

#include "PhVariant.hpp"
#include <memory>
#include <pybind11/pybind11.h>
#include <string>
#include <string_view>
#include <unordered_map>

class PhClass;

namespace py = pybind11;

class PhPythonBindings {
public:
  static void initialize();
  static void finalize();
  static void executeString(const std::string &code);

  // Conversion utilities
  static py::object toPyObject(const PhVariant &var);
  static PhVariant toPhVariant(const py::object &obj);

  // Method for automatic class binding - moved to public
  static void bindClasses(py::module_ &m);

  // Recursive helper for bindClasses - moved to public
  static py::object bindClassRecursive(
      std::string_view name, py::module_ &m,
      std::unordered_map<std::string_view, py::object> &bound_classes);

private:
  static void initializeModule();
};
