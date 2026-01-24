#include "PhGpuWindow.hpp"
#include "PhReflection.hpp"

// TODO: Reimplement with SDL_GPU

struct PhGpuWindow::Impl {
  PhGpuHandle handle;
  std::string title;
  int width = 0;
  int height = 0;
  bool visible = false;
  bool isMainWindow = false;
};

PhGpuWindow::PhGpuWindow() : PhObject(), _impl(std::make_unique<Impl>()) {}

PhGpuWindow::PhGpuWindow(int width, int height, const std::string &title,
                         bool hidden)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  create(width, height, title, hidden);
}

PhGpuWindow::~PhGpuWindow() { destroy(); }

PhGpuWindow::PhGpuWindow(PhGpuWindow &&) noexcept = default;
PhGpuWindow &PhGpuWindow::operator=(PhGpuWindow &&) noexcept = default;

void PhGpuWindow::create(int width, int height, const std::string &title,
                         bool hidden) {
  destroy();

  _impl->title = title;
  _impl->width = width;
  _impl->height = height;
  _impl->visible = !hidden;
  _impl->isMainWindow = false;

  // TODO: Create window via PhGpuDevice
}

void PhGpuWindow::destroy() {
  if (_impl->handle.isValid() && !_impl->isMainWindow) {
    // TODO: Destroy window via PhGpuDevice
    _impl->handle = PhGpuHandle::Invalid();
  }
}

bool PhGpuWindow::isValid() const { return _impl->handle.isValid(); }

void PhGpuWindow::setTitle(const std::string &title) {
  _impl->title = title;
  // TODO: Update via PhGpuDevice
}

void PhGpuWindow::resize(int width, int height) {
  _impl->width = width;
  _impl->height = height;
  // TODO: Update via PhGpuDevice
}

void PhGpuWindow::show() {
  _impl->visible = true;
  // TODO: Update via PhGpuDevice
}

void PhGpuWindow::hide() {
  _impl->visible = false;
  // TODO: Update via PhGpuDevice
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
      .base_class<PhObject>()
      .method("create",
              static_cast<void (PhGpuWindow::*)(int, int, const std::string &,
                                                bool)>(&PhGpuWindow::create))
      .method("destroy", &PhGpuWindow::destroy)
      .readonly_property("valid", &PhGpuWindow::isValid)
      .readonly_property("width", &PhGpuWindow::width)
      .readonly_property("height", &PhGpuWindow::height)
      .readonly_property("title", &PhGpuWindow::title)
      .readonly_property("visible", &PhGpuWindow::isVisible)
      .method("setTitle", &PhGpuWindow::setTitle)
      .method("resize", &PhGpuWindow::resize)
      .method("show", &PhGpuWindow::show)
      .method("hide", &PhGpuWindow::hide)
      .method("getHandle", &PhGpuWindow::getHandle)
      .static_method("getMain", &PhGpuWindow::getMain);
}
