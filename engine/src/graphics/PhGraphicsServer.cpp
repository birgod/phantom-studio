#include "PhGraphicsServer.hpp"
#include <bgfx/bgfx.h>
#include <bgfx/platform.h>
#include <iostream>

#include <SDL3/SDL.h>

// Helper struct to hold platform data from SDL
struct SdlPlatformData {
  void *ndt; // Native Display Type
  void *nwh; // Native Window Handle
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

PH_REGISTER_CLASS(PhGraphicsServer)

PhGraphicsServer::PhGraphicsServer() {}

PhGraphicsServer::~PhGraphicsServer() { finalize(); }

bool PhGraphicsServer::initialize() {
  // 1. Initialize SDL Video
  if (SDL_Init(SDL_INIT_VIDEO) < 0) {
    std::cerr << "Error: Failed to initialize SDL: " << SDL_GetError()
              << std::endl;
    return false;
  }

  // 2. Set OpenGL attributes for the context
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

  // 3. Create a hidden window to host the GL context
  _window = SDL_CreateWindow("PhantasmaHeadless", 800, 600,
                             SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!_window) {
    std::cerr << "Error: Failed to create SDL hidden window: " << SDL_GetError()
              << std::endl;
    SDL_Quit();
    return false;
  }

  // 4. Create the OpenGL context
  _glContext = SDL_GL_CreateContext(_window);
  if (!_glContext) {
    std::cerr << "Error: Failed to create GL context: " << SDL_GetError()
              << std::endl;
    SDL_DestroyWindow(_window);
    SDL_Quit();
    return false;
  }
  SDL_GL_MakeCurrent(_window, _glContext);

  // 5. Get native handles for bgfx
  SdlPlatformData platformData = {};
  getNativeHandles(_window, platformData);

  // 6. Initialize bgfx
  bgfx::Init init;
  init.type = bgfx::RendererType::OpenGL;
  init.resolution.width = 800;
  init.resolution.height = 600;
  init.resolution.reset = BGFX_RESET_NONE;

  init.platformData.ndt = platformData.ndt;
  init.platformData.nwh = platformData.nwh;
  init.platformData.context = _glContext;

  std::cout << "PhGraphicsServer Initializing with SDL3..." << std::endl;
  if (!bgfx::init(init)) {
    std::cerr << "Error: Failed to initialize bgfx." << std::endl;
    SDL_GL_DestroyContext(_glContext);
    SDL_DestroyWindow(_window);
    SDL_Quit();
    return false;
  }

  std::cout << "PhGraphicsServer Initialized Successfully." << std::endl;
  return true;
}

void PhGraphicsServer::finalize() {

  bgfx::shutdown();

  if (_glContext) {
    SDL_GL_DestroyContext(_glContext);
    _glContext = nullptr;
  }

  if (_window) {
    SDL_DestroyWindow(_window);
    _window = nullptr;
  }

  if (SDL_WasInit(0) != 0) {
    SDL_Quit();
  }

  std::cout << "PhGraphicsServer Finalized." << std::endl;
}

void PhGraphicsServer::render() {

  bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x103030ff, 1.0f,
                     0);
  bgfx::touch(0);
  bgfx::frame();
  std::cout << "PhGraphicsServer rendering frame..." << std::endl;
}
