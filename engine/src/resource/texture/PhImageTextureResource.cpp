#include "resource/texture/PhImageTextureResource.hpp"

#include "PhEngine.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceContainer.hpp"
#include "resource/PhResourceServer.hpp"

#include <atomic>
#include <mutex>

struct PhImageTextureResource::Impl {
  std::string sourcePath;
  // The file `image` was read from: an edit reads again only when the path
  // moved off it.
  std::string readPath;
  // Const: images arrive from loaders that keep them and from live sources
  // that recycle them, and a texture only ever reads. Replaced whole, never
  // written: a draw holding the one before keeps it whole.
  mutable std::mutex imageMutex;
  std::shared_ptr<const PhImage> image;
  // `image` is the file's, as read: it can be let go and read again.
  bool imageFromSource = false;
  // `image` is the container's this texture belongs to (an image inside a
  // model's file): let go, the container puts it back (setImageFromOwner).
  bool imageFromOwner = false;
  bool released = false;
  std::atomic<bool> uploadQueued{false};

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
  // The picture there stays until the new one is read (onEdited), so a draw
  // never meets none in between.
  _impl->sourcePath = shortened;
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
  {
    const std::lock_guard lock(_impl->imageMutex);
    if (_impl->image == image)
      return;
    _impl->image = std::move(image);
    _impl->imageFromSource = false;
    _impl->imageFromOwner = false;
    _impl->released = false;
  }
  markGpuDirty();
  notifyPropertyChanged("image");
}

std::shared_ptr<PhImage> PhImageTextureResource::getImageMutable() const {
  return std::const_pointer_cast<PhImage>(getImage());
}

std::shared_ptr<const PhImage> PhImageTextureResource::getImage() const {
  const std::lock_guard lock(_impl->imageMutex);
  return _impl->image;
}

bool PhImageTextureResource::loadsInBackground() const {
  if (!_impl->sourcePath.empty())
    return true;
  const std::lock_guard lock(_impl->imageMutex);
  return _impl->imageFromOwner;
}

void PhImageTextureResource::setImageFromOwner(std::shared_ptr<PhImage> image) {
  setImage(std::move(image));
  const std::lock_guard lock(_impl->imageMutex);
  _impl->imageFromOwner = true;
}

bool PhImageTextureResource::needsOwnerContent() const {
  const std::lock_guard lock(_impl->imageMutex);
  return _impl->imageFromOwner && _impl->released;
}

void PhImageTextureResource::readSource() {
  const std::string path = _impl->sourcePath;
  if (path.empty())
    return;
  auto image = std::make_shared<PhImage>();
  if (!image->load(path.c_str()) || !image->isValid())
    return;
  {
    const std::lock_guard lock(_impl->imageMutex);
    _impl->image = std::move(image);
    _impl->imageFromSource = true;
    _impl->readPath = path;
  }
  notifyPropertyChanged("image");
}

void PhImageTextureResource::onLoad() {
  // Let go earlier: the model it is from puts it back, reading its file.
  if (needsOwnerContent()) {
    if (auto owner = PhResourceContainer::ownerOf(*this))
      owner->refillContent();
    if (isEnabled())
      uploadNow();
    return;
  }
  if (getImage() || _impl->sourcePath.empty())
    return;
  readSource();
  // Already on a loading thread: up to the GPU from here, when something
  // draws it. (Read before it was enabled, onEnable sends it.)
  if (isEnabled())
    uploadNow();
}

void PhImageTextureResource::onReload() {
  // Read anew and swapped in whole; a picture handed over in code has no file
  // and stays.
  if (_impl->sourcePath.empty())
    return;
  readSource();
  if (isEnabled())
    uploadNow();
}

void PhImageTextureResource::onEdited() {
  if (_impl->sourcePath.empty() || _impl->sourcePath == _impl->readPath)
    return;
  onReload();
}

void PhImageTextureResource::uploadNow() {
  _impl->uploadQueued = false;
  const auto image = getImage();
  if (!image)
    return;
  if (auto texture = buildGpuTexture(*image))
    publishGpuTexture(std::move(texture), *image);
}

void PhImageTextureResource::uploadInBackground() {
  if (_impl->uploadQueued.exchange(true))
    return;
  auto *server = PhEngine::getInstance().findSubsystem<PhResourceServer>();
  auto self = server ? std::dynamic_pointer_cast<PhImageTextureResource>(
                           server->getById(getId()))
                     : nullptr;
  if (self.get() != this) {
    // Not the server's: uploaded here as it always was. Not publishGpuTexture
    // -- this is reached from a draw, which holds the render lock it takes.
    _impl->uploadQueued = false;
    if (const auto image = getImage())
      uploadImageToGpu(*image);
    return;
  }
  server->runInBackground([self] { self->uploadNow(); });
}

void PhImageTextureResource::pushImage(std::shared_ptr<const PhImage> image) {
  std::lock_guard lock(_impl->pushMutex);
  _impl->pending = std::move(image);
  _impl->hasPending = true;
  _impl->live = true;
}

void PhImageTextureResource::prepareGpuResources() {
  if (isGpuReady())
    return;
  // A file is never read or uploaded here -- this is reached from a draw.
  if (loadsInBackground()) {
    if (!getImage())
      requestLoad();
    else
      uploadInBackground();
    return;
  }
  if (const auto image = getImage())
    uploadImageToGpu(*image);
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
  {
    const std::lock_guard lock(_impl->imageMutex);
    _impl->image = frame;
    _impl->imageFromSource = false;
  }
  if (frame)
    uploadImageToGpu(*frame);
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

size_t PhImageTextureResource::contentBytes() const {
  size_t bytes = 0;
  if (const auto image = getImage())
    bytes += image->totalBytes();
  std::lock_guard lock(_impl->readableMutex);
  if (_impl->readable)
    bytes += _impl->readable->totalBytes();
  return bytes;
}

bool PhImageTextureResource::canReleaseContent() const {
  const std::lock_guard lock(_impl->imageMutex);
  if (!_impl->image || _impl->live)
    return false;
  return _impl->imageFromOwner ||
         (_impl->imageFromSource && _impl->readPath == _impl->sourcePath);
}

void PhImageTextureResource::onUnload() {
  {
    const std::lock_guard lock(_impl->imageMutex);
    _impl->image.reset();
    _impl->imageFromSource = false;
    _impl->released = _impl->imageFromOwner;
  }
  std::lock_guard lock(_impl->readableMutex);
  _impl->readable.reset();
  _impl->readableSource.reset();
}

bool PhImageTextureResource::loadSource(const std::string &path) {
  setSourcePath(path);
  // A loaded one is told by reading the new file (in the background).
  if (isLoaded())
    edited();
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
