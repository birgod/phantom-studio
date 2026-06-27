#include "PhImageTexture.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include <mutex>

struct PhImageTexture::Impl {
  std::string sourcePath;
  std::shared_ptr<PhImage> image;

  // Live push: written from a producer thread, consumed in update().
  std::mutex pushMutex;
  std::shared_ptr<PhImage> pending;
  bool hasPending = false;
  bool live = false;
};

PhImageTexture::PhImageTexture() : _impl(std::make_unique<Impl>()) {}

PhImageTexture::~PhImageTexture() = default;

void PhImageTexture::setSourcePath(const std::string &path) {
  if (_impl->sourcePath == path)
    return;
  _impl->sourcePath = path;
  _impl->image.reset();
  markGpuDirty();
  notifyPropertyChanged("sourcePath");
}

const std::string &PhImageTexture::getSourcePath() const {
  return _impl->sourcePath;
}

void PhImageTexture::setImage(std::shared_ptr<PhImage> image) {
  if (_impl->image == image)
    return;
  _impl->image = std::move(image);
  markGpuDirty();
  notifyPropertyChanged("image");
}

std::shared_ptr<PhImage> PhImageTexture::getImage() const {
  return _impl->image;
}

void PhImageTexture::onLoad() {
  if (!_impl->image && !_impl->sourcePath.empty()) {
    auto image = std::make_shared<PhImage>();
    if (image->load(_impl->sourcePath.c_str()) && image->isValid())
      _impl->image = std::move(image);
  }
}

void PhImageTexture::onReload() {
  // Source-backed textures re-read the file: drop the cached decode so onLoad
  // re-decodes, and flag the GPU upload stale. setImage-backed textures have no
  // source to re-read, so reloading leaves their image untouched.
  if (_impl->sourcePath.empty())
    return;
  _impl->image.reset();
  markGpuDirty();
  onLoad();
}

void PhImageTexture::pushImage(std::shared_ptr<PhImage> image) {
  std::lock_guard lock(_impl->pushMutex);
  _impl->pending = std::move(image);
  _impl->hasPending = true;
  _impl->live = true;
}

void PhImageTexture::prepareGpuResources() {
  if (!_impl->image)
    onLoad();
  if (_impl->image)
    uploadImageToGpu(*_impl->image);
}

void PhImageTexture::update() {
  std::shared_ptr<PhImage> frame;
  {
    std::lock_guard lock(_impl->pushMutex);
    if (!_impl->hasPending)
      return;
    frame = std::move(_impl->pending);
    _impl->pending.reset();
    _impl->hasPending = false;
  }
  // Swap on the owner thread, then upload (no-op without a GPU device).
  _impl->image = std::move(frame);
  if (_impl->image)
    uploadImageToGpu(*_impl->image);
}

bool PhImageTexture::isLive() const { return _impl->live; }

void PhImageTexture::onEnable() { prepareGpuResources(); }

bool PhImageTexture::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

PH_REGISTRATION {
  PhType<PhImageTexture>("PhImageTexture")
      .constructor<>()
      .base_class<PhTexture>()
      .type_meta("extensions", "png jpg jpeg bmp tga")
      .property("sourcePath", &PhImageTexture::getSourcePath,
                &PhImageTexture::setSourcePath)
      .property_meta("widget", "path")
      .property_meta("pathFilter", "Images (*.png *.jpg *.jpeg *.bmp *.tga)")
      .method("setImage", &PhImageTexture::setImage)
      .method("getImage", &PhImageTexture::getImage)
      .method("prepareGpuResources", &PhImageTexture::prepareGpuResources);
}
