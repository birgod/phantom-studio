#include "PhGraphicsServer.hpp"
#include "PhPlatformContext.hpp"
#include "PhPlatformWindow.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <bgfx/bgfx.h>
#include <bgfx/platform.h>
#include <iostream>

// Platform data helper
struct SdlPlatformData {
  void *ndt;
  void *nwh;
};

// Platform-specific native handle retrieval
static void getNativeHandles(SDL_Window *window, SdlPlatformData &pd) {
  SDL_PropertiesID props = SDL_GetWindowProperties(window);

#if BX_PLATFORM_LINUX
  pd.nwh =
      SDL_GetProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
  if (pd.nwh) {
    pd.ndt =
        SDL_GetProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
  } else {
    pd.ndt = SDL_GetProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    pd.nwh = (void *)SDL_GetNumberProperty(
        props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
  }
#elif BX_PLATFORM_WINDOWS
  pd.ndt = nullptr;
  pd.nwh = SDL_GetProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
#elif BX_PLATFORM_OSX
  pd.ndt = nullptr;
  pd.nwh = SDL_GetProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
#else
  pd.ndt = nullptr;
  pd.nwh = nullptr;
#endif
}

struct PhGraphicsServer::Impl {
  std::unique_ptr<PhPlatformWindow> window;
  std::unique_ptr<PhPlatformContext> glContext;
  bool initialized = false;
  int width = 800;
  int height = 600;
  bool vsyncEnabled = true;

  // bgfx specific
  bgfx::Init bgfxInit;

  bool initializeBgfx() {
    if (!window || !glContext) {
      return false;
    }

    // Get native handles
    SdlPlatformData platformData = {};
    getNativeHandles(window->getNativeHandle(), platformData);

    // Configure bgfx
    bgfxInit.type = bgfx::RendererType::OpenGL;
    bgfxInit.resolution.width = static_cast<uint32_t>(width);
    bgfxInit.resolution.height = static_cast<uint32_t>(height);
    bgfxInit.resolution.reset =
        vsyncEnabled ? BGFX_RESET_VSYNC : BGFX_RESET_NONE;

    bgfxInit.platformData.ndt = platformData.ndt;
    bgfxInit.platformData.nwh = platformData.nwh;
    bgfxInit.platformData.context = glContext->getNativeHandle();

    return bgfx::init(bgfxInit);
  }
};

// --- Constructor & Destructor ---
PhGraphicsServer::PhGraphicsServer() : _impl(std::make_unique<Impl>()) {}

PhGraphicsServer::~PhGraphicsServer() { finalize(); }

// --- Interface Implementation ---
bool PhGraphicsServer::initialize() {
  if (_impl->initialized) {
    std::cerr << "Error: PhGraphicsServer already initialized." << std::endl;
    return false;
  }

  std::cout << "PhGraphicsServer Initializing..." << std::endl;

  // Create window
  _impl->window = std::make_unique<PhPlatformWindow>(
      "PhantomStudio", _impl->width, _impl->height);
  if (!_impl->window->isValid()) {
    std::cerr << "Error: PhPlatformWindow creation failed." << std::endl;
    return false;
  }

  // Create OpenGL context
  _impl->glContext = std::make_unique<PhPlatformContext>(*_impl->window);
  if (!_impl->glContext->isValid()) {
    std::cerr << "Error: PhPlatformContext creation failed." << std::endl;
    return false;
  }

  // Make context current
  if (!_impl->glContext->makeCurrent(*_impl->window)) {
    std::cerr << "Error: Failed to make GL context current." << std::endl;
    return false;
  }

  // Initialize bgfx
  if (!_impl->initializeBgfx()) {
    std::cerr << "Error: Failed to initialize bgfx." << std::endl;
    return false;
  }

  _impl->initialized = true;
  std::cout << "PhGraphicsServer Initialized Successfully." << std::endl;
  return true;
}

void PhGraphicsServer::finalize() {
  if (!_impl->initialized) {
    return;
  }

  std::cout << "PhGraphicsServer Finalizing..." << std::endl;

  // Shutdown bgfx
  bgfx::shutdown();

  // RAII: Smart pointers automatically clean up
  _impl->glContext.reset();
  _impl->window.reset();

  _impl->initialized = false;
  std::cout << "PhGraphicsServer Finalized." << std::endl;
}

// --- Rendering ---
void PhGraphicsServer::render() {
  if (!_impl->initialized) {
    return;
  }

  bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x103030ff, 1.0f,
                     0);
  bgfx::touch(0);
  bgfx::frame();
}

// --- Graphics Settings ---
void PhGraphicsServer::setResolution(int width, int height) {
  _impl->width = width;
  _impl->height = height;

  if (_impl->initialized && _impl->window) {
    _impl->window->resize(width, height);
    bgfx::reset(static_cast<uint32_t>(width), static_cast<uint32_t>(height),
                _impl->vsyncEnabled ? BGFX_RESET_VSYNC : BGFX_RESET_NONE);
  }
}

void PhGraphicsServer::setVSync(bool enabled) {
  _impl->vsyncEnabled = enabled;

  if (_impl->initialized) {
    bgfx::reset(static_cast<uint32_t>(_impl->width),
                static_cast<uint32_t>(_impl->height),
                enabled ? BGFX_RESET_VSYNC : BGFX_RESET_NONE);
  }
}

bool PhGraphicsServer::isInitialized() const { return _impl->initialized; }

// --- Registration ---
PH_REGISTRATION {
  PhType<PhGraphicsServer>("PhGraphicsServer")
      .constructor<>()
      .base_class<PhObject>()
      .base_class<PhServerInterface>()
      .method("initialize", &PhGraphicsServer::initialize)
      .method("finalize", &PhGraphicsServer::finalize)
      .method("render", &PhGraphicsServer::render)
      .method("setResolution", &PhGraphicsServer::setResolution)
      .method("setVSync", &PhGraphicsServer::setVSync)
      .method("isInitialized", &PhGraphicsServer::isInitialized);
}
