#pragma once

#include <cstdint>

// The C ABI between the engine and a project's compiled scripts.
//
// Deliberately the same shape as PhDotNetInterop's: the two languages ask the
// engine for exactly the same things, and a second vocabulary for the same
// boundary would be two things to keep in step for no gain. What differs is
// only what is *not* here -- no runtime to start, no garbage collector to
// suppress, because a cdylib is just a library.
//
// Pure C on both sides. That is what lets a script crate be built by a
// different rustc than the one that built anything else, and what keeps this
// reviewable in one file.

extern "C" {

// Discriminated value, the C-ABI face of PhVariant. Strings are UTF-8 and owned
// by whoever produced them; the producer frees them.
enum PhRustValueType : int32_t {
  PhRustValue_Null = 0,
  PhRustValue_Bool,
  PhRustValue_Int,
  PhRustValue_Double,
  PhRustValue_String,
  PhRustValue_Object,
  PhRustValue_List,
  PhRustValue_Map,
};

struct PhRustValue {
  int32_t type;
  int64_t integer;  // Bool and Int
  double number;    // Double
  const char *text; // String, UTF-8
  // Object: a handle (a std::shared_ptr<PhScriptHandle> in a box), never the
  // bare pointer.
  void *object;
  // Object only. The engine's reflected name for what `object` points at, so
  // the script side can present it as that type rather than a bare pointer.
  const char *typeName;
  // Object only: the same box, when it is handed over with the value -- given
  // back through releaseObject by whoever frees the value. Letting go of one
  // lets go of the handle only: an engine object is watched, not held, and a
  // by-value property (a Vector3f) is owned by its handle.
  void *owner;
  // List and Map: the elements, flat, and how many there are.
  //
  // A map lays its entries out as key, value, key, value -- `count` is how many
  // values are in the block, not how many entries -- so everything that walks
  // or frees a list walks or frees a map unchanged.
  const PhRustValue *items;
  int32_t count;
};

// What the engine offers a script. Installed into each freshly loaded library
// through ph_install_host: a new generation is a new library with its own
// copy of everything, so it starts out knowing nothing.
struct PhRustHostApi {
  // Reflection over a live object. `objectType` is its reflected name; null or
  // unknown falls back to treating the pointer as a PhObject.
  PhRustValue (*getProperty)(void *object, const char *objectType,
                             const char *name);
  int32_t (*setProperty)(void *object, const char *objectType, const char *name,
                         PhRustValue value);
  PhRustValue (*callMethod)(void *object, const char *objectType,
                            const char *name, const PhRustValue *args,
                            int32_t argCount);
  const char *(*typeName)(void *object);

  // Frees a string this side produced.
  void (*freeString)(const char *text);
  // Frees a list block this side produced.
  void (*freeList)(const PhRustValue *items);
  // Lets go of a value handed over with ownership (PhRustValue::owner).
  void (*releaseObject)(void *owner);

  // A new instance of a reflected type, owned by the caller.
  PhRustValue (*createObject)(const char *typeName, const PhRustValue *args,
                              int32_t argCount);

  // Diagnostics through the engine's log rather than stderr. A panic reaches
  // here too: the script side catches it at the boundary and reports it, since
  // unwinding across this line is undefined behaviour.
  void (*log)(int32_t level, const char *message);
  // What a script printed. Separate from log() because console output arrives
  // in fragments to be assembled into lines. stream: 0 = out, 1 = error.
  void (*output)(int32_t stream, const char *text);
  // log() at a place in a script: a panic's location. `file` is as rustc
  // recorded it, relative to the project when it is not absolute.
  void (*logAt)(int32_t level, const char *file, int32_t line,
                const char *message);

  // Every `object` above is a handle, not the bare pointer: a script keeps what
  // it is handed past the call while the scene may delete the object, and the
  // handle is how every later use finds out (PhScriptHandle). These give it a
  // handle of its own, say whether the object is still there, and say whether
  // two handles are one object.
  void *(*retainObject)(void *object);
  int32_t (*isAlive)(void *object);
  void *(*objectKey)(void *object);

  // A reflected signal of the object behind a handle: `handler` gets `context`
  // and each event (a copy, lent for the call), on the thread that tells.
  // `context` is the engine's from here on: `release` frees it when the
  // connection ends -- disconnected, or gone with its object -- and at once
  // when nothing is connected (0).
  uint64_t (*connectSignal)(void *object, const char *name,
                            void (*handler)(void *context, PhRustValue event),
                            void *context, void (*release)(void *context));
  // Nothing when the object is gone: its signal went with it.
  void (*disconnectSignal)(void *object, const char *name, uint64_t id);
  // Tells a signal the object's script declares. `value` is the caller's.
  void (*emitSignal)(void *object, const char *name, PhRustValue value);
};

// What a compiled script library exports. Resolved by name once per load.
//
// Every one of these is written by the derive macro, not by a script author:
// Rust has no reflection, so what C# discovers at runtime is generated at
// compile time instead. The engine cannot tell the difference.
struct PhRustScriptApi {
  // Checked before anything else is called. A library built against a
  // different revision of this header is refused rather than trusted, because
  // the alternative is a struct layout mismatch that reads as random values.
  uint32_t (*abiVersion)();
  void (*installHost)(const PhRustHostApi *api);

  // Every class this build declares, as JSON. Same shape PhCSharpDomain parses,
  // for the same reason: it is a description, not a call path, so it costs
  // nothing to make it readable.
  char *(*describe)();
  void (*freeString)(char *text);

  // Live objects, keyed by an opaque handle. 0 means none.
  uint64_t (*create)(const char *className, void *host);
  void (*destroy)(uint64_t handle);
  int32_t (*has)(uint64_t handle, const char *name);
  PhRustValue (*get)(uint64_t handle, const char *name);
  int32_t (*set)(uint64_t handle, const char *name, PhRustValue value);
  PhRustValue (*call)(uint64_t handle, const char *name,
                      const PhRustValue *args, int32_t argCount);
  // Frees a value the script side produced, including any block it owns.
  void (*freeValue)(PhRustValue value);

  // --- Signal rate ---------------------------------------------------------
  //
  // A separate, flat surface, and not because the one above is inconvenient:
  // every call up there produces a PhRustValue, and producing one allocates.
  // Allocation inside the device callback is what a dropout sounds like.
  //
  // So nothing here owns anything, nothing here can fail in a way that needs
  // reporting, and none of it touches the handle table. `state` is opaque on
  // the engine's side -- it is whatever audioCreate made.
  //
  // Null when the build declares no audio classes, which is the usual case.
  int32_t (*audioIsProcessor)(const char *className);
  void *(*audioCreate)(const char *className, int32_t sampleRate,
                       int32_t blockSize, int32_t inputChannels,
                       int32_t outputChannels);
  void (*audioDestroy)(void *state);
  void (*audioPrepare)(void *state, int32_t sampleRate, int32_t blockSize,
                       int32_t inputChannels, int32_t outputChannels);
  void (*audioProcess)(void *state, const float *const *input,
                       int32_t inputChannels, float *const *output,
                       int32_t outputChannels, int32_t frames,
                       const float *params, int32_t paramCount);
  void (*audioReset)(void *state);
};

} // extern "C"

// Bumped whenever anything above changes shape. The crate carries the same
// number; a mismatch is reported and the library is not used.
inline constexpr uint32_t kPhRustAbiVersion = 6;
