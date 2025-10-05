#include "PhGpuGraphics.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <atomic>
#include <bgfx/bgfx.h>
#include <bgfx/platform.h>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <queue>
#include <thread>

struct PhGpuGraphics::Impl {
  std::thread gpuThread;
  std::queue<PhGpuCommand> commandQueue;
  std::mutex queueMutex;
  std::condition_variable queueCV;
  std::atomic<bool> running{false};
  std::atomic<bool> initialized{false};

  SDL_Window *window = nullptr;
  SDL_GLContext glContext = nullptr;

  std::unique_ptr<PhGpuContext> context;
};

PhGpuGraphics::PhGpuGraphics() : PhObject(), _impl(std::make_unique<Impl>()) {
  _impl->context = std::make_unique<PhGpuContext>();
  _impl->running = true;
  _impl->gpuThread = std::thread(&PhGpuGraphics::gpuThreadLoop, this);
}

PhGpuGraphics::~PhGpuGraphics() {
  if (_impl->running) {
    _impl->running = false;
    _impl->queueCV.notify_one();

    if (_impl->gpuThread.joinable()) {
      _impl->gpuThread.join();
    }
  }
}

void PhGpuGraphics::gpuThreadLoop() {
  std::cout << "GPU Thread Started" << std::endl;

  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::cerr << "SDL_Init failed: " << SDL_GetError() << std::endl;
    return;
  }

  while (_impl->running.load(std::memory_order_acquire)) {
    std::unique_lock<std::mutex> lock(_impl->queueMutex);

    _impl->queueCV.wait(lock, [this]() {
      return !_impl->commandQueue.empty() ||
             !_impl->running.load(std::memory_order_acquire);
    });

    while (!_impl->commandQueue.empty()) {
      PhGpuCommand command = std::move(_impl->commandQueue.front());
      _impl->commandQueue.pop();

      lock.unlock();
      command.execute();
      lock.lock();
    }
  }

  // Cleanup
  if (_impl->initialized.load(std::memory_order_acquire)) {
    bgfx::shutdown();
    _impl->initialized.store(false, std::memory_order_release);
  }

  if (_impl->glContext) {
    SDL_GL_DestroyContext(_impl->glContext);
    _impl->glContext = nullptr;
  }

  if (_impl->window) {
    SDL_DestroyWindow(_impl->window);
    _impl->window = nullptr;
  }

  SDL_Quit();

  std::cout << "GPU Thread Stopped" << std::endl;
}

void PhGpuGraphics::enqueueCommand(PhGpuCommand &&command) {
  {
    std::lock_guard<std::mutex> lock(_impl->queueMutex);
    _impl->commandQueue.push(std::move(command));
  }
  _impl->queueCV.notify_one();
}
std::future<bool> PhGpuGraphics::initialize(int width, int height) {
  auto promise = std::make_shared<std::promise<bool>>();
  std::future<bool> future = promise->get_future();

  PhGpuCommand command(PhGpuCommand::Type::Immediate);
  command.setExecuteFunc([this, width, height, promise]() {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    _impl->window = SDL_CreateWindow("PhantomStudio", width, height,
                                     SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);

    if (!_impl->window) {
      std::cerr << "Failed to create SDL window: " << SDL_GetError()
                << std::endl;
      promise->set_value(false);
      return;
    }

    _impl->glContext = SDL_GL_CreateContext(_impl->window);
    if (!_impl->glContext) {
      std::cerr << "Failed to create GL context: " << SDL_GetError()
                << std::endl;
      promise->set_value(false);
      return;
    }

    // Update PhGpuContext
    _impl->context->setNativeHandle(_impl->glContext);
    _impl->context->setDimensions(width, height);

    // Get native handles for bgfx
    SDL_PropertiesID props = SDL_GetWindowProperties(_impl->window);
    void *nativeWindow = nullptr;
    void *nativeDisplay = nullptr;

#if BX_PLATFORM_LINUX
    nativeWindow =
        SDL_GetProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
    if (nativeWindow) {
      nativeDisplay =
          SDL_GetProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
    } else {
      nativeDisplay =
          SDL_GetProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
      nativeWindow = (void *)SDL_GetNumberProperty(
          props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    }
#elif BX_PLATFORM_WINDOWS
    nativeDisplay = nullptr;
    nativeWindow =
        SDL_GetProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
#elif BX_PLATFORM_OSX
    nativeDisplay = nullptr;
    nativeWindow =
        SDL_GetProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
#endif

    bgfx::Init init;
    init.type = bgfx::RendererType::OpenGL;
    init.resolution.width = static_cast<uint32_t>(width);
    init.resolution.height = static_cast<uint32_t>(height);
    init.resolution.reset = BGFX_RESET_VSYNC;
    init.platformData.ndt = nativeDisplay;
    init.platformData.nwh = nativeWindow;
    init.platformData.context = _impl->glContext;

    bool success = bgfx::init(init);
    _impl->initialized.store(success, std::memory_order_release);

    if (success) {
      std::cout << "bgfx initialized successfully" << std::endl;
    } else {
      std::cerr << "Failed to initialize bgfx" << std::endl;
    }

    promise->set_value(success);
  });

  enqueueCommand(std::move(command));
  return future;
}

PhGpuContext *PhGpuGraphics::getContext() { return _impl->context.get(); }

const PhGpuContext *PhGpuGraphics::getContext() const {
  return _impl->context.get();
}

std::future<void> PhGpuGraphics::shutdown() {
  auto promise = std::make_shared<std::promise<void>>();
  std::future<void> future = promise->get_future();

  PhGpuCommand command(PhGpuCommand::Type::Immediate);
  command.setExecuteFunc([this, promise]() {
    if (_impl->initialized.load(std::memory_order_acquire)) {
      bgfx::shutdown();
      _impl->initialized.store(false, std::memory_order_release);
      std::cout << "bgfx shutdown" << std::endl;
    }
    promise->set_value();
  });

  enqueueCommand(std::move(command));
  return future;
}

void PhGpuGraphics::submitFrame() {
  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([]() {
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x103030ff, 1.0f,
                       0);
    bgfx::touch(0);
    bgfx::frame();
  });

  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::submitCustomCommand(std::function<void()> func) {
  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc(std::move(func));

  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::flush() {
  if (_pendingCommands.empty()) {
    return;
  }

  {
    std::lock_guard<std::mutex> lock(_impl->queueMutex);
    for (auto &cmd : _pendingCommands) {
      _impl->commandQueue.push(std::move(cmd));
    }
  }

  _pendingCommands.clear();
  _impl->queueCV.notify_one();
}

std::future<void> PhGpuGraphics::flushAsync() {
  auto promise = std::make_shared<std::promise<void>>();
  std::future<void> future = promise->get_future();

  PhGpuCommand marker(PhGpuCommand::Type::Deferred);
  marker.setExecuteFunc([promise]() { promise->set_value(); });
  _pendingCommands.push_back(std::move(marker));

  flush();
  return future;
}

bool PhGpuGraphics::isInitialized() const {
  return _impl->initialized.load(std::memory_order_acquire);
}

PH_REGISTRATION {
  PhType<PhGpuGraphics>("PhGpuGraphics")
      .constructor<>()
      .base_class<PhObject>()
      .method("initialize", &PhGpuGraphics::initialize)
      .method("shutdown", &PhGpuGraphics::shutdown)
      .method("submitFrame", &PhGpuGraphics::submitFrame)
      .method("flush", &PhGpuGraphics::flush)
      .method("getContext", static_cast<PhGpuContext *(PhGpuGraphics::*)()>(
                                &PhGpuGraphics::getContext))
      .method("isInitialized", &PhGpuGraphics::isInitialized);
}
