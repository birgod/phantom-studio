#include "PhGraphicsServer.hpp"
#include "PhPlatformContext.hpp"
#include "PhPlatformWindow.hpp" // Include the new wrapper classes
#include "PhReflection.hpp"
#include <bgfx/bgfx.h>
#include <bgfx/platform.h>
#include <iostream>

#include <SDL3/SDL.h> // Still needed for getNativeHandles helper

PH_REGISTRATION {
  PhType<PhGraphicsServer>("PhGraphicsServer")
      .constructor<>()
      .base_class<PhObject>()
      .base_class<PhServerInterface>()
      .method("initialize", &PhGraphicsServer::initialize)
      .method("finalize", &PhGraphicsServer::finalize)
      .method("render", &PhGraphicsServer::render);
}

// Helper struct and getNativeHandles function remain the same as before...
struct SdlPlatformData {
  void *ndt;
  void *nwh;
};

// --- Platform-specific implementation using the new SDL3 Properties API ---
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

// --- Class Implementation ---

PhGraphicsServer::PhGraphicsServer() {}
PhGraphicsServer::~PhGraphicsServer() { finalize(); }

bool PhGraphicsServer::initialize() {
  // 1. Create window and context using the RAII wrappers.
  //    SDL_Init is handled inside the PhPlatformWindow constructor.
  _window = std::make_unique<PhPlatformWindow>("PhantasmaHeadless", 800, 600);
  if (!_window->isValid()) {
    std::cerr << "Error: PhPlatformWindow creation failed." << std::endl;
    return false;
  }

  _glContext = std::make_unique<PhPlatformContext>(*_window);
  if (!_glContext->getNativeHandle()) {
    std::cerr << "Error: PhPlatformContext creation failed." << std::endl;
    return false;
  }

  SDL_GL_MakeCurrent(_window->getNativeHandle(), _glContext->getNativeHandle());

  // 2. Get native handles for bgfx
  SdlPlatformData platformData = {};
  getNativeHandles(_window->getNativeHandle(), platformData);

  // 3. Initialize bgfx
  bgfx::Init init;
  init.type = bgfx::RendererType::OpenGL;
  init.resolution.width = 800;
  init.resolution.height = 600;
  init.resolution.reset = BGFX_RESET_NONE;

  init.platformData.ndt = platformData.ndt;
  init.platformData.nwh = platformData.nwh;
  init.platformData.context = _glContext->getNativeHandle();

  std::cout << "PhGraphicsServer Initializing with SDL3 wrappers..."
            << std::endl;
  if (!bgfx::init(init)) {
    std::cerr << "Error: Failed to initialize bgfx." << std::endl;
    // smart pointers will automatically clean up window and context on return
    return false;
  }

  std::cout << "PhGraphicsServer Initialized Successfully." << std::endl;
  return true;
}

void PhGraphicsServer::finalize() {

  bgfx::shutdown();

  // RAII: Resetting the smart pointers automatically calls the destructors
  // of PhPlatformContext and PhPlatformWindow, which in turn call
  // SDL_GL_DestroyContext and SDL_DestroyWindow.
  _glContext.reset();
  _window.reset();

  // SDL_Quit is now handled by the PhPlatformWindow destructor.
  std::cout << "PhGraphicsServer Finalized." << std::endl;
}

void PhGraphicsServer::render() {

  bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x103030ff, 1.0f,
                     0);
  bgfx::touch(0);
  bgfx::frame();
  std::cout << "PhGraphicsServer rendering frame..." << std::endl;
}
