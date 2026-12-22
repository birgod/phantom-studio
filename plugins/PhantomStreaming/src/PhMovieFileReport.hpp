#pragma once

#include <core/PhDiagnostic.hpp>

#include <functional>
#include <mutex>
#include <string>

// What a recording says of itself, shared by the asset that shows it and the
// output that records: either may go first. Any thread.
class PhMovieFileReport {
public:
  // What tells the asset's listeners that a property of it changed.
  using Notify = std::function<void(const char *property)>;

  explicit PhMovieFileReport(Notify notify) : _notify(std::move(notify)) {}

  // The asset is going: nothing is told to it from here on.
  void detach();

  void say(PhDiagnostic status);
  void wrote(std::string file);

  PhDiagnostic status() const { return _status.get(); }
  std::string lastFile() const;

private:
  void tell(const char *property);

  // Held while the asset is told, so that it cannot go meanwhile. Recursive:
  // whoever listens may let go of it.
  std::recursive_mutex _notifyMutex;
  Notify _notify;
  bool _detached = false;
  PhStatus _status{
      nullptr,
      PhDiagnostic::info("Not recording. Give it to an Output of a canvas and "
                         "enable that.")};
  mutable std::mutex _mutex;
  std::string _lastFile;
};
