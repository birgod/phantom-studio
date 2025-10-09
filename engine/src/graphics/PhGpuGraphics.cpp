#include "PhGpuGraphics.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <atomic>
#include <bgfx/bgfx.h>
#include <bgfx/platform.h>
#include <condition_variable>
#include <cstring>
#include <iostream>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>

namespace {
struct TextureResource {
  bgfx::TextureHandle bgfxHandle = BGFX_INVALID_HANDLE;
  PhGpuResourceState state = PhGpuResourceState::Pending;
  int width = 0;
  int height = 0;
  PhGpuTexture::Format format = PhGpuTexture::Format::Unknown;
  PhGpuTexture::Usage usage = PhGpuTexture::Usage::None;

  std::promise<void> readyPromise;
  std::shared_future<void> readyFuture;

  TextureResource() { readyFuture = readyPromise.get_future().share(); }
};

struct FrameBufferResource {
  bgfx::FrameBufferHandle bgfxHandle = BGFX_INVALID_HANDLE;
  PhGpuResourceState state = PhGpuResourceState::Pending;
  PhGpuHandle colorTextureHandle;
  PhGpuHandle depthTextureHandle;

  std::promise<void> readyPromise;
  std::shared_future<void> readyFuture;

  FrameBufferResource() { readyFuture = readyPromise.get_future().share(); }
};

struct ContextResource {
  SDL_GLContext glContext = nullptr;
  PhGpuHandle windowHandle;
  PhGpuResourceState state = PhGpuResourceState::Pending;
  bool isMain = false;

  std::promise<void> readyPromise;
  std::shared_future<void> readyFuture;

  ContextResource() { readyFuture = readyPromise.get_future().share(); }
};

struct WindowResource {
  SDL_Window *window = nullptr;
  PhGpuHandle contextHandle;
  PhGpuResourceState state = PhGpuResourceState::Pending;

  std::string title;
  int width = 0;
  int height = 0;
  bool hidden = false;

  std::promise<void> readyPromise;
  std::shared_future<void> readyFuture;

  WindowResource() { readyFuture = readyPromise.get_future().share(); }
};

bgfx::TextureFormat::Enum convertFormat(PhGpuTexture::Format format) {
  switch (format) {
  case PhGpuTexture::Format::R8:
    return bgfx::TextureFormat::R8;
  case PhGpuTexture::Format::RGB8:
    return bgfx::TextureFormat::RGB8;
  case PhGpuTexture::Format::RGBA8:
    return bgfx::TextureFormat::RGBA8;
  case PhGpuTexture::Format::R16F:
    return bgfx::TextureFormat::R16F;
  case PhGpuTexture::Format::RGBA16F:
    return bgfx::TextureFormat::RGBA16F;
  case PhGpuTexture::Format::R32F:
    return bgfx::TextureFormat::R32F;
  case PhGpuTexture::Format::RGBA32F:
    return bgfx::TextureFormat::RGBA32F;
  case PhGpuTexture::Format::D24S8:
    return bgfx::TextureFormat::D24S8;
  default:
    return bgfx::TextureFormat::RGBA8;
  }
}

uint64_t convertUsageFlags(PhGpuTexture::Usage usage) {
  uint64_t flags = BGFX_TEXTURE_NONE;

  if (usage & PhGpuTexture::Usage::RenderTarget) {
    flags |= BGFX_TEXTURE_RT;
  }
  if (usage & PhGpuTexture::Usage::Compute) {
    flags |= BGFX_TEXTURE_COMPUTE_WRITE;
  }

  return flags;
}
} // namespace

struct PhGpuGraphics::Impl {
  std::thread gpuThread;
  std::queue<PhGpuCommand> commandQueue;
  std::mutex queueMutex;
  std::condition_variable queueCV;
  std::atomic<bool> running{false};
  std::atomic<bool> initialized{false};

  SDL_Window *window = nullptr;
  SDL_GLContext glContext = nullptr;

  std::unique_ptr<PhGpuContext> mainContext;
  PhGpuHandle mainWindowHandle;
  PhGpuHandle mainContextHandle;

  std::unordered_map<uint64_t, WindowResource> windows;
  std::unordered_map<uint64_t, ContextResource> contexts;
  std::unordered_map<uint64_t, TextureResource> textures;
  std::unordered_map<uint64_t, FrameBufferResource> frameBuffers;
  mutable std::mutex resourceMutex;
  std::atomic<uint64_t> nextResourceId{1};
};

PhGpuGraphics::PhGpuGraphics() : PhObject(), _impl(std::make_unique<Impl>()) {
  _impl->mainContext = std::make_unique<PhGpuContext>();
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

std::future<bool> PhGpuGraphics::initialize() {
  auto promise = std::make_shared<std::promise<bool>>();
  std::future<bool> future = promise->get_future();

  uint64_t mainWindowId =
      _impl->nextResourceId.fetch_add(1, std::memory_order_relaxed);
  _impl->mainWindowHandle = PhGpuHandle(mainWindowId);

  uint64_t mainContextId =
      _impl->nextResourceId.fetch_add(1, std::memory_order_relaxed);
  _impl->mainContextHandle = PhGpuHandle(mainContextId);

  PhGpuCommand command(PhGpuCommand::Type::Immediate);
  command.setExecuteFunc([this, mainWindowId, mainContextId, promise]() {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    _impl->window = SDL_CreateWindow("PhantomStudio", 1, 1,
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

    {
      std::lock_guard<std::mutex> lock(_impl->resourceMutex);

      WindowResource winRes;
      winRes.window = _impl->window;
      winRes.contextHandle = _impl->mainContextHandle;
      winRes.title = "PhantomStudio";
      winRes.width = 1;
      winRes.height = 1;
      winRes.hidden = true;
      winRes.state = PhGpuResourceState::Pending;
      _impl->windows[mainWindowId] = std::move(winRes);

      ContextResource ctxRes;
      ctxRes.glContext = _impl->glContext;
      ctxRes.windowHandle = _impl->mainWindowHandle;
      ctxRes.state = PhGpuResourceState::Pending;
      ctxRes.isMain = true;
      _impl->contexts[mainContextId] = std::move(ctxRes);
    }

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
    init.resolution.width = 1;
    init.resolution.height = 1;
    init.resolution.reset = BGFX_RESET_VSYNC;
    init.platformData.ndt = nativeDisplay;
    init.platformData.nwh = nativeWindow;
    init.platformData.context = _impl->glContext;

    bool success = bgfx::init(init);
    _impl->initialized.store(success, std::memory_order_release);

    if (success) {
      std::lock_guard<std::mutex> lock(_impl->resourceMutex);

      auto winIt = _impl->windows.find(mainWindowId);
      if (winIt != _impl->windows.end()) {
        winIt->second.state = PhGpuResourceState::Ready;
        winIt->second.readyPromise.set_value();
      }

      auto ctxIt = _impl->contexts.find(mainContextId);
      if (ctxIt != _impl->contexts.end()) {
        ctxIt->second.state = PhGpuResourceState::Ready;
        ctxIt->second.readyPromise.set_value();
      }

      std::cout << "bgfx initialized successfully" << std::endl;
    } else {
      std::cerr << "Failed to initialize bgfx" << std::endl;
    }

    promise->set_value(success);
  });

  enqueueCommand(std::move(command));
  return future;
}

PhGpuContext *PhGpuGraphics::getContext() { return _impl->mainContext.get(); }

const PhGpuContext *PhGpuGraphics::getContext() const {
  return _impl->mainContext.get();
}

PhGpuHandle PhGpuGraphics::getMainWindowHandle() const {
  return _impl->mainWindowHandle;
}

PhGpuHandle PhGpuGraphics::getMainContextHandle() const {
  return _impl->mainContextHandle;
}

PhGpuHandle PhGpuGraphics::createWindow(int width, int height,
                                        const std::string &title, bool hidden) {
  uint64_t windowId =
      _impl->nextResourceId.fetch_add(1, std::memory_order_relaxed);
  PhGpuHandle windowHandle(windowId);

  uint64_t contextId =
      _impl->nextResourceId.fetch_add(1, std::memory_order_relaxed);
  PhGpuHandle contextHandle(contextId);

  {
    std::lock_guard<std::mutex> lock(_impl->resourceMutex);
    WindowResource winRes;
    winRes.title = title;
    winRes.width = width;
    winRes.height = height;
    winRes.hidden = hidden;
    winRes.contextHandle = contextHandle;
    winRes.state = PhGpuResourceState::Pending;
    _impl->windows[windowId] = std::move(winRes);
  }

  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([this, windowId, contextId, width, height, title,
                          hidden]() {
    uint32_t flags = SDL_WINDOW_OPENGL;
    if (hidden) {
      flags |= SDL_WINDOW_HIDDEN;
    }

    SDL_Window *window = SDL_CreateWindow(title.c_str(), width, height, flags);
    if (!window) {
      std::cerr << "Failed to create window: " << SDL_GetError() << std::endl;
      return;
    }

    SDL_GLContext glContext = SDL_GL_CreateContext(window);
    if (!glContext) {
      std::cerr << "Failed to create GL context: " << SDL_GetError()
                << std::endl;
      SDL_DestroyWindow(window);
      return;
    }

    std::lock_guard<std::mutex> lock(_impl->resourceMutex);

    auto winIt = _impl->windows.find(windowId);
    if (winIt != _impl->windows.end()) {
      winIt->second.window = window;
      winIt->second.state = PhGpuResourceState::Ready;
      winIt->second.readyPromise.set_value();
    }

    ContextResource ctxRes;
    ctxRes.glContext = glContext;
    ctxRes.windowHandle = PhGpuHandle(windowId);
    ctxRes.state = PhGpuResourceState::Ready;
    ctxRes.isMain = false;
    _impl->contexts[contextId] = std::move(ctxRes);
  });

  _pendingCommands.push_back(std::move(command));

  return windowHandle;
}

void PhGpuGraphics::destroyWindow(PhGpuHandle handle) {
  uint64_t id = handle.id();

  if (id == _impl->mainWindowHandle.id()) {
    std::cerr << "Cannot destroy main window" << std::endl;
    return;
  }

  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([this, id]() {
    std::lock_guard<std::mutex> lock(_impl->resourceMutex);

    auto it = _impl->windows.find(id);
    if (it != _impl->windows.end()) {
      if (it->second.contextHandle.isValid()) {
        auto ctxIt = _impl->contexts.find(it->second.contextHandle.id());
        if (ctxIt != _impl->contexts.end()) {
          if (ctxIt->second.glContext) {
            SDL_GL_DestroyContext(ctxIt->second.glContext);
          }
          _impl->contexts.erase(ctxIt);
        }
      }

      if (it->second.window) {
        SDL_DestroyWindow(it->second.window);
      }

      it->second.state = PhGpuResourceState::Invalid;
      _impl->windows.erase(it);
    }
  });

  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::setWindowTitle(PhGpuHandle handle,
                                   const std::string &title) {
  uint64_t id = handle.id();

  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([this, id, title]() {
    std::lock_guard<std::mutex> lock(_impl->resourceMutex);
    auto it = _impl->windows.find(id);
    if (it != _impl->windows.end() && it->second.window) {
      SDL_SetWindowTitle(it->second.window, title.c_str());
      it->second.title = title;
    }
  });

  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::setWindowSize(PhGpuHandle handle, int width, int height) {
  uint64_t id = handle.id();

  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([this, id, width, height]() {
    std::lock_guard<std::mutex> lock(_impl->resourceMutex);
    auto it = _impl->windows.find(id);
    if (it != _impl->windows.end() && it->second.window) {
      SDL_SetWindowSize(it->second.window, width, height);
      it->second.width = width;
      it->second.height = height;
    }
  });

  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::showWindow(PhGpuHandle handle) {
  uint64_t id = handle.id();

  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([this, id]() {
    std::lock_guard<std::mutex> lock(_impl->resourceMutex);
    auto it = _impl->windows.find(id);
    if (it != _impl->windows.end() && it->second.window) {
      SDL_ShowWindow(it->second.window);
      it->second.hidden = false;
    }
  });

  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::hideWindow(PhGpuHandle handle) {
  uint64_t id = handle.id();

  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([this, id]() {
    std::lock_guard<std::mutex> lock(_impl->resourceMutex);
    auto it = _impl->windows.find(id);
    if (it != _impl->windows.end() && it->second.window) {
      SDL_HideWindow(it->second.window);
      it->second.hidden = true;
    }
  });

  _pendingCommands.push_back(std::move(command));
}

int PhGpuGraphics::getWindowWidth(PhGpuHandle handle) const {
  std::lock_guard<std::mutex> lock(_impl->resourceMutex);
  auto it = _impl->windows.find(handle.id());
  if (it != _impl->windows.end()) {
    return it->second.width;
  }
  return 0;
}

int PhGpuGraphics::getWindowHeight(PhGpuHandle handle) const {
  std::lock_guard<std::mutex> lock(_impl->resourceMutex);
  auto it = _impl->windows.find(handle.id());
  if (it != _impl->windows.end()) {
    return it->second.height;
  }
  return 0;
}

std::string PhGpuGraphics::getWindowTitle(PhGpuHandle handle) const {
  std::lock_guard<std::mutex> lock(_impl->resourceMutex);
  auto it = _impl->windows.find(handle.id());
  if (it != _impl->windows.end()) {
    return it->second.title;
  }
  return "";
}

bool PhGpuGraphics::isWindowVisible(PhGpuHandle handle) const {
  std::lock_guard<std::mutex> lock(_impl->resourceMutex);
  auto it = _impl->windows.find(handle.id());
  if (it != _impl->windows.end()) {
    return !it->second.hidden;
  }
  return false;
}

PhGpuHandle
PhGpuGraphics::getWindowContextHandle(PhGpuHandle windowHandle) const {
  std::lock_guard<std::mutex> lock(_impl->resourceMutex);
  auto it = _impl->windows.find(windowHandle.id());
  if (it != _impl->windows.end()) {
    return it->second.contextHandle;
  }
  return PhGpuHandle::Invalid();
}

void *PhGpuGraphics::getContextNativeHandle(PhGpuHandle handle) const {
  std::lock_guard<std::mutex> lock(_impl->resourceMutex);
  auto it = _impl->contexts.find(handle.id());
  if (it != _impl->contexts.end()) {
    return it->second.glContext;
  }
  return nullptr;
}

PhGpuHandle
PhGpuGraphics::getContextWindowHandle(PhGpuHandle contextHandle) const {
  std::lock_guard<std::mutex> lock(_impl->resourceMutex);
  auto it = _impl->contexts.find(contextHandle.id());
  if (it != _impl->contexts.end()) {
    return it->second.windowHandle;
  }
  return PhGpuHandle::Invalid();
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

PhGpuHandle PhGpuGraphics::createTexture2d(int width, int height,
                                           PhGpuTexture::Format format,
                                           const void *data, size_t dataSize,
                                           PhGpuTexture::Usage usage) {
  uint64_t id = _impl->nextResourceId.fetch_add(1, std::memory_order_relaxed);
  PhGpuHandle handle(id);

  {
    std::lock_guard<std::mutex> lock(_impl->resourceMutex);
    TextureResource res;
    res.width = width;
    res.height = height;
    res.format = format;
    res.usage = usage;
    res.state = PhGpuResourceState::Pending;
    _impl->textures[id] = std::move(res);
  }

  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([this, id, width, height, format, data, dataSize,
                          usage]() {
    bgfx::TextureFormat::Enum bgfxFormat = convertFormat(format);
    uint64_t flags = convertUsageFlags(usage);

    bgfx::TextureHandle bgfxHandle;
    if (data && dataSize > 0) {
      const bgfx::Memory *mem =
          bgfx::copy(data, static_cast<uint32_t>(dataSize));
      bgfxHandle = bgfx::createTexture2D(static_cast<uint16_t>(width),
                                         static_cast<uint16_t>(height), false,
                                         1, bgfxFormat, flags, mem);
    } else {
      bgfxHandle = bgfx::createTexture2D(static_cast<uint16_t>(width),
                                         static_cast<uint16_t>(height), false,
                                         1, bgfxFormat, flags, nullptr);
    }

    std::lock_guard<std::mutex> lock(_impl->resourceMutex);
    auto it = _impl->textures.find(id);
    if (it != _impl->textures.end()) {
      it->second.bgfxHandle = bgfxHandle;
      it->second.state = PhGpuResourceState::Ready;
      it->second.readyPromise.set_value();
    }
  });

  _pendingCommands.push_back(std::move(command));

  return handle;
}

PhGpuHandle PhGpuGraphics::createFrameBuffer(PhGpuHandle colorTexture,
                                             PhGpuHandle depthTexture) {
  uint64_t id = _impl->nextResourceId.fetch_add(1, std::memory_order_relaxed);
  PhGpuHandle handle(id);

  {
    std::lock_guard<std::mutex> lock(_impl->resourceMutex);
    FrameBufferResource res;
    res.colorTextureHandle = colorTexture;
    res.depthTextureHandle = depthTexture;
    res.state = PhGpuResourceState::Pending;
    _impl->frameBuffers[id] = std::move(res);
  }

  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([this, id, colorTexture, depthTexture]() {
    std::lock_guard<std::mutex> lock(_impl->resourceMutex);

    auto colorIt = _impl->textures.find(colorTexture.id());
    if (colorIt == _impl->textures.end() ||
        !bgfx::isValid(colorIt->second.bgfxHandle)) {
      return;
    }

    bgfx::FrameBufferHandle fbHandle;

    if (depthTexture.isValid()) {
      auto depthIt = _impl->textures.find(depthTexture.id());
      if (depthIt != _impl->textures.end() &&
          bgfx::isValid(depthIt->second.bgfxHandle)) {
        bgfx::TextureHandle textures[2] = {colorIt->second.bgfxHandle,
                                           depthIt->second.bgfxHandle};
        fbHandle = bgfx::createFrameBuffer(2, textures, false);
      } else {
        fbHandle =
            bgfx::createFrameBuffer(1, &colorIt->second.bgfxHandle, false);
      }
    } else {
      fbHandle = bgfx::createFrameBuffer(1, &colorIt->second.bgfxHandle, false);
    }

    auto fbIt = _impl->frameBuffers.find(id);
    if (fbIt != _impl->frameBuffers.end()) {
      fbIt->second.bgfxHandle = fbHandle;
      fbIt->second.state = PhGpuResourceState::Ready;
      fbIt->second.readyPromise.set_value();
    }
  });

  _pendingCommands.push_back(std::move(command));

  return handle;
}

void PhGpuGraphics::destroyFrameBuffer(PhGpuHandle handle) {
  uint64_t id = handle.id();

  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([this, id]() {
    std::lock_guard<std::mutex> lock(_impl->resourceMutex);

    auto it = _impl->frameBuffers.find(id);
    if (it != _impl->frameBuffers.end()) {
      if (bgfx::isValid(it->second.bgfxHandle)) {
        bgfx::destroy(it->second.bgfxHandle);
      }
      it->second.state = PhGpuResourceState::Invalid;
      _impl->frameBuffers.erase(it);
    }
  });

  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::destroyTexture(PhGpuHandle handle) {
  uint64_t id = handle.id();

  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([this, id]() {
    std::lock_guard<std::mutex> lock(_impl->resourceMutex);

    auto it = _impl->textures.find(id);
    if (it != _impl->textures.end()) {
      if (bgfx::isValid(it->second.bgfxHandle)) {
        bgfx::destroy(it->second.bgfxHandle);
      }
      it->second.state = PhGpuResourceState::Invalid;
      _impl->textures.erase(it);
    }
  });

  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::setViewRect(uint16_t viewId, int x, int y, int width,
                                int height) {
  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([viewId, x, y, width, height]() {
    bgfx::setViewRect(viewId, static_cast<uint16_t>(x),
                      static_cast<uint16_t>(y), static_cast<uint16_t>(width),
                      static_cast<uint16_t>(height));
  });
  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::setViewClear(uint16_t viewId, uint16_t flags, uint32_t rgba,
                                 float depth, uint8_t stencil) {
  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([viewId, flags, rgba, depth, stencil]() {
    bgfx::setViewClear(viewId, flags, rgba, depth, stencil);
  });
  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::setViewFrameBuffer(uint16_t viewId,
                                       PhGpuHandle frameBuffer) {
  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([viewId, frameBuffer]() {
    bgfx::FrameBufferHandle fbHandle;
    fbHandle.idx = static_cast<uint16_t>(frameBuffer.id());
    bgfx::setViewFrameBuffer(viewId, fbHandle);
  });
  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::setViewTransform(uint16_t viewId, const float *view,
                                     const float *proj) {
  std::array<float, 16> viewMatrix;
  std::array<float, 16> projMatrix;

  if (view) {
    memcpy(viewMatrix.data(), view, sizeof(float) * 16);
  }
  if (proj) {
    memcpy(projMatrix.data(), proj, sizeof(float) * 16);
  }

  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([viewId, viewMatrix, projMatrix, view, proj]() {
    bgfx::setViewTransform(viewId, view ? viewMatrix.data() : nullptr,
                           proj ? projMatrix.data() : nullptr);
  });
  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::setViewScissor(uint16_t viewId, int x, int y, int width,
                                   int height) {
  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([viewId, x, y, width, height]() {
    bgfx::setViewScissor(viewId, static_cast<uint16_t>(x),
                         static_cast<uint16_t>(y), static_cast<uint16_t>(width),
                         static_cast<uint16_t>(height));
  });
  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::setViewMode(uint16_t viewId, bool sequential) {
  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([viewId, sequential]() {
    bgfx::setViewMode(viewId, sequential ? bgfx::ViewMode::Sequential
                                         : bgfx::ViewMode::Default);
  });
  _pendingCommands.push_back(std::move(command));
}

void PhGpuGraphics::touchView(uint16_t viewId) {
  PhGpuCommand command(PhGpuCommand::Type::Deferred);
  command.setExecuteFunc([viewId]() { bgfx::touch(viewId); });
  _pendingCommands.push_back(std::move(command));
}

PhGpuResourceState PhGpuGraphics::getResourceState(PhGpuHandle handle) const {
  std::lock_guard<std::mutex> lock(_impl->resourceMutex);
  uint64_t id = handle.id();

  auto winIt = _impl->windows.find(id);
  if (winIt != _impl->windows.end()) {
    return winIt->second.state;
  }

  auto ctxIt = _impl->contexts.find(id);
  if (ctxIt != _impl->contexts.end()) {
    return ctxIt->second.state;
  }

  auto texIt = _impl->textures.find(id);
  if (texIt != _impl->textures.end()) {
    return texIt->second.state;
  }

  auto fbIt = _impl->frameBuffers.find(id);
  if (fbIt != _impl->frameBuffers.end()) {
    return fbIt->second.state;
  }

  return PhGpuResourceState::Invalid;
}

bool PhGpuGraphics::isResourceReady(PhGpuHandle handle) const {
  return getResourceState(handle) == PhGpuResourceState::Ready;
}

std::shared_future<void> PhGpuGraphics::waitForResource(PhGpuHandle handle) {
  std::lock_guard<std::mutex> lock(_impl->resourceMutex);
  uint64_t id = handle.id();

  auto winIt = _impl->windows.find(id);
  if (winIt != _impl->windows.end()) {
    return winIt->second.readyFuture;
  }

  auto ctxIt = _impl->contexts.find(id);
  if (ctxIt != _impl->contexts.end()) {
    return ctxIt->second.readyFuture;
  }

  auto texIt = _impl->textures.find(id);
  if (texIt != _impl->textures.end()) {
    return texIt->second.readyFuture;
  }

  auto fbIt = _impl->frameBuffers.find(id);
  if (fbIt != _impl->frameBuffers.end()) {
    return fbIt->second.readyFuture;
  }

  std::promise<void> promise;
  promise.set_value();
  return promise.get_future().share();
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
      .method("isInitialized", &PhGpuGraphics::isInitialized)
      .method("getMainWindowHandle", &PhGpuGraphics::getMainWindowHandle)
      .method("getMainContextHandle", &PhGpuGraphics::getMainContextHandle)
      .method("createWindow", &PhGpuGraphics::createWindow)
      .method("destroyWindow", &PhGpuGraphics::destroyWindow)
      .method("setWindowTitle", &PhGpuGraphics::setWindowTitle)
      .method("setWindowSize", &PhGpuGraphics::setWindowSize)
      .method("showWindow", &PhGpuGraphics::showWindow)
      .method("hideWindow", &PhGpuGraphics::hideWindow)
      .method("getWindowWidth", &PhGpuGraphics::getWindowWidth)
      .method("getWindowHeight", &PhGpuGraphics::getWindowHeight)
      .method("getWindowTitle", &PhGpuGraphics::getWindowTitle)
      .method("isWindowVisible", &PhGpuGraphics::isWindowVisible)
      .method("getWindowContextHandle", &PhGpuGraphics::getWindowContextHandle)
      .method("getContextNativeHandle", &PhGpuGraphics::getContextNativeHandle)
      .method("getContextWindowHandle", &PhGpuGraphics::getContextWindowHandle)
      .method("createTexture2d",
              static_cast<PhGpuHandle (PhGpuGraphics::*)(
                  int, int, PhGpuTexture::Format, const void *, size_t,
                  PhGpuTexture::Usage)>(&PhGpuGraphics::createTexture2d))
      .method("createFrameBuffer", &PhGpuGraphics::createFrameBuffer)
      .method("destroyFrameBuffer", &PhGpuGraphics::destroyFrameBuffer)
      .method("destroyTexture", &PhGpuGraphics::destroyTexture)
      .method("getResourceState", &PhGpuGraphics::getResourceState)
      .method("isResourceReady", &PhGpuGraphics::isResourceReady)
      .method("setViewRect", &PhGpuGraphics::setViewRect)
      .method("setViewClear", &PhGpuGraphics::setViewClear)
      .method("setViewFrameBuffer", &PhGpuGraphics::setViewFrameBuffer)
      .method("setViewTransform", &PhGpuGraphics::setViewTransform)
      .method("setViewScissor", &PhGpuGraphics::setViewScissor)
      .method("setViewMode", &PhGpuGraphics::setViewMode)
      .method("touchView", &PhGpuGraphics::touchView);
}
