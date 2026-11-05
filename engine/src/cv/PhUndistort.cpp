#include "PhUndistort.hpp"
#include "PhImageOps.hpp"
#include "PhReflection.hpp"
#include "PhThread.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>

namespace {

// Enough to follow a lens's curve along an edge of the frame.
constexpr int kEdgeSamples = 33;
// A fisheye reaches nearly 90 degrees, which a flat picture holds only at a
// vanishing scale: past this there is nothing left to look at.
constexpr float kSmallestScale = 0.1f;

// Below this a thread costs more than it brings.
constexpr int kFewestPixelsToShare = 250000;

// `work(first, last)` over the rows, on this thread and a few others. A 1080p
// picture on one thread is most of a frame, and it arrives every frame.
template <typename Work> void overRows(int width, int height, Work work) {
  const int shares =
      width * height < kFewestPixelsToShare
          ? 1
          : std::min(static_cast<int>(PhThread::backgroundComputeThreads()),
                     height);
  std::vector<std::jthread> others;
  others.reserve(static_cast<size_t>(shares - 1));
  for (int i = 1; i < shares; ++i)
    others.emplace_back(work, height * i / shares, height * (i + 1) / shares);
  work(0, height / shares);
}

template <int Channels>
void sampleInto(const uint8_t *in, uint8_t *out, size_t width, uint32_t pixel,
                int alongX, int alongY) {
  const uint8_t *a = in + static_cast<size_t>(pixel) * Channels;
  const uint8_t *b = a + Channels;
  const uint8_t *c = a + width * Channels;
  const uint8_t *d = c + Channels;
  const int x1 = alongX;
  const int x0 = 256 - x1;
  const int y1 = alongY;
  const int y0 = 256 - y1;
  for (int i = 0; i < Channels; ++i)
    out[i] = static_cast<uint8_t>(
        (((a[i] * x0 + b[i] * x1) * y0 + (c[i] * x0 + d[i] * x1) * y1) +
         (1 << 15)) >>
        16);
}

} // namespace

PhCameraIntrinsics phStraightLens(const PhCameraIntrinsics &lens,
                                  PhUndistortFit fit) {
  PhCameraIntrinsics straight = lens;
  straight.distortion = PhLensDistortion::None;
  straight.coeffs = {};
  if (fit == PhUndistortFit::SameLens || !lens.hasDistortion() ||
      !lens.isValid())
    return straight;

  // Where the edge of the frame goes once straight: its innermost and outermost
  // on each side.
  const float infinity = std::numeric_limits<float>::infinity();
  float leftIn = -infinity, leftOut = infinity;
  float rightIn = infinity, rightOut = -infinity;
  float topIn = -infinity, topOut = infinity;
  float bottomIn = infinity, bottomOut = -infinity;
  const auto ideal = [&](float u, float v) {
    return lens.undistort(
        PhVector2f((u - lens.cx) / lens.fx, (v - lens.cy) / lens.fy));
  };
  const float lastX = static_cast<float>(lens.width - 1);
  const float lastY = static_cast<float>(lens.height - 1);
  for (int i = 0; i < kEdgeSamples; ++i) {
    const float t = static_cast<float>(i) / (kEdgeSamples - 1);
    const PhVector2f left = ideal(0.0f, t * lastY);
    const PhVector2f right = ideal(lastX, t * lastY);
    const PhVector2f top = ideal(t * lastX, 0.0f);
    const PhVector2f bottom = ideal(t * lastX, lastY);
    leftIn = std::max(leftIn, left.x());
    leftOut = std::min(leftOut, left.x());
    rightIn = std::min(rightIn, right.x());
    rightOut = std::max(rightOut, right.x());
    topIn = std::max(topIn, top.y());
    topOut = std::min(topOut, top.y());
    bottomIn = std::min(bottomIn, bottom.y());
    bottomOut = std::max(bottomOut, bottom.y());
  }

  const bool inside = fit == PhUndistortFit::Inside;
  const float x0 = inside ? leftIn : leftOut;
  const float x1 = inside ? rightIn : rightOut;
  const float y0 = inside ? topIn : topOut;
  const float y1 = inside ? bottomIn : bottomOut;
  if (!(x1 > x0) || !(y1 > y0))
    return straight;

  // One scale for both directions: a circle stays a circle.
  const float acrossScale = lastX / (lens.fx * (x1 - x0));
  const float downScale = lastY / (lens.fy * (y1 - y0));
  const float scale =
      std::max(kSmallestScale, inside ? std::max(acrossScale, downScale)
                                      : std::min(acrossScale, downScale));
  straight.fx = lens.fx * scale;
  straight.fy = lens.fy * scale;
  straight.cx = 0.5f * lastX - straight.fx * 0.5f * (x0 + x1);
  straight.cy = 0.5f * lastY - straight.fy * 0.5f * (y0 + y1);
  return straight;
}

void PhUndistorter::build(const PhCameraIntrinsics &lens, PhUndistortFit fit) {
  _lens = lens;
  _fit = fit;
  _straight = phStraightLens(lens, fit);
  _built = true;
  const int width = lens.width;
  const int height = lens.height;
  _table.assign(static_cast<size_t>(width) * height, Sample{});
  const float edgeX = static_cast<float>(width) - 0.5f;
  const float edgeY = static_cast<float>(height) - 0.5f;
  overRows(width, height, [&](int firstRow, int lastRow) {
    Sample *sample = _table.data() + static_cast<size_t>(firstRow) * width;
    for (int v = firstRow; v < lastRow; ++v) {
      const float y = (static_cast<float>(v) - _straight.cy) / _straight.fy;
      for (int u = 0; u < width; ++u, ++sample) {
        const float x = (static_cast<float>(u) - _straight.cx) / _straight.fx;
        const PhVector2f from = lens.project(PhVector3f(x, y, 1.0f));
        if (!(from.x() >= -0.5f && from.y() >= -0.5f && from.x() <= edgeX &&
              from.y() <= edgeY))
          continue;
        // In the half pixel at the edge of the picture, its last pixel.
        const float sx =
            std::clamp(from.x(), 0.0f, static_cast<float>(width - 1));
        const float sy =
            std::clamp(from.y(), 0.0f, static_cast<float>(height - 1));
        const int ix = std::min(static_cast<int>(sx), std::max(width - 2, 0));
        const int iy = std::min(static_cast<int>(sy), std::max(height - 2, 0));
        sample->pixel = static_cast<uint32_t>(iy) * width + ix;
        sample->alongX = static_cast<uint16_t>(
            std::lround((sx - static_cast<float>(ix)) * 256.0f));
        sample->alongY = static_cast<uint16_t>(
            std::lround((sy - static_cast<float>(iy)) * 256.0f));
      }
    }
  });
}

std::shared_ptr<PhImage> PhUndistorter::apply(const PhImage &picture,
                                              const PhCameraIntrinsics &lens,
                                              PhUndistortFit fit) {
  if (!lens.isValid() || !picture.isValid() || picture.width() < 2 ||
      picture.height() < 2)
    return nullptr;
  if (PhImageOps::needsExpansion(picture.format())) {
    const auto expanded = PhImageOps::convert(picture, PhPixelFormat::RGBA8);
    return expanded ? apply(*expanded, lens, fit) : nullptr;
  }
  const PhCameraIntrinsics scaled =
      lens.width == picture.width() && lens.height == picture.height()
          ? lens
          : lens.filling(picture.width(), picture.height());
  if (!_built || !(scaled == _lens) || fit != _fit)
    build(scaled, fit);

  auto out = std::make_shared<PhImage>(picture.width(), picture.height(),
                                       picture.format());
  if (!out->isValid())
    return nullptr;
  const size_t width = static_cast<size_t>(picture.width());
  const uint8_t *in = picture.data();
  uint8_t *written = out->data();
  std::memset(written, 0, out->totalBytes());
  const Sample *table = _table.data();

  const auto eachSample = [&](auto writeOne) {
    overRows(picture.width(), picture.height(), [&](int firstRow, int lastRow) {
      const size_t end = static_cast<size_t>(lastRow) * width;
      for (size_t i = static_cast<size_t>(firstRow) * width; i < end; ++i)
        if (table[i].pixel != kOutside)
          writeOne(i, table[i]);
    });
  };
  const auto blended = [&]<int Channels>() {
    eachSample([&](size_t i, const Sample &sample) {
      sampleInto<Channels>(in, written + i * Channels, width, sample.pixel,
                           sample.alongX, sample.alongY);
    });
  };
  switch (picture.format()) {
  case PhPixelFormat::R8:
    blended.operator()<1>();
    return out;
  case PhPixelFormat::RG8:
    blended.operator()<2>();
    return out;
  case PhPixelFormat::RGB8:
  case PhPixelFormat::BGR8:
    blended.operator()<3>();
    return out;
  case PhPixelFormat::RGBA8:
  case PhPixelFormat::BGRA8:
    blended.operator()<4>();
    return out;
  default:
    break;
  }
  // Float: the nearest of the four, whole.
  const size_t bytes = picture.totalBytes() / _table.size();
  eachSample([&](size_t i, const Sample &sample) {
    const size_t from = sample.pixel + (sample.alongX >= 128 ? 1u : 0u) +
                        (sample.alongY >= 128 ? width : 0u);
    std::memcpy(written + i * bytes, in + from * bytes, bytes);
  });
  return out;
}

PH_REGISTRATION {
  PhEnum<PhUndistortFit>("UndistortFit")
      .module("CV")
      .value("SameLens", PhUndistortFit::SameLens)
      .value("Inside", PhUndistortFit::Inside)
      .value("Whole", PhUndistortFit::Whole);
}
