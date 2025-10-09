#include "PhGpuWindow.hpp"
#include "PhEngine.hpp"
#include "PhGpuGraphics.hpp"
#include "PhGraphicsServer.hpp"
#include "PhReflection.hpp"

struct PhGpuWindow::Impl {
  PhGpuGraphics *graphics = nullptr;
  PhGpuHandle handle;
  PhGpuContext *context = nullptr; // 外部から注入（所有しない）

  std::string title;
  int width = 0;
  int height = 0;
  bool visible = false;
  bool isMainWindow = false;

  PhGpuGraphics *getGraphics() {
    if (!graphics) {
      auto *graphicsServer =
          PhEngine::getInstance().getServer<PhGraphicsServer>();
      if (graphicsServer) {
        graphics = graphicsServer->getGraphics();
      }
    }
    return graphics;
  }

  PhGpuContext *getDefaultContext() { return PhGpuContext::getMain(); }

  void updateFromGraphics() {
    auto *gfx = getGraphics();
    if (gfx && handle.isValid()) {
      width = gfx->getWindowWidth(handle);
      height = gfx->getWindowHeight(handle);
      title = gfx->getWindowTitle(handle);
      visible = gfx->isWindowVisible(handle);
    }
  }
};

PhGpuWindow::PhGpuWindow() : PhObject(), _impl(std::make_unique<Impl>()) {
  auto *gfx = _impl->getGraphics();
  if (gfx) {
    _impl->isMainWindow = true;
    _impl->handle = gfx->getMainWindowHandle();
    _impl->updateFromGraphics();
  }
}

PhGpuWindow::PhGpuWindow(int width, int height, const std::string &title,
                         bool hidden, PhGpuContext *context)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  create(width, height, title, hidden, context);
}

PhGpuWindow::~PhGpuWindow() { destroy(); }

PhGpuWindow::PhGpuWindow(PhGpuWindow &&) noexcept = default;
PhGpuWindow &PhGpuWindow::operator=(PhGpuWindow &&) noexcept = default;

void PhGpuWindow::create(int width, int height, const std::string &title,
                         bool hidden, PhGpuContext *context) {
  auto *graphics = _impl->getGraphics();
  if (!graphics) {
    return;
  }

  destroy();

  _impl->title = title;
  _impl->width = width;
  _impl->height = height;
  _impl->visible = !hidden;
  _impl->isMainWindow = false;
  _impl->context = context; // 注入

  _impl->handle = graphics->createWindow(width, height, title, hidden);
}

void PhGpuWindow::destroy() {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid() && !_impl->isMainWindow) {
    graphics->destroyWindow(_impl->handle);
    _impl->handle = PhGpuHandle::Invalid();
    _impl->context = nullptr; // 所有していないのでnullptrにするだけ
  }
}

bool PhGpuWindow::isValid() const { return _impl->handle.isValid(); }

bool PhGpuWindow::isReady() const {
  auto *graphics = _impl->getGraphics();
  if (!graphics || !_impl->handle.isValid()) {
    return false;
  }
  return graphics->isResourceReady(_impl->handle);
}

void PhGpuWindow::waitUntilReady() {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid()) {
    graphics->waitForResource(_impl->handle).wait();
    _impl->updateFromGraphics();
  }
}

void PhGpuWindow::setTitle(const std::string &title) {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid()) {
    graphics->setWindowTitle(_impl->handle, title);
    _impl->title = title;
  }
}

void PhGpuWindow::resize(int width, int height) {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid()) {
    graphics->setWindowSize(_impl->handle, width, height);
    _impl->width = width;
    _impl->height = height;
  }
}

void PhGpuWindow::show() {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid()) {
    graphics->showWindow(_impl->handle);
    _impl->visible = true;
  }
}

void PhGpuWindow::hide() {
  auto *graphics = _impl->getGraphics();
  if (graphics && _impl->handle.isValid()) {
    graphics->hideWindow(_impl->handle);
    _impl->visible = false;
  }
}

void PhGpuWindow::setContext(PhGpuContext *context) {
  _impl->context = context;
}

PhGpuContext *PhGpuWindow::getContext() {
  if (!_impl->context) {
    return _impl->getDefaultContext();
  }
  return _impl->context;
}

const PhGpuContext *PhGpuWindow::getContext() const {
  if (!_impl->context) {
    return _impl->getDefaultContext();
  }
  return _impl->context;
}

int PhGpuWindow::width() const { return _impl->width; }

int PhGpuWindow::height() const { return _impl->height; }

const std::string &PhGpuWindow::title() const { return _impl->title; }

bool PhGpuWindow::isVisible() const { return _impl->visible; }

PhGpuHandle PhGpuWindow::getHandle() const { return _impl->handle; }

PhGpuWindow *PhGpuWindow::getMain() {
  static PhGpuWindow mainWindow;
  return &mainWindow;
}

PH_REGISTRATION {
  PhType<PhGpuWindow>("PhGpuWindow")
      .constructor<>()
      .constructor<int, int>()
      .constructor<int, int, std::string>()
      .constructor<int, int, std::string, bool>()
      .constructor<int, int, std::string, bool, PhGpuContext *>()
      .base_class<PhObject>()
      .method("create",
              static_cast<void (PhGpuWindow::*)(int, int, const std::string &,
                                                bool, PhGpuContext *)>(
                  &PhGpuWindow::create))
      .method("destroy", &PhGpuWindow::destroy)
      .readonly_property("valid", &PhGpuWindow::isValid)
      .readonly_property("ready", &PhGpuWindow::isReady)
      .readonly_property("width", &PhGpuWindow::width)
      .readonly_property("height", &PhGpuWindow::height)
      .readonly_property("title", &PhGpuWindow::title)
      .readonly_property("visible", &PhGpuWindow::isVisible)
      .method("waitUntilReady", &PhGpuWindow::waitUntilReady)
      .method("setTitle", &PhGpuWindow::setTitle)
      .method("resize", &PhGpuWindow::resize)
      .method("show", &PhGpuWindow::show)
      .method("hide", &PhGpuWindow::hide)
      .method("setContext", &PhGpuWindow::setContext)
      .method("getContext", static_cast<PhGpuContext *(PhGpuWindow::*)()>(
                                &PhGpuWindow::getContext))
      .method("getHandle", &PhGpuWindow::getHandle)
      .static_method("getMain", &PhGpuWindow::getMain);
}
