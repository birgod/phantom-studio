#include "PhGpuWindow.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>

struct PhGpuWindow::Impl {
  SDL_Window *window = nullptr;
  std::string title;
  int width = 0;
  int height = 0;
  bool visible = false;
};

PhGpuWindow::PhGpuWindow() : PhObject(), _impl(std::make_unique<Impl>()) {}

PhGpuWindow::PhGpuWindow(int width, int height, const std::string &title,
                         bool hidden)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  create(width, height, title, hidden);
}

PhGpuWindow::~PhGpuWindow() { destroy(); }

PhGpuWindow::PhGpuWindow(PhGpuWindow &&) noexcept = default;
PhGpuWindow &PhGpuWindow::operator=(PhGpuWindow &&) noexcept = default;

void PhGpuWindow::create(int width, int height, const std::string &title,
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

void PhGpuWindow::destroy() {
  if (_impl->window) {
    SDL_DestroyWindow(_impl->window);
    _impl->window = nullptr;
    _impl->title.clear();
    _impl->width = 0;
    _impl->height = 0;
    _impl->visible = false;
  }
}

bool PhGpuWindow::isValid() const { return _impl->window != nullptr; }

void PhGpuWindow::setTitle(const std::string &title) {
  _impl->title = title;
  if (_impl->window) {
    SDL_SetWindowTitle(_impl->window, title.c_str());
  }
}

void PhGpuWindow::resize(int width, int height) {
  _impl->width = width;
  _impl->height = height;
  if (_impl->window) {
    SDL_SetWindowSize(_impl->window, width, height);
  }
}

void PhGpuWindow::show() {
  _impl->visible = true;
  if (_impl->window) {
    SDL_ShowWindow(_impl->window);
  }
}

void PhGpuWindow::hide() {
  _impl->visible = false;
  if (_impl->window) {
    SDL_HideWindow(_impl->window);
  }
}

int PhGpuWindow::width() const { return _impl->width; }

int PhGpuWindow::height() const { return _impl->height; }

const std::string &PhGpuWindow::title() const { return _impl->title; }

bool PhGpuWindow::isVisible() const { return _impl->visible; }

PH_REGISTRATION {
  PhType<PhGpuWindow>("PhGpuWindow")
      .constructor<>()
      .constructor<int, int>()
      .constructor<int, int, std::string>()
      .constructor<int, int, std::string, bool>()
      .base_class<PhObject>()
      .method("create",
              static_cast<void (PhGpuWindow::*)(int, int, const std::string &,
                                                bool)>(&PhGpuWindow::create))
      .method("destroy", &PhGpuWindow::destroy)
      .readonly_property("valid", &PhGpuWindow::isValid)
      .readonly_property("width", &PhGpuWindow::width)
      .readonly_property("height", &PhGpuWindow::height)
      .readonly_property("title", &PhGpuWindow::title)
      .readonly_property("visible", &PhGpuWindow::isVisible)
      .method("setTitle", &PhGpuWindow::setTitle)
      .method("resize", &PhGpuWindow::resize)
      .method("show", &PhGpuWindow::show)
      .method("hide", &PhGpuWindow::hide);
}
