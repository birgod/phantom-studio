#include "PhWindow.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>

struct PhWindow::Impl {
  SDL_Window *window = nullptr;
  std::string title;
  int width = 0;
  int height = 0;
  bool visible = false;
};

PhWindow::PhWindow() : PhObject(), _impl(std::make_unique<Impl>()) {}

PhWindow::PhWindow(int width, int height, const std::string &title, bool hidden)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  create(width, height, title, hidden);
}

PhWindow::~PhWindow() { destroy(); }

PhWindow::PhWindow(PhWindow &&) noexcept = default;
PhWindow &PhWindow::operator=(PhWindow &&) noexcept = default;

void PhWindow::create(int width, int height, const std::string &title,
                      bool hidden) {
  destroy();

  SDL_WindowFlags flags = 0;
  if (hidden) {
    flags |= SDL_WINDOW_HIDDEN;
  }

  _impl->window = SDL_CreateWindow(title.c_str(), width, height, flags);
  if (_impl->window) {
    _impl->title = title;
    _impl->width = width;
    _impl->height = height;
    _impl->visible = !hidden;
  }
}

void PhWindow::destroy() {
  if (_impl->window) {
    SDL_DestroyWindow(_impl->window);
    _impl->window = nullptr;
    _impl->title.clear();
    _impl->width = 0;
    _impl->height = 0;
    _impl->visible = false;
  }
}

bool PhWindow::isValid() const { return _impl->window != nullptr; }

void PhWindow::setTitle(const std::string &title) {
  _impl->title = title;
  if (_impl->window) {
    SDL_SetWindowTitle(_impl->window, title.c_str());
  }
}

void PhWindow::resize(int width, int height) {
  _impl->width = width;
  _impl->height = height;
  if (_impl->window) {
    SDL_SetWindowSize(_impl->window, width, height);
  }
}

void PhWindow::show() {
  _impl->visible = true;
  if (_impl->window) {
    SDL_ShowWindow(_impl->window);
  }
}

void PhWindow::hide() {
  _impl->visible = false;
  if (_impl->window) {
    SDL_HideWindow(_impl->window);
  }
}

int PhWindow::width() const { return _impl->width; }

int PhWindow::height() const { return _impl->height; }

const std::string &PhWindow::title() const { return _impl->title; }

bool PhWindow::isVisible() const { return _impl->visible; }

void PhWindow::setFullscreen(bool enabled) {
  if (_impl->window)
    SDL_SetWindowFullscreen(_impl->window, enabled);
}

bool PhWindow::isFullscreen() const {
  return _impl->window &&
         (SDL_GetWindowFlags(_impl->window) & SDL_WINDOW_FULLSCREEN) != 0;
}

void PhWindow::moveToDisplay(uint32_t displayId) {
  if (!_impl->window)
    return;
  const int pos = static_cast<int>(SDL_WINDOWPOS_CENTERED_DISPLAY(displayId));
  SDL_SetWindowPosition(_impl->window, pos, pos);
}

void *PhWindow::nativeWindow() const { return _impl->window; }

PH_REGISTRATION {
  PhType<PhWindow>("PhWindow")
      .module("Phantom.Os")
      .constructor<>()
      .constructor<int, int>()
      .constructor<int, int, std::string>()
      .constructor<int, int, std::string, bool>()
      .base_class<PhObject>()
      .method(
          "create",
          static_cast<void (PhWindow::*)(int, int, const std::string &, bool)>(
              &PhWindow::create))
      .method("destroy", &PhWindow::destroy)
      .readonly_property("valid", &PhWindow::isValid)
      .readonly_property("width", &PhWindow::width)
      .readonly_property("height", &PhWindow::height)
      .readonly_property("title", &PhWindow::title)
      .readonly_property("visible", &PhWindow::isVisible)
      .method("setTitle", &PhWindow::setTitle)
      .method("resize", &PhWindow::resize)
      .method("show", &PhWindow::show)
      .method("hide", &PhWindow::hide);
}
