#include "abi.h"

PhScriptHostApi ph_host;

// In signal.go.
void ph_heard(uintptr_t handler, PhScriptValue event);
void ph_unheard(uintptr_t handler);

static void heard(void *context, PhScriptValue event) {
  ph_heard((uintptr_t)context, event);
}
static void unheard(void *context) { ph_unheard((uintptr_t)context); }

uint64_t ph_host_connect(void *object, const char *name, uintptr_t handler) {
  return ph_host.connectSignal(object, name, heard, (void *)handler, unheard);
}
