#include "PhPaintMaskResource.hpp"
#include "PhBase64.hpp"
#include "PhImage.hpp"
#include "PhImageOps.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace {

constexpr int kLargest = 4096;

std::shared_ptr<PhImage> blank(int width, int height, uint8_t value) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  uint8_t *p = image->data();
  for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i, p += 4) {
    p[0] = p[1] = p[2] = value;
    p[3] = 255;
  }
  return image;
}

std::string encoded(const PhImage &image) {
  PhByteArray png;
  if (!image.encode("png", png) || png.empty())
    return {};
  return phBase64Encode(png.data(), png.size());
}

// The picture `text` holds, at its own size; null for none.
std::shared_ptr<PhImage> decoded(const std::string &text) {
  if (text.empty())
    return nullptr;
  const auto bytes = phBase64Decode(text);
  if (!bytes)
    return nullptr;
  PhImage image;
  if (!image.load(reinterpret_cast<const uint8_t *>(bytes->data()),
                  bytes->size()))
    return nullptr;
  return PhImageOps::convert(image, PhPixelFormat::RGBA8);
}

float distanceToSegment(float px, float py, const PhVector2f &a,
                        const PhVector2f &b) {
  const float dx = b.x() - a.x(), dy = b.y() - a.y();
  const float length = dx * dx + dy * dy;
  float t = length > 0.0f
                ? ((px - a.x()) * dx + (py - a.y()) * dy) / length
                : 0.0f;
  t = std::clamp(t, 0.0f, 1.0f);
  const float cx = a.x() + t * dx - px, cy = a.y() + t * dy - py;
  return std::sqrt(cx * cx + cy * cy);
}

} // namespace

struct PhPaintMaskResource::Impl {
  mutable std::mutex mutex;
  int width = 512;
  int height = 512;
  float brushSize = 24.0f;
  float brushSoftness = 0.5f;
  std::string picture;
  // What `picture` is, at width x height: white with none.
  std::shared_ptr<PhImage> image;
  std::atomic<bool> uploaded{false};
  std::atomic<bool> enabled{false};

  // Called with `mutex` held.
  const std::shared_ptr<PhImage> &current() {
    if (!image) {
      image = decoded(picture);
      if (!image || image->width() != width || image->height() != height) {
        image = image ? PhImageOps::resize(*image, width, height,
                                           PhImageOps::ResizeFilter::Bilinear)
                      : blank(width, height, 255);
      }
      uploaded = false;
    }
    return image;
  }
};

PhPaintMaskResource::PhPaintMaskResource()
    : PhTextureResource(PhTextureWrap::ClampToEdge),
      _impl(std::make_unique<Impl>()) {}

PhPaintMaskResource::~PhPaintMaskResource() = default;

int PhPaintMaskResource::getWidth() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->width;
}
int PhPaintMaskResource::getHeight() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->height;
}

// A new size keeps the painting, stretched to it.
void PhPaintMaskResource::setWidth(int pixels) {
  pixels = std::clamp(pixels, 2, kLargest);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->width == pixels)
      return;
    _impl->width = pixels;
    _impl->image.reset();
    _impl->uploaded = false;
  }
  notifyPropertyChanged("width");
}
void PhPaintMaskResource::setHeight(int pixels) {
  pixels = std::clamp(pixels, 2, kLargest);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->height == pixels)
      return;
    _impl->height = pixels;
    _impl->image.reset();
    _impl->uploaded = false;
  }
  notifyPropertyChanged("height");
}

float PhPaintMaskResource::getBrushSize() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->brushSize;
}
void PhPaintMaskResource::setBrushSize(float pixels) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->brushSize = std::clamp(pixels, 1.0f, 1024.0f);
  }
  notifyPropertyChanged("brushSize");
}
float PhPaintMaskResource::getBrushSoftness() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->brushSoftness;
}
void PhPaintMaskResource::setBrushSoftness(float softness) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->brushSoftness = std::clamp(softness, 0.0f, 1.0f);
  }
  notifyPropertyChanged("brushSoftness");
}

const std::string &PhPaintMaskResource::getPicture() const {
  return _impl->picture;
}

void PhPaintMaskResource::setPicture(const std::string &picture) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->picture == picture)
      return;
    _impl->picture = picture;
    // The picture says its own size.
    if (const auto image = decoded(picture)) {
      _impl->width = std::clamp(image->width(), 2, kLargest);
      _impl->height = std::clamp(image->height(), 2, kLargest);
    }
    _impl->image.reset();
    _impl->uploaded = false;
  }
  notifyPropertyChanged("picture");
}

std::string
PhPaintMaskResource::paintedWith(const std::vector<PhVector2f> &points,
                                 bool black) const {
  std::lock_guard lock(_impl->mutex);
  const auto &current = _impl->current();
  // A copy to paint on: the picture stays as it is until it is set.
  const std::shared_ptr<PhImage> copy =
      PhImageOps::crop(*current, 0, 0, current->width(), current->height());
  if (!copy)
    return _impl->picture;
  PhImage &painted = *copy;
  if (points.empty())
    return encoded(painted);
  const int w = painted.width(), h = painted.height();
  const float radius = 0.5f * _impl->brushSize;
  const float solid = radius * (1.0f - _impl->brushSoftness);
  const float target = black ? 0.0f : 255.0f;
  // In pixels, and how much of the brush each pixel was under at most: a stroke
  // that crosses itself is not painted twice.
  std::vector<PhVector2f> at;
  at.reserve(points.size());
  for (const PhVector2f &p : points)
    at.emplace_back(p.x() * w, p.y() * h);
  std::vector<float> cover(static_cast<size_t>(w) * h, 0.0f);
  for (size_t s = 0; s < at.size(); ++s) {
    const PhVector2f a = at[s];
    const PhVector2f b = s + 1 < at.size() ? at[s + 1] : at[s];
    const int x0 = std::max(0, static_cast<int>(std::floor(
                                   std::min(a.x(), b.x()) - radius)));
    const int x1 = std::min(w - 1, static_cast<int>(std::ceil(
                                       std::max(a.x(), b.x()) + radius)));
    const int y0 = std::max(0, static_cast<int>(std::floor(
                                   std::min(a.y(), b.y()) - radius)));
    const int y1 = std::min(h - 1, static_cast<int>(std::ceil(
                                       std::max(a.y(), b.y()) + radius)));
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x) {
        const float d = distanceToSegment(x + 0.5f, y + 0.5f, a, b);
        if (d >= radius)
          continue;
        float c = 1.0f;
        if (d > solid) {
          const float t = (d - solid) / std::max(radius - solid, 1e-4f);
          c = 1.0f - t * t * (3.0f - 2.0f * t);
        }
        float &best = cover[static_cast<size_t>(y) * w + x];
        best = std::max(best, c);
      }
  }
  uint8_t *p = painted.data();
  for (size_t i = 0; i < cover.size(); ++i, p += 4) {
    if (cover[i] <= 0.0f)
      continue;
    const float v = p[0] + (target - p[0]) * cover[i];
    p[0] = p[1] = p[2] = static_cast<uint8_t>(std::lround(v));
  }
  return encoded(painted);
}

std::string PhPaintMaskResource::filled(bool white) const {
  std::lock_guard lock(_impl->mutex);
  return encoded(*blank(_impl->width, _impl->height, white ? 255 : 0));
}

void PhPaintMaskResource::fillWhite() { setPicture(filled(true)); }
void PhPaintMaskResource::fillBlack() { setPicture(filled(false)); }

float PhPaintMaskResource::valueAt(const PhVector2f &uv) const {
  std::lock_guard lock(_impl->mutex);
  const auto &image = _impl->current();
  const int x = std::clamp(static_cast<int>(uv.x() * image->width()), 0,
                           image->width() - 1);
  const int y = std::clamp(static_cast<int>(uv.y() * image->height()), 0,
                           image->height() - 1);
  return image->data()[(static_cast<size_t>(y) * image->width() + x) * 4] /
         255.0f;
}

std::shared_ptr<const PhImage> PhPaintMaskResource::acquireImage() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->current();
}

void PhPaintMaskResource::prepareGpuResources() {
  _impl->enabled = true;
  std::shared_ptr<const PhImage> image = acquireImage();
  if (image) {
    uploadImageToGpu(*image);
    _impl->uploaded = true;
  }
}

void PhPaintMaskResource::update() {
  if (_impl->enabled && !_impl->uploaded) {
    markGpuDirty();
    prepareGpuResources();
  }
}

PH_REGISTRATION {
  using R = PhPaintMaskResource;
  PhType<R>("PaintMaskResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .type_meta(PhMeta::Category, "Texture")
      .type_meta(PhMeta::AssetIcon, "brush")
      .type_meta("label", std::string("Paint Mask"))
      .property("width", &R::getWidth, &R::setWidth)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, kLargest)
      .meta(PhMeta::Description,
            "Pixels across. A new size keeps the painting, stretched to it.")
      .property("height", &R::getHeight, &R::setHeight)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, kLargest)
      .property("brushSize", &R::getBrushSize, &R::setBrushSize)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Description, "Pixels across the brush.")
      .property("brushSoftness", &R::getBrushSoftness, &R::setBrushSoftness)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Step, 0.05f)
      .meta(PhMeta::Description,
            "How soft the brush's edge is: 0 hard, 1 fading all the way in.")
      .property(
          "picture", [](const R &r) { return r.getPicture(); },
          [](R &r, const std::string &v) { r.setPicture(v); })
      .meta(PhMeta::EditorVisible, false)
      .method("paintedWith", &R::paintedWith)
      .params({"points", "black"})
      .meta(PhMeta::ReadOnly, true)
      .method("filled", &R::filled)
      .params({"white"})
      .meta(PhMeta::ReadOnly, true)
      .method("fillWhite", &R::fillWhite)
      .meta(PhMeta::AssetAction, "Fill White")
      .meta(PhMeta::Description, "All of it white: everything is looked at.")
      .method("fillBlack", &R::fillBlack)
      .meta(PhMeta::AssetAction, "Fill Black")
      .meta(PhMeta::Description, "All of it black: paint in what to look at.")
      .method("valueAt", &R::valueAt)
      .params({"uv"})
      .meta(PhMeta::ReadOnly, true);
}
