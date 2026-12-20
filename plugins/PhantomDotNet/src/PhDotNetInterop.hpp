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
  PhDotNetValue_List,
  PhDotNetValue_Map,
  // A C# script that is running, by its handle (createInstance) in `integer`:
  // what a script is handed in place of the object it runs on
  // (PhScriptHost::instanceFor).
  PhDotNetValue_Instance,
};

struct PhDotNetValue {
  int32_t type;
  int64_t integer;  // Bool, Int and Instance
  double number;    // Double
  const char *text; // String, UTF-8
  // Object: a handle (a std::shared_ptr<PhScriptHandle> in a box), never the
  // bare pointer. A script keeps what it is handed past the call -- in a field
  // -- while the scene may delete the object; the handle is how every later
  // use finds out (PhScriptHandle).
  void *object;
  // Object only. The engine's reflected name for what `object` points at, so
  // the managed side can build the wrapper class for that type rather than a
  // bare handle. Freed through freeString.
  const char *typeName;
  // Object only: the same box, when it is handed over -- every object the
  // engine hands a script is. The managed side passes it back to
  // releaseObject when it is done; null on an object a script passes in.
  //
  // Letting go of one only lets go of the handle. An engine object is watched,
  // not held: a managed finalizer dropping the last reference to one would
  // destroy it on the garbage collector's thread. A by-value property (a
  // Vector3f) is owned by its handle, since its temporary dies with the call.
  void *owner;
  // List and Map: the elements, flat, and how many there are. Each is a value
  // in its own right, so a list of lists is nothing special.
  //
  // A map lays its entries out as key, value, key, value -- `count` is how many
  // values are in the block, not how many entries -- so everything that walks
  // or frees a list walks or frees a map unchanged. Keys travel as text: the
  // engine's map is keyed by string, and a script that wants numbers gets them
  // back through the same conversion any other member does.
  //
  // The block belongs to whoever produced it and is freed the way its strings
  // are -- the engine's through freeList, a script's by the managed side once
  // the call it was made for has returned.
  const PhDotNetValue *items;
  int32_t count;
};

// Every `object` is a handle (PhDotNetValue::object): an entry reaching one
// whose object is gone logs what was there and does nothing.
//
// Each entry takes what the object *is* alongside the handle. Not everything
// reachable from a script is a PhObject -- a Vector3f is a plain value -- so
// there is no base class to dispatch through, and casting one to PhObject to
// find out is how this crashed before the name was carried.
struct PhDotNetHostApi {
  // Reflection over a live object. `objectType` is its reflected name; null or
  // unknown falls back to treating the pointer as a PhObject, which answers for
  // itself.
  PhDotNetValue (*getProperty)(void *object, const char *objectType,
                               const char *name);
  int32_t (*setProperty)(void *object, const char *objectType, const char *name,
                         PhDotNetValue value);
  PhDotNetValue (*callMethod)(void *object, const char *objectType,
                              const char *name, const PhDotNetValue *args,
                              int32_t argCount);
  const char *(*typeName)(void *object);

  // Frees a string this side produced.
  void (*freeString)(const char *text);

  // Frees a list block this side produced. The elements' own strings are freed
  // through freeString as they are read, exactly as a lone value's are.
  void (*freeList)(const PhDotNetValue *items);

  // Lets go of a value handed over with ownership (PhDotNetValue::owner).
  void (*releaseObject)(void *owner);

  // A new instance of a reflected type, owned by the caller. What `new
  // Vector2f(1, 2)` runs; the arguments pick among the type's constructors the
  // same way any other overload is resolved.
  PhDotNetValue (*createObject)(const char *typeName, const PhDotNetValue *args,
                                int32_t argCount);

  // Diagnostics, so managed code reports through the engine's log rather than
  // stdout. One call, one entry.
  void (*log)(int32_t level, const char *message);

  // What a script printed. Separate from log() because console output arrives
  // in fragments that have to be assembled into lines first, where a diagnostic
  // is already a whole message. stream: 0 = out, 1 = error.
  void (*output)(int32_t stream, const char *text);

  // log() at a line of a script: where an exception was thrown.
  void (*logAt)(int32_t level, const char *file, int32_t line,
                const char *message);

  // Whether the object behind a handle is still there: false once the scene
  // has deleted it. What a script asks before using one it kept.
  int32_t (*isAlive)(void *object);

  // A reflected signal of the object behind a handle: `handler` is called with
  // `context` and a copy of each event, on the thread that tells. The event's
  // strings are this side's and freed when handler returns; its ownership is
  // handed over. 0 when there is no such signal or the object is gone.
  uint64_t (*connectSignal)(void *object, const char *name,
                            void (*handler)(void *context, PhDotNetValue event),
                            void *context);
  // Nothing when the object is gone: its signal went with it.
  void (*disconnectSignal)(void *object, const char *name, uint64_t id);
  // Tells a signal the object's script declares. `value` is the caller's.
  void (*emitSignal)(void *object, const char *name, PhDotNetValue value);
};

// Filled with the engine-backed implementations.
const PhDotNetHostApi *phDotNetHostApi();

} // extern "C"

class PhObject;
class PhVariant;

// Conversion in both directions, for callers going the other way (the engine
// invoking a script rather than a script reading the engine).
//
// Ownership follows the direction of the call: a string this side produces is
// freed with phFreeDotNetString, and one the managed side produces is freed
// through the bridge that returned it.
//
// `receiver` is the object whose script is being handed the value, when one
// is: it gets the running C# script of an object rather than the bare object.
PhDotNetValue phToDotNetValue(const PhVariant &value,
                              const PhObject *receiver = nullptr);
PhVariant phFromDotNetValue(const PhDotNetValue &value);
void phFreeDotNetString(const char *text);
// A whole value, including the block and strings a list of them owns.
void phFreeDotNetValue(const PhDotNetValue &value);

// The same, for a value the *managed* side produced: its allocations go back
// through the bridge that handed them over rather than to this side's
// allocator. A list block is freed the way its strings are -- the managed side
// takes both from the same allocator, so one call frees either.
void phFreeManagedValue(const PhDotNetValue &value);

// Show whatever a script printed without finishing the line. A call returning
// is the end of what it had to say, so a trailing Console.Write is not left
// waiting for a newline that may never come.
void phFlushDotNetOutput();

// A boxed handle watching `object`, for the managed side to keep and let go
// of through releaseObject: what a script instance is bound to.
void *phDotNetWatch(PhObject *object);
