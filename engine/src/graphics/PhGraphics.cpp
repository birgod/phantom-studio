#include "PhGraphics.hpp"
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

struct PhGraphics::Impl {
  std::thread gpuThread;
  std::queue<PhGpuCommand> commandQueue;
  std::mutex queueMutex;
  std::condition_variable queueCV;
  std::atomic<bool> running{false};
  std::atomic<bool> initialized{false};

  int width = 800;
  int height = 600;

  void *nativeWindow = nullptr;
  void *nativeDisplay = nullptr;
};

PhGraphics::PhGraphics() : PhObject(), _impl(std::make_unique<Impl>()) {
  _impl->running = true;
  _impl->gpuThread = std::thread(&PhGraphics::gpuThreadLoop, this);
}

PhGraphics::~PhGraphics() {
  if (_impl->running) {
    _impl->running = false;
    _impl->queueCV.notify_one();

    if (_impl->gpuThread.joinable()) {
      _impl->gpuThread.join();
    }
  }
}

void PhGraphics::gpuThreadLoop() {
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

  if (_impl->initialized.load(std::memory_order_acquire)) {
    bgfx::shutdown();
    _impl->initialized.store(false, std::memory_order_release);
  }

  SDL_Quit();

  std::cout << "GPU Thread Stopped" << std::endl;
}

void PhGraphics::enqueueCommand(PhGpuCommand &&command) {
  {
    std::lock_guard<std::mutex> lock(_impl->queueMutex);
    _impl->commandQueue.push(std::move(command));
  }
  _impl->queueCV.notify_one();
}
std::future<bool> PhGraphics::initialize(int width, int height) {
  auto promise = std::make_shared<std::promise<bool>>();
  std::future<bool> future = promise->get_future();

  PhGpuCommand command(PhGpuCommand::Type::Immediate);
  command.setExecuteFunc([this, width, height, promise]() {
    _impl->width = width;
    _impl->height = height;

    SDL_Window *window =
        SDL_CreateWindow("PhantomStudio", width, height,
                         SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);

    if (!window) {
      std::cerr << "Failed to create SDL window: " << SDL_GetError()
                << std::endl;
      promise->set_value(false);
      return;
    }

    SDL_PropertiesID props = SDL_GetWindowProperties(window);

#if BX_PLATFORM_LINUX
    _impl->nativeWindow =
        SDL_GetProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
    if (_impl->nativeWindow) {
      _impl->nativeDisplay =
          SDL_GetProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
    } else {
      _impl->nativeDisplay =
          SDL_GetProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
      _impl->nativeWindow = (void *)SDL_GetNumberProperty(
          props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    }
#elif BX_PLATFORM_WINDOWS
    _impl->nativeDisplay = nullptr;
    _impl->nativeWindow =
        SDL_GetProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
#elif BX_PLATFORM_OSX
    _impl->nativeDisplay = nullptr;
    _impl->nativeWindow =
        SDL_GetProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
#endif

    bgfx::Init init;
    init.type = bgfx::RendererType::OpenGL;
    init.resolution.width = static_cast<uint32_t>(width);
    init.resolution.height = static_cast<uint32_t>(height);
    init.resolution.reset = BGFX_RESET_VSYNC;
    init.platformData.ndt = _impl->nativeDisplay;
    init.platformData.nwh = _impl->nativeWindow;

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

std::future<void> PhGraphics::shutdown() {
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

void PhGraphics::submitFrame() {
  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([]() {
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x103030ff, 1.0f,
                       0);
    bgfx::touch(0);
    bgfx::frame();
  });

  _pendingCommands.push_back(std::move(command));
}

void PhGraphics::submitCustomCommand(std::function<void()> func) {
  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc(std::move(func));

  _pendingCommands.push_back(std::move(command));
}

void PhGraphics::flush() {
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

std::future<void> PhGraphics::flushAsync() {
  auto promise = std::make_shared<std::promise<void>>();
  std::future<void> future = promise->get_future();

  PhGpuCommand marker(PhGpuCommand::Type::Deferred);
  marker.setExecuteFunc([promise]() { promise->set_value(); });
  _pendingCommands.push_back(std::move(marker));

  flush();
  return future;
}

bool PhGraphics::isInitialized() const {
  return _impl->initialized.load(std::memory_order_acquire);
}

PH_REGISTRATION {
  PhType<PhGraphics>("PhGraphics")
      .constructor<>()
      .base_class<PhObject>()
      .method("initialize", &PhGraphics::initialize)
      .method("shutdown", &PhGraphics::shutdown)
      .method("submitFrame", &PhGraphics::submitFrame)
      .method("flush", &PhGraphics::flush)
      .method("isInitialized", &PhGraphics::isInitialized);
}
