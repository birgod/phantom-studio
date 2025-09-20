#include "PhPlatformWindow.hpp"
#include <SDL3/SDL.h>
#include <iostream>
#include <utility>

PhPlatformWindow::PhPlatformWindow(const std::string &title, int width,
                                   int height) {
  // Initialize the SDL video subsystem if it's not already.
  if (SDL_Init(SDL_INIT_VIDEO) < 0) {
    std::cerr << "Error: Failed to initialize SDL video: " << SDL_GetError()
              << std::endl;
    return;
  }

  // Set OpenGL attributes before creating the window.
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

  // Create the window. Start hidden for offscreen rendering.
  _window = SDL_CreateWindow(title.c_str(), width, height,
                             SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!_window) {
    std::cerr << "Error: Failed to create SDL window: " << SDL_GetError()
              << std::endl;
  }
}

PhPlatformWindow::~PhPlatformWindow() {
  if (_window) {
    SDL_DestroyWindow(_window);
  }
  // This is a simple approach; a more complex engine might manage
  // SDL_Quit() at a higher level (e.g., in PhEngine::finalize).
  if (SDL_WasInit(SDL_INIT_VIDEO)) {
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
  }
}

PhPlatformWindow::PhPlatformWindow(PhPlatformWindow &&other) noexcept
    : _window(other._window) {
  other._window = nullptr;
}

PhPlatformWindow &
PhPlatformWindow::operator=(PhPlatformWindow &&other) noexcept {
  if (this != &other) {
    if (_window) {
      SDL_DestroyWindow(_window);
    }
    _window = other._window;
    other._window = nullptr;
  }
  return *this;
}

bool PhPlatformWindow::isValid() const { return _window != nullptr; }

SDL_Window *PhPlatformWindow::getNativeHandle() const { return _window; }
