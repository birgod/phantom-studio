#include "PhMovieFileReport.hpp"

void PhMovieFileReport::detach() {
  std::lock_guard lock(_notifyMutex);
  _detached = true;
}

void PhMovieFileReport::tell(const char *property) {
  std::lock_guard lock(_notifyMutex);
  if (!_detached)
    _notify(property);
}

void PhMovieFileReport::say(PhDiagnostic status) {
  if (_status.report(std::move(status)))
    tell("status");
}

void PhMovieFileReport::wrote(std::string file) {
  {
    std::lock_guard lock(_mutex);
    _lastFile = std::move(file);
  }
  tell("lastFile");
}

std::string PhMovieFileReport::lastFile() const {
  std::lock_guard lock(_mutex);
  return _lastFile;
}
