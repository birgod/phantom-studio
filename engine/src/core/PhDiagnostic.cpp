#include "core/PhDiagnostic.hpp"

#include "core/PhObject.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhReflection.hpp"

PhDiagnostic PhDiagnostic::ok(std::string message,
                              std::vector<std::string> actions) {
  return {PhSeverity::Ok, std::move(message), std::move(actions)};
}

PhDiagnostic PhDiagnostic::info(std::string message,
                                std::vector<std::string> actions) {
  return {PhSeverity::Info, std::move(message), std::move(actions)};
}

PhDiagnostic PhDiagnostic::warning(std::string message,
                                   std::vector<std::string> actions) {
  return {PhSeverity::Warning, std::move(message), std::move(actions)};
}

PhDiagnostic PhDiagnostic::error(std::string message,
                                 std::vector<std::string> actions) {
  return {PhSeverity::Error, std::move(message), std::move(actions)};
}

PhDiagnostic PhDiagnostic::notInUse() { return info("Not in use."); }

PhStatus::PhStatus(PhObject *owner, PhDiagnostic initial)
    : _diagnostic(std::move(initial)), _owner(owner) {}

void PhStatus::setOwner(PhObject *owner) {
  std::lock_guard lock(_mutex);
  _owner = owner;
}

PhDiagnostic PhStatus::get() const {
  std::lock_guard lock(_mutex);
  return _diagnostic;
}

std::string PhStatus::message() const {
  std::lock_guard lock(_mutex);
  return _diagnostic.message;
}

PhSeverity PhStatus::severity() const {
  std::lock_guard lock(_mutex);
  return _diagnostic.severity;
}

bool PhStatus::report(PhDiagnostic diagnostic) {
  PhObject *owner = nullptr;
  {
    std::lock_guard lock(_mutex);
    if (_diagnostic == diagnostic)
      return false;
    _diagnostic = std::move(diagnostic);
    owner = _owner;
  }
  if (owner)
    owner->notifyPropertyChanged("status");
  return true;
}

bool PhStatus::ok(std::string message, std::vector<std::string> actions) {
  return report(PhDiagnostic::ok(std::move(message), std::move(actions)));
}

bool PhStatus::info(std::string message, std::vector<std::string> actions) {
  return report(PhDiagnostic::info(std::move(message), std::move(actions)));
}

bool PhStatus::warning(std::string message, std::vector<std::string> actions) {
  return report(PhDiagnostic::warning(std::move(message), std::move(actions)));
}

bool PhStatus::error(std::string message, std::vector<std::string> actions) {
  return report(PhDiagnostic::error(std::move(message), std::move(actions)));
}

bool PhStatus::notInUse() { return report(PhDiagnostic::notInUse()); }

PH_REGISTRATION {
  PhEnum<PhSeverity>("Severity")
      .module("Core")
      .value("Ok", PhSeverity::Ok)
      .value("Info", PhSeverity::Info)
      .value("Warning", PhSeverity::Warning)
      .value("Error", PhSeverity::Error);

  PhType<PhDiagnostic>("Diagnostic")
      .module("Core")
      .constructor<>()
      .type_meta(PhMeta::Description,
                 "How a thing is doing: how bad it is, a sentence, and the "
                 "actions (methods of the thing) that put it right.")
      .property("severity", &PhDiagnostic::severity)
      .property("message", &PhDiagnostic::message)
      .property("actions", &PhDiagnostic::actions);
}
