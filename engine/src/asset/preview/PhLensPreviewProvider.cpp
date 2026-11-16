#include "asset/preview/PhLensPreviewProvider.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "core/PhImagePainter.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/calibration/PhLensResource.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace {

constexpr PhImagePainter::Colour kBackground{32, 32, 36};
constexpr PhImagePainter::Colour kLine{70, 200, 170};
constexpr PhImagePainter::Colour kFaint{70, 72, 80};
constexpr PhImagePainter::Colour kMark{255, 255, 255};

float fieldOfViewAt(const PhLensTable &table, float zoom) {
  const PhCameraIntrinsics k = table.evaluate(zoom, 0.0f, 0.0f).intrinsics;
  return k.isValid()
             ? 2.0f * std::atan(0.5f * static_cast<float>(k.height) / k.fy)
             : 0.0f;
}

} // namespace

std::shared_ptr<PhImage> PhLensPreviewProvider::generate(const PhAsset &asset,
                                                         const std::string &,
                                                         int size) {
  auto &engine = PhEngine::getInstance();
  auto *resources = engine.findSubsystem<PhResourceServer>();
  auto *assets = engine.findSubsystem<PhAssetServer>();
  if (!resources || !assets)
    return nullptr;
  if (!resources->isCreated(asset.id))
    assets->openAssetById(asset.id);
  auto lens =
      std::dynamic_pointer_cast<PhLensResource>(resources->getById(asset.id));
  if (!lens)
    return nullptr;
  lens->load();
  const PhLensTable table = lens->getTable();
  if (table.points().empty())
    return nullptr;

  auto image = std::make_shared<PhImage>(size, size, PhPixelFormat::RGBA8);
  const PhImagePainter painter{image->data(), size, size};
  painter.rectangle(0, 0, size, size, kBackground);
  const float s = static_cast<float>(size);
  const float margin = s * 0.06f;

  // The widest the zoom goes, with the frame's corners where they fall.
  float wide = 1.0f;
  float best = 0.0f;
  for (const PhLensPoint &point : table.points())
    if (point.fy > 0.0f && (best == 0.0f || point.fy < best)) {
      best = point.fy;
      wide = point.zoom;
    }
  const PhCameraIntrinsics k = table.evaluate(wide, 0.0f, 0.0f).intrinsics;
  const float width = s - 2.0f * margin;
  const float height = width * static_cast<float>(k.height) /
                       static_cast<float>(std::max(k.width, 1));
  const auto bent = [&](float u, float v) {
    // Where a straight line's point lands in the picture, shown at this scale.
    const PhVector2f ideal(
        (u * static_cast<float>(k.width) - 0.5f - k.cx) / k.fx,
        (v * static_cast<float>(k.height) - 0.5f - k.cy) / k.fy);
    const PhVector2f d = k.distort(ideal);
    return PhVector2f(margin + (d.x() * k.fx + k.cx + 0.5f) /
                                   static_cast<float>(k.width) * width,
                      margin + (d.y() * k.fy + k.cy + 0.5f) /
                                   static_cast<float>(k.height) * height);
  };
  constexpr int kLines = 8;
  constexpr int kSteps = 40;
  for (int i = 0; i <= kLines; ++i) {
    const float at = static_cast<float>(i) / kLines;
    PhVector2f a = bent(at, 0.0f), b = bent(0.0f, at);
    for (int step = 1; step <= kSteps; ++step) {
      const float t = static_cast<float>(step) / kSteps;
      const PhVector2f c = bent(at, t), d = bent(t, at);
      painter.line(a.x(), a.y(), c.x(), c.y(), 1, kLine);
      painter.line(b.x(), b.y(), d.x(), d.y(), 1, kLine);
      a = c;
      b = d;
    }
  }

  // The field of view along the zoom.
  const float top = margin * 2.0f + height;
  const float bottom = s - margin;
  float largest = 0.0f;
  for (int i = 0; i <= 100; ++i)
    largest =
        std::max(largest, fieldOfViewAt(table, static_cast<float>(i) * 0.01f));
  if (largest <= 0.0f || bottom <= top)
    return image;
  const auto plot = [&](float zoom, float fov) {
    return PhVector2f(margin + zoom * width,
                      bottom - fov / largest * (bottom - top));
  };
  painter.line(margin, bottom, margin + width, bottom, 1, kFaint);
  PhVector2f last = plot(0.0f, fieldOfViewAt(table, 0.0f));
  for (int i = 1; i <= 100; ++i) {
    const float zoom = static_cast<float>(i) * 0.01f;
    const PhVector2f next = plot(zoom, fieldOfViewAt(table, zoom));
    painter.line(last.x(), last.y(), next.x(), next.y(), 1, kLine);
    last = next;
  }
  for (const PhLensPoint &point : table.points()) {
    const PhVector2f at = plot(point.zoom, fieldOfViewAt(table, point.zoom));
    painter.cross(at.x(), at.y(), std::max(2, size / 64), kMark);
  }
  return image;
}
