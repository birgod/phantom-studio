#include "PhDisplay.hpp"
#include <SDL3/SDL.h>

namespace {
PhDisplayInfo describe(SDL_DisplayID id, SDL_DisplayID primaryId) {
  PhDisplayInfo info;
  info.id = id;
  if (const char *name = SDL_GetDisplayName(id))
    info.name = name;
  SDL_Rect bounds{};
  if (SDL_GetDisplayBounds(id, &bounds)) {
    info.x = bounds.x;
    info.y = bounds.y;
    info.width = bounds.w;
    info.height = bounds.h;
  }
  if (const SDL_DisplayMode *mode = SDL_GetDesktopDisplayMode(id))
    info.refreshRate = mode->refresh_rate;
  info.primary = (id == primaryId);
  return info;
}
} // namespace

std::vector<PhDisplayInfo> PhDisplay::list() {
  std::vector<PhDisplayInfo> displays;
  if (!SDL_WasInit(SDL_INIT_VIDEO))
    return displays;

  int count = 0;
  SDL_DisplayID *ids = SDL_GetDisplays(&count);
  if (!ids)
    return displays;

  const SDL_DisplayID primaryId = SDL_GetPrimaryDisplay();
  displays.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i)
    displays.push_back(describe(ids[i], primaryId));
  SDL_free(ids);
  return displays;
}

PhDisplayInfo PhDisplay::primary() {
  if (!SDL_WasInit(SDL_INIT_VIDEO))
    return {};
  const SDL_DisplayID id = SDL_GetPrimaryDisplay();
  if (id == 0)
    return {};
  return describe(id, id);
}
