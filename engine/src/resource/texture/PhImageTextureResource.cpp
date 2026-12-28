#include "resource/texture/PhImageTextureResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "codec/PhCodecMeta.hpp"
#include "codec/image/PhPictureCompression.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhObjectMeta.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhHalf.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPictureColorSpace.hpp"
#include "resource/PhResourceContainer.hpp"
#include "resource/PhResourceServer.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <format>
#include <mutex>
#include <utility>

struct PhImageTextureResource::Impl {
  std::string sourcePath;
  std::string colorSpace; // under imageMutex
  std::atomic<PhTextureCompression> compression{PhTextureCompression::Auto};
  // Somebody uses it as other than a colour, since it was last used by none.
  std::atomic<bool> usedAsNumbers{false};
  // What `image` was read from, and as what: an edit reads again only when one
  // of them is another. Under readMutex, which is held from there to the
  // picture being up: of two edits close together, the later one is what stays.
  // Recursive: whoever hears of the new image may edit the texture in turn.
  mutable std::recursive_mutex readMutex;
  std::string readPath;
  std::string readColorSpace;
  PhColorManagement readManagement;
  PhStatus status;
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
  // That one is compressed as it is not to be: the same.
  bool unwanted = false;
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

namespace {

// Blocks of normals hold x and y; whoever looks at the pixels sees z too.
void addThirdOfNormals(PhImage &picture) {
  uint8_t *pixel = picture.data();
  const size_t count = static_cast<size_t>(picture.width()) * picture.height();
  for (size_t i = 0; i < count; ++i, pixel += 4) {
    const float x = static_cast<float>(pixel[0]) / 127.5f - 1.0f;
    const float y = static_cast<float>(pixel[1]) / 127.5f - 1.0f;
    const float z = std::sqrt(std::max(0.0f, 1.0f - x * x - y * y));
    pixel[2] = static_cast<uint8_t>(std::lround((z + 1.0f) * 127.5f));
  }
}

// Whether averaging a colour as what it is gives anything else than averaging
// its numbers, which the GPU does.
bool averagesInItsOwnWay(const PhImage &picture) {
  switch (picture.format()) {
  case PhPixelFormat::R8:
  case PhPixelFormat::RGB8:
  case PhPixelFormat::RGBA8:
    return true;
  case PhPixelFormat::RGBA16F: {
    // Light already: only what is seen through counts for less.
    const auto *halves = reinterpret_cast<const uint16_t *>(picture.data());
    const size_t count = picture.totalBytes() / sizeof(uint16_t);
    const uint16_t whole = phFloatToHalf(1.0f);
    for (size_t alpha = 3; alpha < count; alpha += 4)
      if (halves[alpha] != whole)
        return true;
    return false;
  }
  default:
    return false;
  }
}

} // namespace

PhImageTextureResource::PhImageTextureResource(PhTextureWrap wrap)
    : PhTextureResource(wrap), _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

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

const std::string &PhImageTextureResource::sourcePath() const {
  return _impl->sourcePath;
}

std::string PhImageTextureResource::colorSpace() const {
  const std::lock_guard lock(_impl->imageMutex);
  return _impl->colorSpace;
}

void PhImageTextureResource::setColorSpace(const std::string &name) {
  {
    const std::lock_guard lock(_impl->imageMutex);
    if (_impl->colorSpace == name)
      return;
    // As with the path: the picture there stays until onEdited reads anew.
    _impl->colorSpace = name;
  }
  notifyPropertyChanged("colorSpace");
}

bool PhImageTextureResource::hasColorSpace() const {
  const std::lock_guard lock(_impl->imageMutex);
  return !_impl->colorSpace.empty();
}

PhTextureCompression PhImageTextureResource::compression() const {
  return _impl->compression;
}

void PhImageTextureResource::setCompression(PhTextureCompression compression) {
  const bool wasColor = isColor();
  if (_impl->compression.exchange(compression) == compression)
    return;
  if (hasOtherBlocks())
    askOwnerAgain();
  averageAgain(wasColor);
  notifyPropertyChanged("compression");
}

void PhImageTextureResource::usedThrough(const PhPropertyInfo &property) {
  const std::string use = property.meta(PhMeta::PictureUse);
  if (use.empty() || use == "Color")
    return;
  const bool wasColor = isColor();
  _impl->usedAsNumbers = true;
  averageAgain(wasColor);
}

bool PhImageTextureResource::isColor() const {
  switch (_impl->compression) {
  case PhTextureCompression::Color:
    return true;
  case PhTextureCompression::Normal:
  case PhTextureCompression::Data:
    return false;
  default:
    return !_impl->usedAsNumbers;
  }
}

void PhImageTextureResource::averageAgain(bool wasColor) {
  if (wasColor == isColor() || !isMipmapped() || !isGpuReady())
    return;
  {
    const std::lock_guard lock(_impl->imageMutex);
    if (!_impl->imageFromSource)
      return;
  }
  uploadInBackground();
}

bool PhImageTextureResource::hasOtherBlocks() const {
  const std::lock_guard lock(_impl->imageMutex);
  if (!_impl->imageFromOwner || !_impl->image)
    return false;
  const PhPixelFormat format = _impl->image->format();
  switch (_impl->compression) {
  case PhTextureCompression::Auto:
    return false;
  case PhTextureCompression::None:
    return phIsBlockCompressed(format);
  case PhTextureCompression::Color:
  case PhTextureCompression::Data:
    return format == PhPixelFormat::BC5_RG;
  case PhTextureCompression::Normal:
    return format == PhPixelFormat::BC7_RGBA;
  }
  return false;
}

void PhImageTextureResource::askOwnerAgain() {
  auto *server = PhEngine::instance().findSubsystem<PhResourceServer>();
  auto self = server ? std::dynamic_pointer_cast<PhImageTextureResource>(
                           server->findById(id()))
                     : nullptr;
  if (self.get() != this)
    return; // as it is until its model is read again
  {
    const std::lock_guard lock(_impl->imageMutex);
    _impl->unwanted = true;
  }
  // What there is, is drawn until then.
  server->runInBackground([self] {
    if (auto owner = PhResourceContainer::ownerOf(*self))
      owner->refillContent();
    if (self->isGpuReady())
      self->uploadNow();
  });
}

std::string PhImageTextureResource::colorSpaceOptions() const {
  return phColorSpaceOptions("As the file says");
}

void PhImageTextureResource::setMipmaps(bool enabled) {
  if (!setMipmapped(enabled))
    return;
  // Anew in the background; the one there is drawn until then.
  if (hasOtherMipmaps())
    askOwnerAgain();
  else if (isGpuReady())
    uploadInBackground();
  notifyPropertyChanged("mipmaps");
}

bool PhImageTextureResource::hasOtherMipmaps() const {
  const std::lock_guard lock(_impl->imageMutex);
  if (!_impl->imageFromOwner || !_impl->image)
    return false;
  return _impl->image->mipmaps().empty() == isMipmapped();
}

PhDiagnostic PhImageTextureResource::status() const {
  return _impl->status.get();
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
    _impl->unwanted = false;
  }
  markGpuDirty();
  notifyPropertyChanged("image");
}

std::shared_ptr<PhImage> PhImageTextureResource::imageMutable() const {
  return std::const_pointer_cast<PhImage>(image());
}

std::shared_ptr<const PhImage> PhImageTextureResource::image() const {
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
  return _impl->imageFromOwner && (_impl->released || _impl->unwanted);
}

void PhImageTextureResource::readSource() {
  const std::string path = _impl->sourcePath;
  if (path.empty())
    return;
  const std::string space = colorSpace();
  PhPictureRead read = phReadPicture(path, space);
  if (!read.image)
    _impl->status.error("The file is not there, or cannot be read.");
  else if (!read.problem.empty())
    _impl->status.warning(read.problem + " The picture is as its file says.");
  else if (!space.empty())
    _impl->status.ok(
        std::format("From {}, by {}.", space, read.management.provider));
  else
    _impl->status.info("As the file says.");
  if (!read.image)
    return;
  _impl->readColorSpace = space;
  _impl->readManagement = std::move(read.management);
  {
    const std::lock_guard lock(_impl->imageMutex);
    _impl->image = std::move(read.image);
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
  if (image() || _impl->sourcePath.empty())
    return;
  const std::lock_guard lock(_impl->readMutex);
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
  const std::lock_guard lock(_impl->readMutex);
  readSource();
  if (isEnabled())
    uploadNow();
}

void PhImageTextureResource::onEdited() {
  if (_impl->sourcePath.empty())
    return;
  const std::lock_guard lock(_impl->readMutex);
  if (!sourceIsRead())
    onReload();
}

bool PhImageTextureResource::sourceIsRead() const {
  const std::string space = colorSpace();
  return _impl->sourcePath == _impl->readPath &&
         space == _impl->readColorSpace &&
         (space.empty() || _impl->readManagement == phColorManagement());
}

bool PhImageTextureResource::usesColorManagement() const {
  return !_impl->sourcePath.empty() && hasColorSpace();
}

void PhImageTextureResource::uploadNow() {
  _impl->uploadQueued = false;
  bool isStale = false;
  do {
    std::shared_ptr<const PhImage> loaded;
    bool isOfFile = false;
    {
      const std::lock_guard lock(_impl->imageMutex);
      loaded = _impl->image;
      isOfFile = _impl->imageFromSource;
    }
    if (!loaded)
      return;
    const bool asColor = isColor(), smaller = isMipmapped();
    auto picture = loaded;
    if (asColor && isOfFile && smaller && loaded->mipmaps().empty() &&
        averagesInItsOwnWay(*loaded))
      picture = PhImage::withMipmaps(loaded,
                                     phMipmapsOf(*loaded, PhPictureUse::Color));
    if (auto texture = buildGpuTexture(*picture))
      publishGpuTexture(std::move(texture), *loaded);
    // That takes a moment. What was asked for meanwhile may be up already, and
    // be under this now.
    const std::lock_guard lock(_impl->imageMutex);
    isStale = isOfFile && _impl->imageFromSource &&
              (loaded != _impl->image || asColor != isColor() ||
               smaller != isMipmapped());
  } while (isStale);
}

void PhImageTextureResource::uploadInBackground() {
  if (_impl->uploadQueued.exchange(true))
    return;
  auto *server = PhEngine::instance().findSubsystem<PhResourceServer>();
  auto self = server ? std::dynamic_pointer_cast<PhImageTextureResource>(
                           server->findById(id()))
                     : nullptr;
  if (self.get() != this) {
    // Not the server's: uploaded here as it always was. Not publishGpuTexture
    // -- this is reached from a draw, which holds the render lock it takes.
    _impl->uploadQueued = false;
    if (const auto loaded = image())
      uploadImageToGpu(*loaded);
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
    if (!image())
      requestLoad();
    else
      uploadInBackground();
    return;
  }
  if (const auto loaded = image())
    uploadImageToGpu(*loaded);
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
  std::shared_ptr<const PhImage> loaded = image();
  if (!loaded || !PhImageOps::needsExpansion(*loaded))
    return loaded;

  std::lock_guard lock(_impl->readableMutex);
  if (_impl->readableSource != loaded) {
    auto readable = PhImageOps::convert(*loaded, PhPixelFormat::RGBA8);
    if (readable && loaded->format() == PhPixelFormat::BC5_RG)
      addThirdOfNormals(*readable);
    _impl->readable = std::move(readable);
    _impl->readableSource = loaded;
  }
  return _impl->readable;
}

void PhImageTextureResource::onEnable() { prepareGpuResources(); }

void PhImageTextureResource::onDisable() {
  _impl->usedAsNumbers = false;
  PhTextureResource::onDisable();
}

size_t PhImageTextureResource::contentBytes() const {
  size_t bytes = 0;
  if (const auto loaded = image()) {
    bytes += loaded->totalBytes();
    for (const auto &level : loaded->mipmaps())
      bytes += level->totalBytes();
  }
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
  PhEnum<PhTextureCompression>("TextureCompression")
      .module("Resource")
      .value("Auto", PhTextureCompression::Auto)
      .value("None", PhTextureCompression::None)
      .value("Color", PhTextureCompression::Color)
      .value("Normal", PhTextureCompression::Normal)
      .value("Data", PhTextureCompression::Data);

  PhType<PhImageTextureResource>("ImageTextureResource")
      .module("Resource")
      .constructor<>()
      .base<PhTextureResource>()
      .typeMeta(PhMeta::Extensions, "png jpg jpeg exr hdr")
      .typeMeta(PhMeta::CodecExtensions, "ImageCodecInterface")
      .typeMeta(PhMeta::PacksSource, true)
      // Image files keep the cached static thumbnail; other textures (video /
      // webcam / render target) preview live.
      .typeMeta(PhMeta::AssetPreview, "image")
      .property("sourcePath", &PhImageTextureResource::sourcePath,
                &PhImageTextureResource::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Images")
      .meta(PhMeta::PathCodecs, "ImageCodecInterface")
      .property("colorSpace", &PhImageTextureResource::colorSpace,
                &PhImageTextureResource::setColorSpace)
      .meta(PhMeta::OptionsMethod, "colorSpaceOptions")
      .meta(PhMeta::NamesFromProvider, "color")
      .meta(PhMeta::Description,
            "What the numbers in the file are in, such as ACEScg or a "
            "camera's log: they are turned into the light they stand for, as "
            "an EXR holds. Empty is what the file says of itself. Needs a "
            "plugin that manages colour (OpenColorIO).")
      .property("compression", &PhImageTextureResource::compression,
                &PhImageTextureResource::setCompression)
      .meta(PhMeta::Description,
            "How an exported application has the picture, and the editor one "
            "that is inside a model; any other is as its file has it here. "
            "Auto compresses it for the GPU when only materials of surfaces "
            "use it, which takes a quarter of the memory; None "
            "leaves it as it is. Color, Normal and Data compress it whatever "
            "uses it, as what it is: a shader graph's normal map, say, is a "
            "Normal.")
      .method("colorSpaceOptions", &PhImageTextureResource::colorSpaceOptions)
      .readOnlyProperty("hasColorSpace", &PhImageTextureResource::hasColorSpace)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("status", &PhImageTextureResource::status)
      .meta(PhMeta::EditorVisibleWhen, "hasColorSpace")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether the file could be read, and in its colour space.")
      .property("mipmaps", &PhImageTextureResource::mipmaps,
                &PhImageTextureResource::setMipmaps)
      .meta(
          PhMeta::Description,
          "Smaller copies of the picture, for where it is drawn small or at "
          "a slant: without them a fine pattern on a 3D surface shimmers. "
          "Also what a shader graph reads by a level: there Color for the "
          "compression says that it is a colour, which is averaged as light "
          "and without what is transparent. Takes a third more "
          "video memory; a picture in compressed blocks has none. One that an "
          "export compresses has them whatever this says.")
      .method("setImage", &PhImageTextureResource::setImage)
      // The reflected form hands out a mutable alias -- the same boundary the
      // image graph nodes have, and for the same reason.
      .method("image", &PhImageTextureResource::imageMutable)
      .method("prepareGpuResources",
              &PhImageTextureResource::prepareGpuResources);
}
