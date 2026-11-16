#include "calibration/PhDelayMeasure.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <numeric>

#include <Eigen/Geometry>

namespace {

// A column or a row of a picture, averaged, this long at most: finer says
// nothing more about a shift, which is found to a fraction of one of these.
constexpr int kProfileLength = 512;
// Least motion to go by, in pixels per frame on average: below this a shift is
// not told from the noise in the measuring of it.
constexpr double kFewestPixels = 0.1;
// Least agreement to call an answer. A picture and a tracker of the same motion
// read 0.9 and up.
constexpr double kLeastMatch = 0.6;
constexpr double kLagStep = 0.001;

std::vector<float> normalised(std::vector<float> profile) {
  if (profile.empty())
    return profile;
  const float mean = std::accumulate(profile.begin(), profile.end(), 0.0f) /
                     static_cast<float>(profile.size());
  for (float &value : profile)
    value -= mean;
  return profile;
}

float spreadOf(const std::vector<float> &profile) {
  float sum = 0.0f;
  for (const float value : profile)
    sum += value * value;
  return profile.empty() ? 0.0f
                         : std::sqrt(sum / static_cast<float>(profile.size()));
}

// How far `to` is shifted from `from`, over [begin, end) of `from`.
bool shiftBetween(const std::vector<float> &from, const std::vector<float> &to,
                  int begin, int end, float &shift) {
  const int length = static_cast<int>(from.size());
  const int most = length / 6;
  std::vector<float> costs(2 * most + 1, 0.0f);
  int bestIndex = -1;
  for (int s = -most; s <= most; ++s) {
    const int first = std::max(begin, -s);
    const int last = std::min(end, length - s);
    if (last - first < (end - begin) / 3)
      continue;
    float cost = 0.0f;
    for (int i = first; i < last; ++i)
      cost += std::abs(to[i + s] - from[i]);
    cost /= static_cast<float>(last - first);
    costs[s + most] = cost;
    if (bestIndex < 0 || cost < costs[bestIndex])
      bestIndex = s + most;
  }
  if (bestIndex < 0)
    return false;
  float fraction = 0.0f;
  if (bestIndex > 0 && bestIndex < 2 * most && costs[bestIndex - 1] > 0.0f &&
      costs[bestIndex + 1] > 0.0f) {
    // The cost of a sum of absolute differences is a V near its least, not a
    // parabola: the two sides' slopes meet at the shift.
    const float left = costs[bestIndex - 1] - costs[bestIndex];
    const float right = costs[bestIndex + 1] - costs[bestIndex];
    const float steeper = std::max(left, right);
    if (steeper > 0.0f)
      fraction = 0.5f * (left - right) / steeper;
  }
  shift = static_cast<float>(bestIndex - most) + fraction;
  return true;
}

// What was tried, what the two signals said at each lag.
struct Scan {
  double best = -2.0;
  double bestLag = 0.0;
  double second = -2.0;
  double secondLag = 0.0;
};

using Motion = std::function<bool(int64_t, int64_t, double &, double &)>;

PhDelaySolution scanLags(
    const std::vector<PhPictureStep> &steps,
    const std::function<void(const PhPictureStep &, double &, double &)> &seen,
    const Motion &told, double shortest, double longest, const char *moveHow) {
  PhDelaySolution solution;
  if (steps.size() < 30) {
    solution.error = "too few pictures: keep going for a few seconds";
    return solution;
  }
  std::vector<double> lags;
  std::vector<double> matches;
  for (double lag = shortest; lag <= longest + 1e-9; lag += kLagStep) {
    const int64_t lagNs = static_cast<int64_t>(lag * 1e9);
    double product = 0.0;
    double picture = 0.0;
    double tracker = 0.0;
    size_t used = 0;
    for (const PhPictureStep &step : steps) {
      double tx = 0.0;
      double ty = 0.0;
      if (!told(step.fromNs - lagNs, step.toNs - lagNs, tx, ty))
        continue;
      double px = 0.0;
      double py = 0.0;
      seen(step, px, py);
      product += px * tx + py * ty;
      picture += px * px + py * py;
      tracker += tx * tx + ty * ty;
      ++used;
    }
    if (used < steps.size() / 2 || picture <= 0.0 || tracker <= 0.0)
      continue;
    lags.push_back(lag);
    matches.push_back(product / std::sqrt(picture * tracker));
  }
  if (matches.size() < 3) {
    solution.error = "the tracker said nothing over those moments, or nothing "
                     "moved";
    return solution;
  }
  const size_t best = static_cast<size_t>(
      std::max_element(matches.begin(), matches.end()) - matches.begin());
  solution.match = matches[best];
  solution.seconds = lags[best];
  if (best > 0 && best + 1 < matches.size()) {
    const double before = matches[best - 1];
    const double after = matches[best + 1];
    const double bend = before - 2.0 * matches[best] + after;
    if (bend < 0.0)
      solution.seconds += 0.5 * (before - after) / bend * kLagStep;
  }
  if (solution.match < kLeastMatch) {
    solution.error = std::format(
        "the picture and the tracker do not agree at any lag (best {:.2f}): {}",
        solution.match, moveHow);
    return solution;
  }
  // A second peak about as high: a regular motion, where one period later fits
  // as well. Picking one would be a guess that could be off by that period.
  for (size_t i = 1; i + 1 < matches.size(); ++i)
    if (matches[i] >= matches[i - 1] && matches[i] >= matches[i + 1] &&
        std::abs(lags[i] - lags[best]) > 0.03 &&
        matches[i] > 0.97 * matches[best]) {
      solution.error =
          std::format("lags of {:.0f} and {:.0f} ms fit as well: {}",
                      lags[best] * 1e3, lags[i] * 1e3, "move less regularly");
      return solution;
    }
  solution.solved = true;
  return solution;
}

} // namespace

struct PhPictureMotionMeter::Impl {
  std::vector<float> columns;
  std::vector<float> rows;
  int width = 0;
  int height = 0;
  int64_t timeNs = 0;
};

PhPictureMotionMeter::PhPictureMotionMeter()
    : _impl(std::make_unique<Impl>()) {}
PhPictureMotionMeter::~PhPictureMotionMeter() = default;

bool PhPictureMotionMeter::add(const PhImage &picture, int64_t timeNs,
                               PhPictureStep &step) {
  std::shared_ptr<PhImage> converted;
  const PhImage *source = &picture;
  if (picture.format() != PhPixelFormat::RGBA8) {
    converted = PhImageOps::convert(picture, PhPixelFormat::RGBA8);
    if (!converted)
      return false;
    source = converted.get();
  }
  const int width = source->width();
  const int height = source->height();
  if (width < 16 || height < 16)
    return false;
  const int columnCount = std::min(width, kProfileLength);
  const int rowCount = std::min(height, kProfileLength);
  std::vector<float> columns(columnCount, 0.0f);
  std::vector<float> rows(rowCount, 0.0f);
  // ⚠️ By how many pixels each holds: 640 columns into 512 bins is one pixel in
  // some and two in others, and dividing them all alike draws a comb on the
  // profile that does not move with the picture. A shift then reads as none.
  std::vector<int> columnPixels(columnCount, 0);
  std::vector<int> rowPixels(rowCount, 0);
  const uint8_t *data = source->data();
  const size_t stride = static_cast<size_t>(width) * 4;
  for (int y = 0; y < height; ++y) {
    const uint8_t *row = data + stride * y;
    const int rowBin = y * rowCount / height;
    for (int x = 0; x < width; ++x) {
      const float luma = static_cast<float>(row[x * 4 + 1]);
      const int columnBin = x * columnCount / width;
      columns[columnBin] += luma;
      ++columnPixels[columnBin];
      rows[rowBin] += luma;
      ++rowPixels[rowBin];
    }
  }
  for (int i = 0; i < columnCount; ++i)
    columns[i] /= static_cast<float>(std::max(columnPixels[i], 1));
  for (int i = 0; i < rowCount; ++i)
    rows[i] /= static_cast<float>(std::max(rowPixels[i], 1));
  columns = normalised(std::move(columns));
  rows = normalised(std::move(rows));

  Impl &impl = *_impl;
  const bool hasLast =
      impl.width == width && impl.height == height && !impl.columns.empty();
  bool found = false;
  if (hasLast && spreadOf(columns) > 0.05f) {
    float x = 0.0f;
    float y = 0.0f;
    float left = 0.0f;
    float right = 0.0f;
    const bool sideways =
        shiftBetween(impl.columns, columns, 0, columnCount, x);
    const bool upDown = spreadOf(rows) > 0.05f
                            ? shiftBetween(impl.rows, rows, 0, rowCount, y)
                            : false;
    const bool leftOk =
        shiftBetween(impl.columns, columns, 0, columnCount / 2, left);
    const bool rightOk = shiftBetween(impl.columns, columns, columnCount / 2,
                                      columnCount, right);
    if (sideways) {
      const float toPixels =
          static_cast<float>(width) / static_cast<float>(columnCount);
      step.fromNs = impl.timeNs;
      step.toNs = timeNs;
      step.x = x * toPixels;
      step.y =
          upDown ? y * static_cast<float>(height) / static_cast<float>(rowCount)
                 : 0.0f;
      // The two halves' middles are half the picture apart.
      step.scale =
          leftOk && rightOk
              ? (right - left) / (0.5f * static_cast<float>(columnCount))
              : 0.0f;
      found = true;
    }
  }
  impl.columns = std::move(columns);
  impl.rows = std::move(rows);
  impl.width = width;
  impl.height = height;
  impl.timeNs = timeNs;
  return found;
}

PhDelaySolution phMeasurePoseDelay(const std::vector<PhPictureStep> &steps,
                                   const std::vector<PhTurnSample> &turns,
                                   double shortest, double longest) {
  if (turns.size() < 8) {
    PhDelaySolution none;
    none.error = "the tracker has said nothing: is it sending?";
    return none;
  }
  double moved = 0.0;
  for (const PhPictureStep &step : steps)
    moved += std::hypot(step.x, step.y);
  if (steps.empty() ||
      moved / static_cast<double>(steps.size()) < kFewestPixels) {
    PhDelaySolution none;
    none.error = "the picture hardly moved: pan and tilt the camera, about "
                 "something with detail in it";
    return none;
  }
  const auto rotationAt = [&](int64_t timeNs, Eigen::Quaternionf &out) {
    if (timeNs < turns.front().timeNs || timeNs > turns.back().timeNs)
      return false;
    const auto after =
        std::lower_bound(turns.begin(), turns.end(), timeNs,
                         [](const PhTurnSample &sample, int64_t t) {
                           return sample.timeNs < t;
                         });
    if (after == turns.begin()) {
      out = after->rotation.toEigen();
      return true;
    }
    const auto before = after - 1;
    const double span = static_cast<double>(after->timeNs - before->timeNs);
    const float amount =
        span > 0.0 ? static_cast<float>(
                         static_cast<double>(timeNs - before->timeNs) / span)
                   : 0.0f;
    out = before->rotation.toEigen().slerp(amount, after->rotation.toEigen());
    return true;
  };
  return scanLags(
      steps,
      [](const PhPictureStep &step, double &x, double &y) {
        x = step.x;
        y = step.y;
      },
      [&](int64_t fromNs, int64_t toNs, double &x, double &y) {
        Eigen::Quaternionf from, to;
        if (!rotationAt(fromNs, from) || !rotationAt(toNs, to))
          return false;
        // The turn in the camera's own axes. A turn about +y looks to the right
        // and the picture's content goes left; about +x looks down and it goes
        // up. Its size is the focal length, which correlation does not ask.
        const Eigen::AngleAxisf turn(from.conjugate() * to);
        const Eigen::Vector3f axis = turn.axis() * turn.angle();
        x = -axis.y();
        y = -axis.x();
        return true;
      },
      shortest, longest,
      "is it the camera that is turning, and is this its tracker?");
}

PhDelaySolution phMeasureLensDelay(const std::vector<PhPictureStep> &steps,
                                   const std::vector<PhRingSample> &rings,
                                   double shortest, double longest) {
  if (rings.size() < 8) {
    PhDelaySolution none;
    none.error = "the encoder has said nothing: is it sending?";
    return none;
  }
  double grew = 0.0;
  for (const PhPictureStep &step : steps)
    grew += std::abs(step.scale);
  if (steps.empty() || grew / static_cast<double>(steps.size()) < 1e-4) {
    PhDelaySolution none;
    none.error = "the picture hardly grew or shrank: work the zoom";
    return none;
  }
  const auto ringAt = [&](int64_t timeNs, double &out) {
    if (timeNs < rings.front().timeNs || timeNs > rings.back().timeNs)
      return false;
    const auto after =
        std::lower_bound(rings.begin(), rings.end(), timeNs,
                         [](const PhRingSample &sample, int64_t t) {
                           return sample.timeNs < t;
                         });
    if (after == rings.begin()) {
      out = after->position;
      return true;
    }
    const auto before = after - 1;
    const double span = static_cast<double>(after->timeNs - before->timeNs);
    const double amount =
        span > 0.0 ? static_cast<double>(timeNs - before->timeNs) / span : 0.0;
    out = before->position + amount * (after->position - before->position);
    return true;
  };
  return scanLags(
      steps,
      [](const PhPictureStep &step, double &x, double &y) {
        x = step.scale;
        y = 0.0;
      },
      [&](int64_t fromNs, int64_t toNs, double &x, double &y) {
        double from = 0.0;
        double to = 0.0;
        if (!ringAt(fromNs, from) || !ringAt(toNs, to))
          return false;
        x = to - from;
        y = 0.0;
        return true;
      },
      shortest, longest, "is this the encoder of this camera's lens?");
}
