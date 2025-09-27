#include "PhPlatformContext.hpp"
#include "PhPlatformWindow.hpp"
#include <SDL3/SDL.h>
#include <iostream>

struct PhPlatformContext::Impl {
  SDL_GLContext glContext = nullptr;
};

// --- Constructor & Destructor ---
PhPlatformContext::PhPlatformContext(const PhPlatformWindow &window)
    : _impl(std::make_unique<Impl>()) {
  _impl->glContext = SDL_GL_CreateContext(window.getNativeHandle());
  if (!_impl->glContext) {
    std::cerr << "Error: Failed to create GL context: " << SDL_GetError()
              << std::endl;
  }
}

PhPlatformContext::~PhPlatformContext() {
  if (_impl && _impl->glContext) {
    SDL_GL_DestroyContext(_impl->glContext);
  }
}

// --- Move Constructor ---
PhPlatformContext::PhPlatformContext(PhPlatformContext &&) noexcept = default;

// --- Move Assignment ---
PhPlatformContext &
PhPlatformContext::operator=(PhPlatformContext &&) noexcept = default;

// --- Query Methods ---
SDL_GLContextState *PhPlatformContext::getNativeHandle() const {
  return _impl ? _impl->glContext : nullptr;
}

bool PhPlatformContext::isValid() const {
  return _impl && _impl->glContext != nullptr;
}

// --- Context Operations ---
bool PhPlatformContext::makeCurrent(const PhPlatformWindow &window) {
  if (!_impl || !_impl->glContext) {
    return false;
  }

  int result = SDL_GL_MakeCurrent(window.getNativeHandle(), _impl->glContext);
  if (result != 0) {
    std::cerr << "Error: Failed to make context current: " << SDL_GetError()
              << std::endl;
    return false;
  }
  return true;
}

void PhPlatformContext::swapBuffers(const PhPlatformWindow &window) {
  if (_impl && _impl->glContext && window.getNativeHandle()) {
    SDL_GL_SwapWindow(window.getNativeHandle());
  }
}
