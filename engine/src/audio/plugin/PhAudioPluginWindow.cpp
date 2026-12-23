#include "audio/plugin/PhAudioPluginWindow.hpp"

#include <algorithm>

#include <SDL3/SDL.h>

#ifdef __APPLE__
#include <objc/message.h>
#include <objc/runtime.h>
#endif

struct PhAudioPluginWindow::Impl {
  SDL_Window *window = nullptr;
  bool closing = false;
  int width = 0; // as it was last set, or told of
  int height = 0;
};

namespace {

// Called where the events are pumped: the main thread, which is the only one
// here too.
bool SDLCALL watch(void *data, SDL_Event *event) {
  auto *impl = static_cast<PhAudioPluginWindow::Impl *>(data);
  if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
      event->window.windowID == SDL_GetWindowID(impl->window))
    impl->closing = true;
  return true;
}

} // namespace

bool PhAudioPluginWindow::isSupported() {
#if defined(__APPLE__) || defined(_WIN32)
  return true;
#else
  return false;
#endif
}

PhAudioPluginWindow::PhAudioPluginWindow(const std::string &title)
    : _impl(std::make_unique<Impl>()) {
  if (!SDL_WasInit(SDL_INIT_VIDEO))
    return;
  _impl->window = SDL_CreateWindow(title.c_str(), 480, 320, SDL_WINDOW_HIDDEN);
  if (_impl->window)
    SDL_AddEventWatch(watch, _impl.get());
}

PhAudioPluginWindow::~PhAudioPluginWindow() {
  if (!_impl->window)
    return;
  SDL_RemoveEventWatch(watch, _impl.get());
  SDL_DestroyWindow(_impl->window);
}

void *PhAudioPluginWindow::parent() const {
  if (!_impl->window)
    return nullptr;
  const SDL_PropertiesID properties = SDL_GetWindowProperties(_impl->window);
#if defined(__APPLE__)
  void *window = SDL_GetPointerProperty(
      properties, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
  return window ? reinterpret_cast<void *(*)(void *, SEL)>(objc_msgSend)(
                      window, sel_registerName("contentView"))
                : nullptr;
#elif defined(_WIN32)
  return SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER,
                                nullptr);
#else
  (void)properties;
  return nullptr;
#endif
}

void PhAudioPluginWindow::show(PhAudioPluginSize size, bool resizable) {
  if (size.width > 0 && size.height > 0)
    resize(size);
  SDL_SetWindowResizable(_impl->window, resizable);
  SDL_SetWindowPosition(_impl->window, SDL_WINDOWPOS_CENTERED,
                        SDL_WINDOWPOS_CENTERED);
  SDL_ShowWindow(_impl->window);
  raise();
  SDL_GetWindowSize(_impl->window, &_impl->width, &_impl->height);
}

void PhAudioPluginWindow::resize(PhAudioPluginSize size) {
  _impl->width = std::clamp(size.width, 32, 8192);
  _impl->height = std::clamp(size.height, 32, 8192);
  SDL_SetWindowSize(_impl->window, _impl->width, _impl->height);
}

void PhAudioPluginWindow::raise() { SDL_RaiseWindow(_impl->window); }

bool PhAudioPluginWindow::isCloseRequested() const { return _impl->closing; }

std::optional<PhAudioPluginSize> PhAudioPluginWindow::resized() {
  int width = 0;
  int height = 0;
  if (!SDL_GetWindowSize(_impl->window, &width, &height) ||
      (width == _impl->width && height == _impl->height))
    return std::nullopt;
  _impl->width = width;
  _impl->height = height;
  return PhAudioPluginSize{width, height};
}
