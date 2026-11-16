#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class PhObject;

// How a thing is doing, as the property panel, an agent and a script all read
// it: how bad it is, a sentence, and what to press to put it right.
enum class PhSeverity : uint8_t {
  Ok,      // doing what it was asked
  Info,    // nothing wrong: not in use, waiting, or a step is the person's
  Warning, // working, but something is off (dropped, late, a fallback)
  Error,   // cannot do what it was asked
};

struct PH_API PhDiagnostic {
  PhSeverity severity = PhSeverity::Info;
  std::string message;
  // Methods of the thing that reported it -- asset actions, taking no
  // arguments -- that are the way out ("solve", "learnBackground"). The panel
  // shows them as buttons on the row.
  std::vector<std::string> actions;

  bool operator==(const PhDiagnostic &) const = default;

  static PhDiagnostic ok(std::string message,
                         std::vector<std::string> actions = {});
  static PhDiagnostic info(std::string message,
                           std::vector<std::string> actions = {});
  static PhDiagnostic warning(std::string message,
                              std::vector<std::string> actions = {});
  static PhDiagnostic error(std::string message,
                            std::vector<std::string> actions = {});
  // What everything that runs says while nothing uses it.
  static PhDiagnostic notInUse();
};

// The "status" of an object, read and written from any thread. A report that
// says something new tells the owner's listeners ("status"); the same again is
// nothing, so a loop can report every turn.
class PH_API PhStatus {
public:
  explicit PhStatus(PhObject *owner = nullptr,
                    PhDiagnostic initial = PhDiagnostic::notInUse());

  void setOwner(PhObject *owner);

  PhDiagnostic get() const;
  std::string message() const;
  PhSeverity severity() const;

  // True when it changed.
  bool report(PhDiagnostic diagnostic);
  bool ok(std::string message, std::vector<std::string> actions = {});
  bool info(std::string message, std::vector<std::string> actions = {});
  bool warning(std::string message, std::vector<std::string> actions = {});
  bool error(std::string message, std::vector<std::string> actions = {});
  bool notInUse();

private:
  mutable std::mutex _mutex;
  PhDiagnostic _diagnostic;
  PhObject *_owner = nullptr;
};
