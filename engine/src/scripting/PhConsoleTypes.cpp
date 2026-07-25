#include "PhConsoleTypes.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhConsoleEntry>("PhConsoleEntry")
      .module("Phantom.Scripting")
      .constructor<>()
      .property("sequence", &PhConsoleEntry::sequence)
      .property("language", &PhConsoleEntry::language)
      .property("input", &PhConsoleEntry::input)
      .property("success", &PhConsoleEntry::success)
      .property("value", &PhConsoleEntry::value)
      .property("output", &PhConsoleEntry::output)
      .property("error", &PhConsoleEntry::error)
      .property("diagnostic", &PhConsoleEntry::diagnostic);

  PhType<PhConsoleSnapshot>("PhConsoleSnapshot")
      .module("Phantom.Scripting")
      .constructor<>()
      .property("entries", &PhConsoleSnapshot::entries)
      .property("nextSequence", &PhConsoleSnapshot::nextSequence);
}
