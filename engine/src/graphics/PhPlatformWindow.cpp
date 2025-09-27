#include "PhPlatformWindow.hpp"
#include <SDL3/SDL.h>
#include <iostream>

struct PhPlatformWindow::Impl {
  SDL_Window *window = nullptr;
  std::string title;
  int width = 0;
  int height = 0;
  static bool sdlVideoInitialized;

  // Initialize SDL if needed
  bool initializeSDL() {
    if (!sdlVideoInitialized && SDL_Init(SDL_INIT_VIDEO) < 0) {
      std::cerr << "Error: Failed to initialize SDL video: " << SDL_GetError()
                << std::endl;
      return false;
    }
    sdlVideoInitialized = true;
    return true;
  }

  // Set OpenGL attributes
  void setupOpenGLAttributes() {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  }
};

// Static member initialization
bool PhPlatformWindow::Impl::sdlVideoInitialized = false;

// --- Constructor & Destructor ---
PhPlatformWindow::PhPlatformWindow(const std::string &title, int width,
                                   int height)
    : _impl(std::make_unique<Impl>()) {
  _impl->title = title;
  _impl->width = width;
  _impl->height = height;

  if (!_impl->initializeSDL()) {
    return;
  }

  _impl->setupOpenGLAttributes();

  // Create the window. Start hidden for offscreen rendering.
  _impl->window = SDL_CreateWindow(title.c_str(), width, height,
                                   SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!_impl->window) {
    std::cerr << "Error: Failed to create SDL window: " << SDL_GetError()
              << std::endl;
  }
}

PhPlatformWindow::~PhPlatformWindow() {
  if (_impl && _impl->window) {
    SDL_DestroyWindow(_impl->window);
  }
  // Manage SDL_Quit at a higher level in production code
  if (_impl && _impl->sdlVideoInitialized && SDL_WasInit(SDL_INIT_VIDEO)) {
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    _impl->sdlVideoInitialized = false;
  }
}

// --- Move Constructor ---
PhPlatformWindow::PhPlatformWindow(PhPlatformWindow &&) noexcept = default;

// --- Move Assignment ---
PhPlatformWindow &
PhPlatformWindow::operator=(PhPlatformWindow &&) noexcept = default;

// --- Query Methods ---
bool PhPlatformWindow::isValid() const {
  return _impl && _impl->window != nullptr;
}

SDL_Window *PhPlatformWindow::getNativeHandle() const {
  return _impl ? _impl->window : nullptr;
}

int PhPlatformWindow::getWidth() const { return _impl ? _impl->width : 0; }

int PhPlatformWindow::getHeight() const { return _impl ? _impl->height : 0; }

const std::string &PhPlatformWindow::getTitle() const {
  static const std::string empty;
  return _impl ? _impl->title : empty;
}

// --- Window Operations ---
void PhPlatformWindow::setTitle(const std::string &title) {
  if (_impl && _impl->window) {
    _impl->title = title;
    SDL_SetWindowTitle(_impl->window, title.c_str());
  }
}

void PhPlatformWindow::resize(int width, int height) {
  if (_impl && _impl->window) {
    _impl->width = width;
    _impl->height = height;
    SDL_SetWindowSize(_impl->window, width, height);
  }
}

void PhPlatformWindow::show() {
  if (_impl && _impl->window) {
    SDL_ShowWindow(_impl->window);
  }
}

void PhPlatformWindow::hide() {
  if (_impl && _impl->window) {
    SDL_HideWindow(_impl->window);
  }
}
