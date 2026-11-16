#include "os/PhCursor.hpp"

#include <array>

#include <SDL3/SDL.h>

namespace {

SDL_SystemCursor toSdl(PhCursorShape shape) {
  switch (shape) {
  case PhCursorShape::Move:
    return SDL_SYSTEM_CURSOR_MOVE;
  case PhCursorShape::Rotate:
    return SDL_SYSTEM_CURSOR_CROSSHAIR;
  case PhCursorShape::ResizeNWSE:
    return SDL_SYSTEM_CURSOR_NWSE_RESIZE;
  case PhCursorShape::ResizeNESW:
    return SDL_SYSTEM_CURSOR_NESW_RESIZE;
  case PhCursorShape::ResizeH:
    return SDL_SYSTEM_CURSOR_EW_RESIZE;
  case PhCursorShape::ResizeV:
    return SDL_SYSTEM_CURSOR_NS_RESIZE;
  case PhCursorShape::Default:
  default:
    return SDL_SYSTEM_CURSOR_DEFAULT;
  }
}

// System cursors are process-global and cached lazily on first use.
SDL_Cursor *cursorFor(PhCursorShape shape) {
  static std::array<SDL_Cursor *, SDL_SYSTEM_CURSOR_COUNT> cache{};
  if (!SDL_WasInit(SDL_INIT_VIDEO))
    return nullptr;
  SDL_SystemCursor id = toSdl(shape);
  if (!cache[id])
    cache[id] = SDL_CreateSystemCursor(id);
  return cache[id];
}

} // namespace

namespace PhCursor {

void set(PhCursorShape shape) {
  if (SDL_Cursor *c = cursorFor(shape))
    SDL_SetCursor(c);
}

void reset() { set(PhCursorShape::Default); }

} // namespace PhCursor
