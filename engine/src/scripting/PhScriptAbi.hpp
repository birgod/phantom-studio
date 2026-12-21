#pragma once

#include <cstdint>

// The C ABI between the engine and a project's scripts, compiled into a library
// it loads (PhScriptLibrary).
//
// Pure C, so that the library may come from any compiler of any language. Each
// language has a mirror of this file, which nothing checks at compile time:
// ph_abi_version is what catches one that has fallen behind.

extern "C" {

// Discriminated value, the C-ABI face of PhVariant. Strings are UTF-8 and owned
// by whoever produced them; the producer frees them.
enum PhScriptValueType : int32_t {
  PhScriptValue_Null = 0,
  PhScriptValue_Bool,
  PhScriptValue_Int,
  PhScriptValue_Double,
  PhScriptValue_String,
  PhScriptValue_Object,
  PhScriptValue_List,
  PhScriptValue_Map,
};

struct PhScriptValue {
  int32_t type;
  int64_t integer;  // Bool and Int; for an Object, the handle (create) of the
                    // library's own script it runs, 0 when there is none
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
  const PhScriptValue *items;
  int32_t count;
};

// What the engine offers a script. Installed into each freshly loaded library
// through ph_install_host: a new generation is a new library with its own
// copy of everything, so it starts out knowing nothing.
struct PhScriptHostApi {
  // Reflection over a live object. `objectType` is its reflected name; null or
  // unknown falls back to treating the pointer as a PhObject.
  PhScriptValue (*getProperty)(void *object, const char *objectType,
                               const char *name);
  int32_t (*setProperty)(void *object, const char *objectType, const char *name,
                         PhScriptValue value);
  PhScriptValue (*callMethod)(void *object, const char *objectType,
                              const char *name, const PhScriptValue *args,
                              int32_t argCount);
  const char *(*typeName)(void *object);

  // Frees a string this side produced.
  void (*freeString)(const char *text);
  // Frees a list block this side produced.
  void (*freeList)(const PhScriptValue *items);
  // Lets go of a value handed over with ownership (PhScriptValue::owner).
  void (*releaseObject)(void *owner);

  // A new instance of a reflected type, owned by the caller.
  PhScriptValue (*createObject)(const char *typeName, const PhScriptValue *args,
                                int32_t argCount);

  // Diagnostics through the engine's log rather than stderr; the message says
  // which language it is of. A panic reaches here too: the script side catches
  // it at the boundary and reports it, since unwinding across this line is
  // undefined behaviour.
  void (*log)(int32_t level, const char *message);
  // What a script of `language` printed. Separate from log() because console
  // output arrives in fragments to be assembled into lines. stream: 0 = out,
  // 1 = error.
  void (*output)(const char *language, int32_t stream, const char *text);
  // log() at a place in a script: a panic's location. `file` is as the
  // compiler recorded it, relative to the project when it is not absolute.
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
                            void (*handler)(void *context, PhScriptValue event),
                            void *context, void (*release)(void *context));
  // Nothing when the object is gone: its signal went with it.
  void (*disconnectSignal)(void *object, const char *name, uint64_t id);
  // Tells a signal the object's script declares. `value` is the caller's.
  void (*emitSignal)(void *object, const char *name, PhScriptValue value);
};

// What a compiled script library exports. Resolved by name once per load.
//
// None of it is written by a script author: the language's own half generates
// it when the scripts are built.
struct PhScriptLibraryApi {
  // Checked before anything else is called. A library built against a
  // different revision of this header is refused rather than trusted, because
  // the alternative is a struct layout mismatch that reads as random values.
  uint32_t (*abiVersion)();
  void (*installHost)(const PhScriptHostApi *api);

  // Every class this build declares, as JSON (phReadScriptDescription).
  char *(*describe)();
  void (*freeString)(char *text);

  // Live objects, keyed by an opaque handle. 0 means none.
  uint64_t (*create)(const char *className, void *host);
  void (*destroy)(uint64_t handle);
  int32_t (*has)(uint64_t handle, const char *name);
  PhScriptValue (*get)(uint64_t handle, const char *name);
  int32_t (*set)(uint64_t handle, const char *name, PhScriptValue value);
  PhScriptValue (*call)(uint64_t handle, const char *name,
                        const PhScriptValue *args, int32_t argCount);
  // Frees a value the script side produced, including any block it owns.
  void (*freeValue)(PhScriptValue value);

  // --- Signal rate ---------------------------------------------------------
  //
  // A separate, flat surface, and not because the one above is inconvenient:
  // every call up there produces a PhScriptValue, and producing one allocates.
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

// Bumped whenever anything above changes shape. A library carrying another
// number is reported and not used.
inline constexpr uint32_t kPhScriptAbiVersion = 7;
