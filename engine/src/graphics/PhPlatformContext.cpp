#include "PhPlatformContext.hpp"
#include "PhPlatformWindow.hpp" // Now include the full header for implementation.
#include <SDL3/SDL.h>
#include <iostream>
#include <utility>

PhPlatformContext::PhPlatformContext(const PhPlatformWindow &window) {
  _glContext = SDL_GL_CreateContext(window.getNativeHandle());
  if (!_glContext) {
    // In a real application, throwing an exception might be better.
    std::cerr << "Error: Failed to create GL context: " << SDL_GetError()
              << std::endl;
  }
}

PhPlatformContext::~PhPlatformContext() {
  if (_glContext) {
    SDL_GL_DestroyContext(_glContext);
  }
}

PhPlatformContext::PhPlatformContext(PhPlatformContext &&other) noexcept
    : _glContext(other._glContext) {
  other._glContext = nullptr; // Null out the other handle
}

PhPlatformContext &
PhPlatformContext::operator=(PhPlatformContext &&other) noexcept {
  if (this != &other) {
    if (_glContext) {
      SDL_GL_DestroyContext(_glContext);
    }
    _glContext = other._glContext;
    other._glContext = nullptr;
  }
  return *this;
}

SDL_GLContext PhPlatformContext::getNativeHandle() const { return _glContext; }
