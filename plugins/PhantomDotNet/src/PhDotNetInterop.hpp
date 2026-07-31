#pragma once

#include <cstdint>

// The C ABI the managed side calls back through.
//
// One table of function pointers, handed to the managed Bridge at startup,
// rather than P/Invoke by symbol name: the plugin is loaded by the engine, not
// by the runtime, so its exports are not on a path the runtime searches. A
// table also keeps the boundary in one place, which is what makes it
// reviewable.
//
// Everything is reflection-driven, exactly as the Python binding is. There is
// no per-type code on either side, and a type registered by a plugin is
// reachable from C# the moment it exists.

extern "C" {

// Discriminated value, the C-ABI face of PhVariant. Strings are UTF-8 and owned
// by whoever produced them; the producer frees them through freeString.
enum PhDotNetValueType : int32_t {
  PhDotNetValue_Null = 0,
  PhDotNetValue_Bool,
  PhDotNetValue_Int,
  PhDotNetValue_Double,
  PhDotNetValue_String,
  PhDotNetValue_Object,
};

struct PhDotNetValue {
  int32_t type;
  int64_t integer;  // Bool and Int
  double number;    // Double
  const char *text; // String, UTF-8
  void *object;     // Object: a PhObject*
};

// Every entry takes the object as a raw PhObject*. Lifetime is the caller's
// problem, as it is in the engine: a script instance never outlives its host.
struct PhDotNetHostApi {
  // Reflection over a live object.
  PhDotNetValue (*getProperty)(void *object, const char *name);
  int32_t (*setProperty)(void *object, const char *name, PhDotNetValue value);
  PhDotNetValue (*callMethod)(void *object, const char *name,
                              const PhDotNetValue *args, int32_t argCount);
  const char *(*typeName)(void *object);

  // Frees a string this side produced.
  void (*freeString)(const char *text);

  // Diagnostics, so managed code reports through the engine's log rather than
  // stdout. One call, one entry.
  void (*log)(int32_t level, const char *message);

  // What a script printed. Separate from log() because console output arrives
  // in fragments that have to be assembled into lines first, where a diagnostic
  // is already a whole message. stream: 0 = out, 1 = error.
  void (*output)(int32_t stream, const char *text);
};

// Filled with the engine-backed implementations.
const PhDotNetHostApi *phDotNetHostApi();

} // extern "C"

class PhVariant;

// Conversion in both directions, for callers going the other way (the engine
// invoking a script rather than a script reading the engine).
//
// Ownership follows the direction of the call: a string this side produces is
// freed with phFreeDotNetString, and one the managed side produces is freed
// through the bridge that returned it.
PhDotNetValue phToDotNetValue(const PhVariant &value);
PhVariant phFromDotNetValue(const PhDotNetValue &value);
void phFreeDotNetString(const char *text);

// Show whatever a script printed without finishing the line. A call returning
// is the end of what it had to say, so a trailing Console.Write is not left
// waiting for a newline that may never come.
void phFlushDotNetOutput();
