#include "scripting/PhConsoleTypes.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhConsoleEntry>("ConsoleEntry")
      .module("Scripting")
      .constructor<>()
      .property("sequence", &PhConsoleEntry::sequence)
      .property("language", &PhConsoleEntry::language)
      .property("input", &PhConsoleEntry::input)
      .property("success", &PhConsoleEntry::success)
      .property("value", &PhConsoleEntry::value)
      .property("output", &PhConsoleEntry::output)
      .property("error", &PhConsoleEntry::error)
      .property("diagnostic", &PhConsoleEntry::diagnostic);

  PhType<PhConsoleSnapshot>("ConsoleSnapshot")
      .module("Scripting")
      .constructor<>()
      .property("entries", &PhConsoleSnapshot::entries)
      .property("nextSequence", &PhConsoleSnapshot::nextSequence);
}
