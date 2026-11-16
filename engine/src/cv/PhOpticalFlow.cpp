#include "cv/PhOpticalFlow.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace {

const float *flowData(const PhImage &flow) {
  return reinterpret_cast<const float *>(flow.data());
}

// The Middlebury colour wheel (Baker et al., "A Database and Evaluation
// Methodology for Optical Flow", 2007): red to yellow to green to cyan to
// blue to magenta, with more steps where the eye tells hues apart.
const std::vector<std::array<float, 3>> &colourWheel() {
  static const std::vector<std::array<float, 3>> wheel = [] {
    std::vector<std::array<float, 3>> w;
    const auto ramp = [&](int steps, auto colour) {
      for (int i = 0; i < steps; ++i)
        w.push_back(colour(static_cast<float>(i) / steps));
    };
    ramp(15, [](float t) { return std::array<float, 3>{1.0f, t, 0.0f}; });
    ramp(6, [](float t) { return std::array<float, 3>{1.0f - t, 1.0f, 0.0f}; });
    ramp(4, [](float t) { return std::array<float, 3>{0.0f, 1.0f, t}; });
    ramp(11,
         [](float t) { return std::array<float, 3>{0.0f, 1.0f - t, 1.0f}; });
    ramp(13, [](float t) { return std::array<float, 3>{t, 0.0f, 1.0f}; });
    ramp(6, [](float t) { return std::array<float, 3>{1.0f, 0.0f, 1.0f - t}; });
    return w;
  }();
  return wheel;
}

// The source pixels an output pixel covers along one axis: averaged over its
// footprint when shrinking.
struct Footprint {
  std::vector<int> first, last;
  Footprint(int from, int to) : first(to), last(to) {
    const double step = static_cast<double>(from) / to;
    for (int o = 0; o < to; ++o) {
      first[o] =
          std::clamp(static_cast<int>(std::floor(o * step)), 0, from - 1);
      last[o] = std::clamp(static_cast<int>(std::floor((o + 1) * step)),
                           first[o] + 1, from);
    }
  }
};

} // namespace

bool phIsFlow(const PhImage &image) {
  return image.isValid() && image.format() == PhPixelFormat::RG32F;
}

PhVector2f phFlowAt(const PhImage &flow, float x, float y) {
  if (!phIsFlow(flow))
    return PhVector2f::Zero();
  const int w = flow.width(), h = flow.height();
  const float *v = flowData(flow);
  x = std::clamp(x, 0.0f, static_cast<float>(w - 1));
  y = std::clamp(y, 0.0f, static_cast<float>(h - 1));
  const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
  const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
  const float fx = x - static_cast<float>(x0), fy = y - static_cast<float>(y0);
  PhVector2f out;
  for (int c = 0; c < 2; ++c) {
    const auto at = [&](int px, int py) {
      return v[(static_cast<size_t>(py) * w + px) * 2 + c];
    };
    const float top = at(x0, y0) + fx * (at(x1, y0) - at(x0, y0));
    const float bottom = at(x0, y1) + fx * (at(x1, y1) - at(x0, y1));
    out[c] = top + fy * (bottom - top);
  }
  return out;
}

std::shared_ptr<PhImage> phResizeFlow(const PhImage &flow, int width,
                                      int height) {
  if (!phIsFlow(flow) || width <= 0 || height <= 0)
    return nullptr;
  auto out = std::make_shared<PhImage>(width, height, PhPixelFormat::RG32F);
  float *dst = reinterpret_cast<float *>(out->data());
  const float sx = static_cast<float>(flow.width()) / width;
  const float sy = static_cast<float>(flow.height()) / height;
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const PhVector2f m =
          phFlowAt(flow, (x + 0.5f) * sx - 0.5f, (y + 0.5f) * sy - 0.5f);
      float *p = dst + (static_cast<size_t>(y) * width + x) * 2;
      p[0] = m.x() / sx;
      p[1] = m.y() / sy;
    }
  return out;
}

float phLargestMotion(const PhImage &flow) {
  if (!phIsFlow(flow))
    return 0.0f;
  const float *v = flowData(flow);
  const size_t n = static_cast<size_t>(flow.width()) * flow.height();
  float largest = 0.0f;
  for (size_t i = 0; i < n; ++i) {
    const float dx = v[i * 2], dy = v[i * 2 + 1];
    if (std::isfinite(dx) && std::isfinite(dy))
      largest = std::max(largest, dx * dx + dy * dy);
  }
  return std::sqrt(largest);
}

std::shared_ptr<PhImage> phColorizeFlow(const PhImage &flow, float maxMotion,
                                        PhFlowColours colours) {
  if (!phIsFlow(flow))
    return nullptr;
  const float full = maxMotion > 0.0f ? maxMotion : phLargestMotion(flow);
  const float scale = full > 1e-6f ? 1.0f / full : 0.0f;
  const auto &wheel = colourWheel();
  const int steps = static_cast<int>(wheel.size());
  const int w = flow.width(), h = flow.height();
  auto out = std::make_shared<PhImage>(w, h, PhPixelFormat::RGB8);
  const float *v = flowData(flow);
  uint8_t *dst = out->data();
  const size_t n = static_cast<size_t>(w) * h;
  // std::lround for 0..255 without the library call (the largest float below
  // a half, as GCC expands lround; the same for every float in range).
  auto toByte = [](float value) {
    return static_cast<uint8_t>(value * 255.0f + 0x1.fffffep-2f);
  };
  auto motion = [&](size_t i, float &dx, float &dy) {
    dx = v[i * 2];
    dy = v[i * 2 + 1];
    if (!std::isfinite(dx) || !std::isfinite(dy))
      dx = dy = 0.0f;
  };
  if (colours == PhFlowColours::Dark) {
    for (size_t i = 0; i < n; ++i, dst += 3) {
      float dx, dy;
      motion(i, dx, dy);
      // Hue the angle (0 right, 90 down), value the speed.
      float hue = std::atan2(dy, dx) * (3.0f / std::numbers::pi_v<float>);
      if (hue < 0.0f)
        hue += 6.0f;
      const float value = std::min(std::sqrt(dx * dx + dy * dy) * scale, 1.0f);
      const int sector = std::min(static_cast<int>(hue), 5);
      const float f = hue - static_cast<float>(sector);
      const float rising = value * f, falling = value * (1.0f - f);
      const std::array<std::array<float, 3>, 6> rgb{{{value, rising, 0.0f},
                                                     {falling, value, 0.0f},
                                                     {0.0f, value, rising},
                                                     {0.0f, falling, value},
                                                     {rising, 0.0f, value},
                                                     {value, 0.0f, falling}}};
      for (int c = 0; c < 3; ++c)
        dst[c] = toByte(rgb[sector][c]);
    }
    return out;
  }
  for (size_t i = 0; i < n; ++i, dst += 3) {
    float dx, dy;
    motion(i, dx, dy);
    const float radius = std::sqrt(dx * dx + dy * dy) * scale;
    // atan2(-v, -u) as the benchmark's code: right is the wheel's start.
    const float a = std::atan2(-dy, -dx) / std::numbers::pi_v<float>;
    // Never negative, so truncating is the floor.
    const float fk = (a + 1.0f) * 0.5f * static_cast<float>(steps - 1);
    const int whole = static_cast<int>(fk);
    const int k0 = whole % steps;
    const int k1 = (k0 + 1) % steps;
    const float f = fk - static_cast<float>(whole);
    for (int c = 0; c < 3; ++c) {
      float colour = (1.0f - f) * wheel[k0][c] + f * wheel[k1][c];
      // Still is white; full strength the wheel's colour; past it, darker.
      colour =
          radius <= 1.0f ? 1.0f - radius * (1.0f - colour) : colour * 0.75f;
      dst[c] = toByte(std::clamp(colour, 0.0f, 1.0f));
    }
  }
  return out;
}

namespace {

PhFlowMeasure measureBox(const PhImage &flow, int x0, int y0, int x1, int y1,
                         float threshold) {
  PhFlowMeasure measure;
  const int w = flow.width();
  const float toWidths = 1.0f / static_cast<float>(w);
  const float *v = flowData(flow);
  double sumSpeed = 0.0, sumX = 0.0, sumY = 0.0;
  int64_t count = 0, moving = 0;
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x) {
      const float *p = v + (static_cast<size_t>(y) * w + x) * 2;
      if (!std::isfinite(p[0]) || !std::isfinite(p[1]))
        continue;
      const float dx = p[0] * toWidths, dy = p[1] * toWidths;
      const float length = std::sqrt(dx * dx + dy * dy);
      ++count;
      sumSpeed += length;
      if (length > threshold) {
        ++moving;
        sumX += dx;
        sumY += dy;
      }
    }
  if (count == 0)
    return measure;
  measure.speed = static_cast<float>(sumSpeed / count);
  measure.activity = static_cast<float>(moving) / static_cast<float>(count);
  if (moving > 0) {
    measure.motion = PhVector2f(static_cast<float>(sumX / moving),
                                static_cast<float>(sumY / moving));
    measure.direction = std::atan2(measure.motion.y(), measure.motion.x()) *
                        180.0f / std::numbers::pi_v<float>;
  }
  return measure;
}

} // namespace

PhFlowMeasure phMeasureFlow(const PhImage &flow, const PhFlowRegion &region,
                            float threshold) {
  if (!phIsFlow(flow))
    return {};
  const int w = flow.width(), h = flow.height();
  const auto edge = [](float share, int size) {
    return std::clamp(static_cast<int>(std::lround(share * size)), 0, size);
  };
  const int x0 = edge(region.x, w), y0 = edge(region.y, h);
  const int x1 = std::max(x0 + 1, edge(region.x + region.width, w));
  const int y1 = std::max(y0 + 1, edge(region.y + region.height, h));
  if (x0 >= w || y0 >= h)
    return {};
  return measureBox(flow, x0, y0, std::min(x1, w), std::min(y1, h), threshold);
}

std::vector<PhFlowMeasure> phMeasureFlowGrid(const PhImage &flow, int columns,
                                             int rows, float threshold) {
  std::vector<PhFlowMeasure> cells;
  if (!phIsFlow(flow) || columns <= 0 || rows <= 0)
    return cells;
  const int w = flow.width(), h = flow.height();
  cells.reserve(static_cast<size_t>(columns) * rows);
  for (int r = 0; r < rows; ++r)
    for (int c = 0; c < columns; ++c) {
      const int x0 = c * w / columns,
                x1 = std::max(x0 + 1, (c + 1) * w / columns);
      const int y0 = r * h / rows, y1 = std::max(y0 + 1, (r + 1) * h / rows);
      cells.push_back(measureBox(flow, std::min(x0, w - 1), std::min(y0, h - 1),
                                 std::min(x1, w), std::min(y1, h), threshold));
    }
  return cells;
}

std::shared_ptr<const PhImage>
phFlowPicture(const std::shared_ptr<const PhImage> &picture, int resolution) {
  if (!picture || !picture->isValid())
    return nullptr;
  std::shared_ptr<const PhImage> rgb = picture;
  if (rgb->format() != PhPixelFormat::RGB8)
    rgb = PhImageOps::convert(*rgb, PhPixelFormat::RGB8);
  if (!rgb)
    return nullptr;
  const int sw = rgb->width(), sh = rgb->height();
  const int shorter = std::min(sw, sh);
  if (resolution <= 0 || resolution >= shorter)
    return rgb;
  const double scale = static_cast<double>(resolution) / shorter;
  const int w = std::max(1, static_cast<int>(std::lround(sw * scale)));
  const int h = std::max(1, static_cast<int>(std::lround(sh * scale)));
  const Footprint across(sw, w), down(sh, h);
  auto out = std::make_shared<PhImage>(w, h, PhPixelFormat::RGB8);
  const uint8_t *src = rgb->data();
  uint8_t *dst = out->data();
  std::vector<uint32_t> row(static_cast<size_t>(sw) * 3);
  for (int y = 0; y < h; ++y) {
    std::fill(row.begin(), row.end(), 0u);
    for (int sy = down.first[y]; sy < down.last[y]; ++sy) {
      const uint8_t *line = src + static_cast<size_t>(sy) * sw * 3;
      for (size_t i = 0; i < row.size(); ++i)
        row[i] += line[i];
    }
    const uint32_t tall = static_cast<uint32_t>(down.last[y] - down.first[y]);
    for (int x = 0; x < w; ++x) {
      const uint32_t wide =
          static_cast<uint32_t>(across.last[x] - across.first[x]);
      const uint32_t area = tall * wide;
      for (int c = 0; c < 3; ++c) {
        uint32_t sum = 0;
        for (int sx = across.first[x]; sx < across.last[x]; ++sx)
          sum += row[static_cast<size_t>(sx) * 3 + c];
        dst[(static_cast<size_t>(y) * w + x) * 3 + c] =
            static_cast<uint8_t>((sum + area / 2) / area);
      }
    }
  }
  return out;
}

// ── PhFlowSequence ───────────────────────────────────────────────────────

struct PhFlowSequence::Impl {
  std::unique_ptr<PhDenseFlowStep> step;
  std::shared_ptr<const PhImage> previous;
  // Whether the last pair ran: the next may start from its flow.
  bool continues = false;
  float milliseconds = 0.0f;
};

PhFlowSequence::PhFlowSequence(std::unique_ptr<PhDenseFlowStep> step)
    : _impl(std::make_unique<Impl>()) {
  _impl->step = std::move(step);
}

PhFlowSequence::~PhFlowSequence() = default;

void PhFlowSequence::reset() {
  _impl->previous.reset();
  _impl->continues = false;
}

float PhFlowSequence::milliseconds() const { return _impl->milliseconds; }

bool PhFlowSequence::push(const std::shared_ptr<const PhImage> &picture,
                          int resolution, std::shared_ptr<PhImage> &flow,
                          std::string &error) {
  flow.reset();
  if (!_impl->step) {
    error = "No way of finding the flow.";
    return false;
  }
  auto next = phFlowPicture(picture, resolution);
  if (!next) {
    error = "The picture cannot be read.";
    return false;
  }
  auto previous = std::exchange(_impl->previous, next);
  if (!previous || previous->width() != next->width() ||
      previous->height() != next->height()) {
    _impl->continues = false;
    return false;
  }
  auto made = std::make_shared<PhImage>();
  const int64_t start = PhFrameStamp::now();
  const bool ran =
      _impl->step->run(*previous, *next, _impl->continues, *made, error);
  _impl->milliseconds = static_cast<float>(PhFrameStamp::now() - start) * 1e-6f;
  _impl->continues = ran;
  if (!ran)
    return false;
  if (!phIsFlow(*made) || made->width() != next->width() ||
      made->height() != next->height()) {
    error = "The way gave no flow of the picture's size.";
    _impl->continues = false;
    return false;
  }
  flow = std::move(made);
  return true;
}

// ── Points through a dense flow ───────────────────────────────────────────

namespace {

class PhFlowPointsStep final : public PhPointFlowStep {
  std::unique_ptr<PhDenseFlowStep> _dense;
  const PhImage *_lastNext = nullptr;

public:
  explicit PhFlowPointsStep(std::unique_ptr<PhDenseFlowStep> dense)
      : _dense(std::move(dense)) {}

  bool run(const PhImage &previous, const PhImage &next,
           const std::vector<PhVector2f> &points,
           std::vector<PhVector2f> &moved, std::vector<uint8_t> &found,
           std::string &error) override {
    PhImage flow;
    // Followed back, the pair is the other way round: nothing to continue.
    const bool continues = &previous == _lastNext;
    _lastNext = &next;
    if (!_dense->run(previous, next, continues, flow, error))
      return false;
    moved.resize(points.size());
    found.resize(points.size());
    const float w = static_cast<float>(next.width());
    const float h = static_cast<float>(next.height());
    for (size_t i = 0; i < points.size(); ++i) {
      moved[i] = points[i] + phFlowAt(flow, points[i].x(), points[i].y());
      found[i] = moved[i].x() >= 0.0f && moved[i].y() >= 0.0f &&
                 moved[i].x() <= w - 1.0f && moved[i].y() <= h - 1.0f;
    }
    return true;
  }
};

} // namespace

std::unique_ptr<PhPointFlowStep>
phPointsThroughFlow(std::unique_ptr<PhDenseFlowStep> dense) {
  if (!dense)
    return nullptr;
  return std::make_unique<PhFlowPointsStep>(std::move(dense));
}

// ── PhPointTracker ────────────────────────────────────────────────────────

struct PhPointTracker::Impl {
  std::unique_ptr<PhPointFlowStep> step;
  std::shared_ptr<const PhImage> previous;
  std::vector<PhTrackedPoint> points;
  std::vector<PhVector2f> seeded;
  bool reseed = false;
  float maxError = 1.0f;
  float milliseconds = 0.0f;
};

PhPointTracker::PhPointTracker(std::unique_ptr<PhPointFlowStep> step)
    : _impl(std::make_unique<Impl>()) {
  _impl->step = std::move(step);
}

PhPointTracker::~PhPointTracker() = default;

void PhPointTracker::seed(std::vector<PhVector2f> points) {
  _impl->seeded = std::move(points);
  _impl->reseed = true;
}

void PhPointTracker::setMaxError(float pixels) {
  _impl->maxError = std::max(0.0f, pixels);
}

const std::vector<PhTrackedPoint> &PhPointTracker::points() const {
  return _impl->points;
}

int PhPointTracker::foundCount() const {
  return static_cast<int>(
      std::count_if(_impl->points.begin(), _impl->points.end(),
                    [](const PhTrackedPoint &p) { return p.found; }));
}

float PhPointTracker::milliseconds() const { return _impl->milliseconds; }

bool PhPointTracker::track(const std::shared_ptr<const PhImage> &picture,
                           std::string &error) {
  if (!_impl->step) {
    error = "No way of following points.";
    return false;
  }
  auto next = phFlowPicture(picture, 0);
  if (!next) {
    error = "The picture cannot be read.";
    return false;
  }
  auto previous = std::exchange(_impl->previous, next);
  if (_impl->reseed) {
    _impl->reseed = false;
    _impl->points.clear();
    for (const PhVector2f &point : _impl->seeded) {
      PhTrackedPoint tracked;
      tracked.position = point;
      tracked.found = std::isfinite(point.x()) && std::isfinite(point.y()) &&
                      point.x() >= 0.0f && point.y() >= 0.0f &&
                      point.x() <= next->width() - 1.0f &&
                      point.y() <= next->height() - 1.0f;
      _impl->points.push_back(tracked);
    }
    return true;
  }
  if (!previous || previous->width() != next->width() ||
      previous->height() != next->height()) {
    // Another size: what was followed is not in this picture.
    for (PhTrackedPoint &point : _impl->points)
      point.found = false;
    return true;
  }

  std::vector<size_t> which;
  std::vector<PhVector2f> from;
  for (size_t i = 0; i < _impl->points.size(); ++i)
    if (_impl->points[i].found) {
      which.push_back(i);
      from.push_back(_impl->points[i].position);
    }
  if (from.empty())
    return true;

  const int64_t start = PhFrameStamp::now();
  std::vector<PhVector2f> moved, back;
  std::vector<uint8_t> found, foundBack;
  bool ran = _impl->step->run(*previous, *next, from, moved, found, error);
  const bool check = ran && _impl->maxError > 0.0f;
  if (check)
    ran = _impl->step->run(*next, *previous, moved, back, foundBack, error);
  _impl->milliseconds = static_cast<float>(PhFrameStamp::now() - start) * 1e-6f;
  if (!ran)
    return false;
  if (moved.size() != from.size() || found.size() != from.size() ||
      (check &&
       (back.size() != from.size() || foundBack.size() != from.size()))) {
    error = "The way did not answer for every point.";
    return false;
  }
  for (size_t k = 0; k < which.size(); ++k) {
    PhTrackedPoint &point = _impl->points[which[k]];
    bool kept = found[k] != 0 && std::isfinite(moved[k].x()) &&
                std::isfinite(moved[k].y());
    point.error = 0.0f;
    if (kept && check) {
      kept = foundBack[k] != 0;
      point.error = (back[k] - from[k]).length();
      kept = kept && point.error <= _impl->maxError;
    }
    if (kept)
      point.position = moved[k];
    point.found = kept;
  }
  return true;
}

PH_REGISTRATION {
  PhEnum<PhFlowKind>("FlowKind")
      .module("CV")
      .value("Dense", PhFlowKind::Dense)
      .value("Points", PhFlowKind::Points);
  PhEnum<PhFlowQuality>("FlowQuality")
      .module("CV")
      .value("Fast", PhFlowQuality::Fast)
      .value("Balanced", PhFlowQuality::Balanced)
      .value("Fine", PhFlowQuality::Fine);
  PhEnum<PhFlowColours>("FlowColours")
      .module("CV")
      .value("Wheel", PhFlowColours::Wheel)
      .value("Dark", PhFlowColours::Dark);
  PhEnum<PhFlowModelValues>("FlowModelValues")
      .module("CV")
      .value("Auto", PhFlowModelValues::Auto)
      .value("Byte", PhFlowModelValues::Byte)
      .value("Unit", PhFlowModelValues::Unit)
      .value("Centered", PhFlowModelValues::Centered);
}
