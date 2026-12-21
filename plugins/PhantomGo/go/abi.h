// The C ABI, mirroring the engine's PhScriptAbi.hpp field for field. Nothing
// checks the two against each other when they are compiled: PH_ABI_VERSION is
// what catches one that has fallen behind.
#pragma once

#include <stdint.h>
#include <stdlib.h>

#define PH_ABI_VERSION 7

enum {
  PH_VALUE_NULL = 0,
  PH_VALUE_BOOL,
  PH_VALUE_INT,
  PH_VALUE_DOUBLE,
  PH_VALUE_STRING,
  PH_VALUE_OBJECT,
  PH_VALUE_LIST,
  PH_VALUE_MAP,
};

typedef struct PhScriptValue {
  int32_t type;
  int64_t integer;
  double number;
  const char *text;
  void *object;
  const char *typeName;
  void *owner;
  const struct PhScriptValue *items;
  int32_t count;
} PhScriptValue;

typedef struct PhScriptHostApi {
  PhScriptValue (*getProperty)(void *, const char *, const char *);
  int32_t (*setProperty)(void *, const char *, const char *, PhScriptValue);
  PhScriptValue (*callMethod)(void *, const char *, const char *,
                              const PhScriptValue *, int32_t);
  const char *(*typeName)(void *);
  void (*freeString)(const char *);
  void (*freeList)(const PhScriptValue *);
  void (*releaseObject)(void *);
  PhScriptValue (*createObject)(const char *, const PhScriptValue *, int32_t);
  void (*log)(int32_t, const char *);
  void (*output)(const char *, int32_t, const char *);
  void (*logAt)(int32_t, const char *, int32_t, const char *);
  void *(*retainObject)(void *);
  int32_t (*isAlive)(void *);
  void *(*objectKey)(void *);
  uint64_t (*connectSignal)(void *, const char *,
                            void (*)(void *, PhScriptValue), void *,
                            void (*)(void *));
  void (*disconnectSignal)(void *, const char *, uint64_t);
  void (*emitSignal)(void *, const char *, PhScriptValue);
} PhScriptHostApi;

// Go calls a C function by name only, and hands over a number where C has a
// pointer to whatever it likes.
uint64_t ph_host_connect(void *object, const char *name, uintptr_t handler);

// The engine's side, set by ph_install_host before anything else is called.
extern PhScriptHostApi ph_host;

static inline PhScriptValue ph_host_get(void *object, const char *type,
                                        const char *name) {
  return ph_host.getProperty(object, type, name);
}
static inline int32_t ph_host_set(void *object, const char *type,
                                  const char *name, PhScriptValue value) {
  return ph_host.setProperty(object, type, name, value);
}
static inline PhScriptValue ph_host_call(void *object, const char *type,
                                         const char *name,
                                         const PhScriptValue *args,
                                         int32_t count) {
  return ph_host.callMethod(object, type, name, args, count);
}
static inline const char *ph_host_type_name(void *object) {
  return ph_host.typeName(object);
}
static inline void ph_host_free_string(const char *text) {
  ph_host.freeString(text);
}
static inline void ph_host_free_list(const PhScriptValue *items) {
  ph_host.freeList(items);
}
static inline void ph_host_release(void *object) {
  ph_host.releaseObject(object);
}
static inline PhScriptValue
ph_host_create(const char *type, const PhScriptValue *args, int32_t count) {
  return ph_host.createObject(type, args, count);
}
static inline void ph_host_log(int32_t level, const char *text) {
  ph_host.log(level, text);
}
static inline void ph_host_output(int32_t stream, const char *text) {
  ph_host.output("go", stream, text);
}
static inline void ph_host_log_at(int32_t level, const char *file, int32_t line,
                                  const char *text) {
  ph_host.logAt(level, file, line, text);
}
static inline void *ph_host_retain(void *object) {
  return ph_host.retainObject(object);
}
static inline int32_t ph_host_is_alive(void *object) {
  return ph_host.isAlive(object);
}
static inline void *ph_host_key(void *object) {
  return ph_host.objectKey(object);
}
static inline void ph_host_disconnect(void *object, const char *name,
                                      uint64_t id) {
  ph_host.disconnectSignal(object, name, id);
}
static inline void ph_host_emit(void *object, const char *name,
                                PhScriptValue value) {
  ph_host.emitSignal(object, name, value);
}
