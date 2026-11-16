#include "resource/texture/PhImageTextureResource.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <mutex>

struct PhImageTextureResource::Impl {
  std::string sourcePath;
  // Const: images arrive from loaders that keep them and from live sources
  // that recycle them, and a texture only ever reads.
  std::shared_ptr<const PhImage> image;

  // Live push: written from a producer thread, consumed in update().
  std::mutex pushMutex;
  std::shared_ptr<const PhImage> pending;
  bool hasPending = false;
  bool live = false;

  // acquireImage()'s expansion of `image`, when it is not readable as is.
  // Keyed by the image it was made from, held so a recycled buffer that comes
  // back at the same address still counts as a different frame.
  std::mutex readableMutex;
  std::shared_ptr<const PhImage> readableSource;
  std::shared_ptr<const PhImage> readable;
};

PhImageTextureResource::PhImageTextureResource(PhTextureWrap wrap)
    : PhTextureResource(wrap), _impl(std::make_unique<Impl>()) {}

PhImageTextureResource::~PhImageTextureResource() = default;

void PhImageTextureResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  if (_impl->sourcePath == shortened)
    return;
  _impl->sourcePath = shortened;
  _impl->image.reset();
  markGpuDirty();
  notifyPropertyChanged("sourcePath");
}

void PhImageTextureResource::sourceMoved(const std::string &newPath) {
  // The same file under another name: the pixels read from it still stand.
  _impl->sourcePath = PhFilePath::shorten(newPath);
  notifyPropertyChanged("sourcePath");
}

const std::string &PhImageTextureResource::getSourcePath() const {
  return _impl->sourcePath;
}

void PhImageTextureResource::setImage(std::shared_ptr<PhImage> image) {
  if (_impl->image == image)
    return;
  _impl->image = std::move(image);
  markGpuDirty();
  notifyPropertyChanged("image");
}

std::shared_ptr<PhImage> PhImageTextureResource::getImageMutable() const {
  return std::const_pointer_cast<PhImage>(getImage());
}

std::shared_ptr<const PhImage> PhImageTextureResource::getImage() const {
  return _impl->image;
}

void PhImageTextureResource::onLoad() {
  if (!_impl->image && !_impl->sourcePath.empty()) {
    auto image = std::make_shared<PhImage>();
    if (image->load(_impl->sourcePath.c_str()) && image->isValid())
      _impl->image = std::move(image);
  }
}

void PhImageTextureResource::onReload() {
  // Source-backed textures re-read the file: drop the cached decode so onLoad
  // re-decodes, and flag the GPU upload stale. setImage-backed textures have no
  // source to re-read, so reloading leaves their image untouched.
  if (_impl->sourcePath.empty())
    return;
  _impl->image.reset();
  markGpuDirty();
  onLoad();
}

void PhImageTextureResource::pushImage(std::shared_ptr<const PhImage> image) {
  std::lock_guard lock(_impl->pushMutex);
  _impl->pending = std::move(image);
  _impl->hasPending = true;
  _impl->live = true;
}

void PhImageTextureResource::prepareGpuResources() {
  if (!_impl->image)
    onLoad();
  if (_impl->image)
    uploadImageToGpu(*_impl->image);
}

void PhImageTextureResource::update() {
  std::shared_ptr<const PhImage> frame;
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

bool PhImageTextureResource::isLive() const { return _impl->live; }

std::shared_ptr<const PhImage> PhImageTextureResource::acquireImage() const {
  std::shared_ptr<const PhImage> image = getImage();
  if (!image || !PhImageOps::needsExpansion(image->format()))
    return image;

  std::lock_guard lock(_impl->readableMutex);
  if (_impl->readableSource != image) {
    _impl->readable = PhImageOps::convert(*image, PhPixelFormat::RGBA8);
    _impl->readableSource = image;
  }
  return _impl->readable;
}

void PhImageTextureResource::onEnable() { prepareGpuResources(); }

bool PhImageTextureResource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

PH_REGISTRATION {
  PhType<PhImageTextureResource>("ImageTextureResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .type_meta(PhMeta::Extensions, "png jpg jpeg bmp tga")
      // Image files keep the cached static thumbnail; other textures (video /
      // webcam / render target) preview live.
      .type_meta(PhMeta::AssetPreview, "image")
      .property("sourcePath", &PhImageTextureResource::getSourcePath,
                &PhImageTextureResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Images (*.png *.jpg *.jpeg *.bmp *.tga)")
      .method("setImage", &PhImageTextureResource::setImage)
      // The reflected form hands out a mutable alias -- the same boundary the
      // image graph nodes have, and for the same reason.
      .method("getImage", &PhImageTextureResource::getImageMutable)
      .method("prepareGpuResources",
              &PhImageTextureResource::prepareGpuResources);
}
