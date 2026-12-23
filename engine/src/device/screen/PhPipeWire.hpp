#pragma once

#ifdef __linux__

#include <pipewire/pipewire.h>

// PipeWire's library, as the machine has it: opened when it is first asked for,
// so that one without it runs everything else. Named as in its headers.
#define PH_PIPEWIRE_FUNCTIONS(X)                                               \
  X(pw_init)                                                                   \
  X(pw_main_loop_new)                                                          \
  X(pw_main_loop_get_loop)                                                     \
  X(pw_main_loop_destroy)                                                      \
  X(pw_context_new)                                                            \
  X(pw_context_connect_fd)                                                     \
  X(pw_context_destroy)                                                        \
  X(pw_core_disconnect)                                                        \
  X(pw_properties_new_string)                                                  \
  X(pw_stream_new)                                                             \
  X(pw_stream_destroy)                                                         \
  X(pw_stream_add_listener)                                                    \
  X(pw_stream_connect)                                                         \
  X(pw_stream_update_params)                                                   \
  X(pw_stream_dequeue_buffer)                                                  \
  X(pw_stream_queue_buffer)

struct PhPipeWire {
#define PH_PIPEWIRE_MEMBER(name) decltype(&::name) name = nullptr;
  PH_PIPEWIRE_FUNCTIONS(PH_PIPEWIRE_MEMBER)
#undef PH_PIPEWIRE_MEMBER

  // Null when the machine has none.
  static const PhPipeWire *get();
};

#endif
