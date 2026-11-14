#include "PhDetectionTracking.hpp"
#include "PhAssignment.hpp"
#include <Eigen/Core>
#include <Eigen/LU>
#include <algorithm>
#include <cmath>
#include <deque>
#include <numbers>
#include <optional>
#include <utility>

namespace {

using Vec4 = Eigen::Matrix<float, 4, 1>;
using Vec8 = Eigen::Matrix<float, 8, 1>;
using Mat4 = Eigen::Matrix<float, 4, 4>;
using Mat8 = Eigen::Matrix<float, 8, 8>;
using Mat48 = Eigen::Matrix<float, 4, 8>;
using Mat84 = Eigen::Matrix<float, 8, 4>;

// ByteTrack's and BoT-SORT's noise: a twentieth of the box's size for where
// it is, a hundred and sixtieth for how fast that changes, each frame.
constexpr float kPosition = 1.0f / 20.0f;
constexpr float kVelocity = 1.0f / 160.0f;
// Tracks that are one thing twice: the one followed for less goes.
constexpr float kDuplicateOverlap = 0.85f;
// Gated out of an assignment.
constexpr float kOut = 1e6f;

// What the filter is on: ByteTrack's centre, aspect (width over height) and
// height; BoT-SORT's centre, width and height; SORT's centre, area and aspect.
enum class Form : uint8_t { Xyah, Xywh, Xysr };

struct Box {
  float cx = 0.0f, cy = 0.0f, w = 0.0f, h = 0.0f;
};

Box boxOf(const PhDetection &d) {
  return {d.x + 0.5f * d.width, d.y + 0.5f * d.height, d.width, d.height};
}

float overlap(const Box &a, const Box &b) {
  const float ix =
      std::min(a.cx + 0.5f * a.w, b.cx + 0.5f * b.w) -
      std::max(a.cx - 0.5f * a.w, b.cx - 0.5f * b.w);
  const float iy =
      std::min(a.cy + 0.5f * a.h, b.cy + 0.5f * b.h) -
      std::max(a.cy - 0.5f * a.h, b.cy - 0.5f * b.h);
  if (ix <= 0.0f || iy <= 0.0f)
    return 0.0f;
  const float inter = ix * iy;
  const float uni = a.w * a.h + b.w * b.h - inter;
  return uni > 0.0f ? inter / uni : 0.0f;
}

Box lerp(const Box &a, const Box &b, float f) {
  return {a.cx + f * (b.cx - a.cx), a.cy + f * (b.cy - a.cy),
          a.w + f * (b.w - a.w), a.h + f * (b.h - a.h)};
}

class BoxFilter {
public:
  Form form = Form::Xyah;
  Vec8 x = Vec8::Zero();
  Mat8 P = Mat8::Identity();

  Vec4 measure(const Box &b) const {
    const float h = std::max(b.h, 1e-3f);
    switch (form) {
    case Form::Xyah:
      return Vec4(b.cx, b.cy, b.w / h, b.h);
    case Form::Xywh:
      return Vec4(b.cx, b.cy, b.w, b.h);
    case Form::Xysr:
      return Vec4(b.cx, b.cy, b.w * b.h, b.w / h);
    }
    return Vec4::Zero();
  }

  Box box() const {
    Box b;
    b.cx = x[0];
    b.cy = x[1];
    switch (form) {
    case Form::Xyah:
      b.h = std::max(x[3], 0.0f);
      b.w = std::max(x[2], 0.0f) * b.h;
      break;
    case Form::Xywh:
      b.w = std::max(x[2], 0.0f);
      b.h = std::max(x[3], 0.0f);
      break;
    case Form::Xysr: {
      const float s = std::max(x[2], 0.0f);
      const float r = std::max(x[3], 1e-6f);
      b.w = std::sqrt(s * r);
      b.h = b.w > 0.0f ? s / b.w : 0.0f;
      break;
    }
    }
    return b;
  }

  void start(const Box &b) {
    x.setZero();
    x.head<4>() = measure(b);
    Vec8 sd;
    const float w = std::max(b.w, 1.0f), h = std::max(b.h, 1.0f);
    switch (form) {
    case Form::Xyah:
      sd << 2 * kPosition * h, 2 * kPosition * h, 1e-2f, 2 * kPosition * h,
          10 * kVelocity * h, 10 * kVelocity * h, 1e-5f, 10 * kVelocity * h;
      break;
    case Form::Xywh:
      sd << 2 * kPosition * w, 2 * kPosition * h, 2 * kPosition * w,
          2 * kPosition * h, 10 * kVelocity * w, 10 * kVelocity * h,
          10 * kVelocity * w, 10 * kVelocity * h;
      break;
    case Form::Xysr:
      // SORT's: unsure of the speeds above all; nothing on the aspect's.
      sd << std::sqrt(10.0f), std::sqrt(10.0f), std::sqrt(10.0f),
          std::sqrt(10.0f), 100.0f, 100.0f, 100.0f, 1e-3f;
      break;
    }
    P = sd.array().square().matrix().asDiagonal();
  }

  // `steps` frames on, at the speed it was going. `lost`: ByteTrack and
  // BoT-SORT stop the size growing for one not found.
  void predict(float steps, bool lost) {
    Vec8 sd;
    const float w = std::max(std::abs(form == Form::Xyah ? x[2] * x[3] : x[2]),
                             1.0f);
    const float h = std::max(std::abs(x[3]), 1.0f);
    int moving = 4;
    switch (form) {
    case Form::Xyah:
      if (lost)
        x[7] = 0.0f;
      sd << kPosition * h, kPosition * h, 1e-2f, kPosition * h, kVelocity * h,
          kVelocity * h, 1e-5f, kVelocity * h;
      break;
    case Form::Xywh:
      if (lost) {
        x[6] = 0.0f;
        x[7] = 0.0f;
      }
      sd << kPosition * w, kPosition * h, kPosition * w, kPosition * h,
          kVelocity * w, kVelocity * h, kVelocity * w, kVelocity * h;
      break;
    case Form::Xysr:
      // The area would go below nothing: it stops shrinking.
      if (x[6] + x[2] <= 0.0f)
        x[6] = 0.0f;
      sd << 1.0f, 1.0f, 1.0f, 1.0f, 0.1f, 0.1f, 0.01f, 0.0f;
      moving = 3;
      break;
    }
    Mat8 F = Mat8::Identity();
    for (int i = 0; i < moving; ++i)
      F(i, i + 4) = steps;
    const Mat8 Q =
        (sd.array().square() * steps).matrix().asDiagonal();
    x = F * x;
    P = F * P * F.transpose() + Q;
  }

  void correct(const Box &b) {
    const Vec4 z = measure(b);
    Vec4 sd;
    const float w = std::max(std::abs(form == Form::Xyah ? x[2] * x[3] : x[2]),
                             1.0f);
    const float h = std::max(std::abs(x[3]), 1.0f);
    switch (form) {
    case Form::Xyah:
      sd << kPosition * h, kPosition * h, 1e-1f, kPosition * h;
      break;
    case Form::Xywh:
      sd << kPosition * w, kPosition * h, kPosition * w, kPosition * h;
      break;
    case Form::Xysr:
      sd << 1.0f, 1.0f, std::sqrt(10.0f), std::sqrt(10.0f);
      break;
    }
    const Mat4 R = sd.array().square().matrix().asDiagonal();
    Mat48 H = Mat48::Zero();
    H.leftCols<4>().setIdentity();
    const Mat4 S = H * P * H.transpose() + R;
    const Mat84 K = P * H.transpose() * S.inverse();
    x += K * (z - H * x);
    P = (Mat8::Identity() - K * H) * P;
  }
};

struct Observation {
  int64_t step = 0;
  PhDetection box;
};

struct Track {
  int id = 0; // 0 until it counts
  bool confirmed = false;
  bool dropped = false;
  BoxFilter filter;
  PhDetection observed;
  // This step's prediction, in frames.
  float steps = 1.0f;
  float missing = 0.0f; // seconds since last given a detection
  int missed = 0;       // steps since
  int hits = 0;
  int streak = 0;
  float age = 0.0f;
  bool seen = false;
  int detection = -1;
  std::vector<std::pair<int, float>> votes;
  std::vector<float> feature; // unit length; empty without

  // OC-SORT: the last observations (back to momentumSteps ago), the direction
  // it was going, and the filter as it was when it was lost with the steps
  // it has been predicted since.
  std::deque<Observation> history;
  PhVector2f direction = PhVector2f(0.0f, 0.0f);
  std::optional<BoxFilter> frozen;
  std::vector<float> gap;

  std::pair<int, float> label() const {
    std::pair<int, float> best{0, 0.0f};
    float total = 0.0f;
    for (const auto &[label, weight] : votes) {
      total += weight;
      if (weight > best.second)
        best = {label, weight};
    }
    return {best.first, total > 0.0f ? best.second / total : 0.0f};
  }
};

std::vector<float> unit(std::span<const float> v) {
  double sum = 0.0;
  for (const float f : v)
    sum += static_cast<double>(f) * f;
  std::vector<float> out(v.begin(), v.end());
  if (sum > 0.0) {
    const float k = static_cast<float>(1.0 / std::sqrt(sum));
    for (float &f : out)
      f *= k;
  }
  return out;
}

// The cheapest assignment of rows to columns, any shape: pairs (row, column).
std::vector<std::pair<int, int>>
cheapest(const std::vector<std::vector<float>> &cost) {
  std::vector<std::pair<int, int>> pairs;
  const size_t rows = cost.size();
  const size_t columns = rows ? cost[0].size() : 0;
  if (!rows || !columns)
    return pairs;
  if (rows <= columns) {
    const std::vector<int> to = phCheapestAssignment(cost);
    for (size_t r = 0; r < rows; ++r)
      if (to[r] >= 0)
        pairs.emplace_back(static_cast<int>(r), to[r]);
  } else {
    std::vector<std::vector<float>> turned(columns, std::vector<float>(rows));
    for (size_t r = 0; r < rows; ++r)
      for (size_t c = 0; c < columns; ++c)
        turned[c][r] = cost[r][c];
    const std::vector<int> to = phCheapestAssignment(turned);
    for (size_t c = 0; c < columns; ++c)
      if (to[c] >= 0)
        pairs.emplace_back(to[c], static_cast<int>(c));
  }
  return pairs;
}

// As lap.lapjv with a cost limit: what costs more than `limit` is not a
// match.
std::vector<std::pair<int, int>>
matchUnder(std::vector<std::vector<float>> cost, float limit) {
  for (auto &row : cost)
    for (float &c : row)
      if (c > limit)
        c = kOut;
  std::vector<std::pair<int, int>> pairs = cheapest(cost);
  std::erase_if(pairs, [&](const auto &p) {
    return cost[static_cast<size_t>(p.first)][static_cast<size_t>(p.second)] >
           limit;
  });
  return pairs;
}

// What is left of `all` once `taken` (indices into it) are out.
std::vector<int> leftOf(const std::vector<int> &all,
                        const std::vector<char> &taken) {
  std::vector<int> left;
  for (size_t i = 0; i < all.size(); ++i)
    if (!taken[i])
      left.push_back(all[i]);
  return left;
}

} // namespace

struct PhDetectionTracker::Impl {
  PhDetectionTrackerOptions options;
  std::vector<Track> tracks;
  std::vector<PhTrackedDetection> published;
  int64_t step = 0;
  int nextId = 1;
  float seconds = 0.0f; // this step's

  // This update's.
  std::span<const PhDetection> detections;
  std::span<const std::vector<float>> features;

  Form form() const {
    switch (options.method) {
    case PhDetectionTrackerMethod::ByteTrack:
      return Form::Xyah;
    case PhDetectionTrackerMethod::OcSort:
      return Form::Xysr;
    case PhDetectionTrackerMethod::BotSort:
      return Form::Xywh;
    }
    return Form::Xyah;
  }
  bool ocSort() const {
    return options.method == PhDetectionTrackerMethod::OcSort;
  }

  const std::vector<float> *featureOf(int d) const {
    if (features.empty() || static_cast<size_t>(d) >= features.size() ||
        features[static_cast<size_t>(d)].empty())
      return nullptr;
    return &features[static_cast<size_t>(d)];
  }

  void confirm(Track &track) {
    track.confirmed = true;
    track.id = nextId++;
  }

  // OC-SORT's previous observation: from momentumSteps steps back, or the
  // nearest after that, or the last.
  const PhDetection &previous(const Track &track) const {
    for (int back = std::max(options.momentumSteps, 1); back >= 1; --back)
      for (const Observation &o : track.history)
        if (o.step == step - back)
          return o.box;
    return track.history.empty() ? track.observed : track.history.back().box;
  }

  void give(Track &track, int d) {
    const PhDetection &found = detections[static_cast<size_t>(d)];
    const Box to = boxOf(found);
    if (ocSort() && track.missed > 0 && track.frozen) {
      // Re-update: the filter from where it was lost, run over a straight
      // path to where it is found.
      track.gap.push_back(track.steps);
      const Box from = boxOf(track.observed);
      float total = 0.0f;
      for (const float g : track.gap)
        total += g;
      track.filter = *track.frozen;
      float sofar = 0.0f;
      for (size_t k = 0; k < track.gap.size(); ++k) {
        sofar += track.gap[k];
        track.filter.correct(
            k + 1 == track.gap.size() ? to : lerp(from, to, sofar / total));
        if (k + 1 < track.gap.size())
          track.filter.predict(track.gap[k + 1], false);
      }
    } else {
      track.filter.correct(to);
    }
    track.frozen.reset();
    track.gap.clear();

    if (ocSort()) {
      const Box before = boxOf(previous(track));
      const float dx = to.cx - before.cx, dy = to.cy - before.cy;
      const float norm = std::hypot(dx, dy);
      if (norm > 1e-6f)
        track.direction = PhVector2f(dx / norm, dy / norm);
      track.history.push_back({step, found});
      while (track.history.size() > 1 &&
             track.history.front().step < step - options.momentumSteps)
        track.history.pop_front();
    }

    track.observed = found;
    ++track.hits;
    ++track.streak;
    track.missing = 0.0f;
    track.missed = 0;
    track.seen = true;
    track.detection = d;
    vote(track, found);
    learn(track, d);
    if (!track.confirmed && track.streak >= options.confirmHits)
      confirm(track);
  }

  static void vote(Track &track, const PhDetection &found) {
    const float weight = std::max(found.score, 1e-3f);
    for (auto &[label, sum] : track.votes)
      if (label == found.label) {
        sum += weight;
        return;
      }
    track.votes.emplace_back(found.label, weight);
  }

  void learn(Track &track, int d) {
    const std::vector<float> *f = featureOf(d);
    if (!f)
      return;
    std::vector<float> now = unit(*f);
    if (track.feature.size() != now.size()) {
      track.feature = std::move(now);
      return;
    }
    const float keep = std::clamp(options.featureMomentum, 0.0f, 1.0f);
    for (size_t i = 0; i < now.size(); ++i)
      track.feature[i] = keep * track.feature[i] + (1.0f - keep) * now[i];
    track.feature = unit(track.feature);
  }

  void miss(Track &track) {
    if (ocSort()) {
      if (track.missed == 0) {
        track.frozen = track.filter;
        track.gap.assign(1, track.steps);
      } else {
        track.gap.push_back(track.steps);
      }
    }
    track.streak = 0;
    ++track.missed;
    track.missing += seconds;
    if (!track.confirmed)
      track.dropped = true;
  }

  void birth(int d) {
    const PhDetection &found = detections[static_cast<size_t>(d)];
    Track track;
    track.filter.form = form();
    track.filter.start(boxOf(found));
    track.observed = found;
    track.hits = 1;
    track.streak = 1;
    track.seen = true;
    track.detection = d;
    if (ocSort())
      track.history.push_back({step, found});
    vote(track, found);
    learn(track, d);
    if (step == 1 || options.confirmHits <= 1)
      confirm(track);
    tracks.push_back(std::move(track));
  }

  // ByteTrack's and BoT-SORT's distance of a track to a detection: one less
  // the overlap, the detection's score fused in, and for BoT-SORT with
  // features the nearer of that and how unlike they look.
  float distance(const Track &track, int d, bool fuse, bool appearance) const {
    const PhDetection &found = detections[static_cast<size_t>(d)];
    const float iou = overlap(track.filter.box(), boxOf(found));
    float cost = 1.0f - iou;
    if (fuse)
      cost = 1.0f - iou * found.score;
    if (appearance &&
        options.method == PhDetectionTrackerMethod::BotSort &&
        !track.feature.empty()) {
      if (const std::vector<float> *f = featureOf(d);
          f && f->size() == track.feature.size()) {
        const std::vector<float> now = unit(*f);
        float dot = 0.0f;
        for (size_t i = 0; i < now.size(); ++i)
          dot += now[i] * track.feature[i];
        float looks = std::max(0.0f, 1.0f - dot) * 0.5f;
        if (looks > options.appearanceDistance ||
            iou < options.proximityOverlap)
          looks = 1.0f;
        cost = std::min(cost, looks);
      }
    }
    return cost;
  }

  std::vector<std::vector<float>> distances(const std::vector<int> &trackIdx,
                                            const std::vector<int> &detIdx,
                                            bool fuse, bool appearance) const {
    std::vector<std::vector<float>> cost(
        trackIdx.size(), std::vector<float>(detIdx.size(), 1.0f));
    for (size_t r = 0; r < trackIdx.size(); ++r)
      for (size_t c = 0; c < detIdx.size(); ++c)
        cost[r][c] = distance(tracks[static_cast<size_t>(trackIdx[r])],
                              detIdx[c], fuse, appearance);
    return cost;
  }

  // Matches `trackIdx` to `detIdx` under `limit`; what is left of each comes
  // back in them.
  void byteRound(std::vector<int> &trackIdx, std::vector<int> &detIdx,
                 bool fuse, bool appearance, float limit) {
    if (trackIdx.empty() || detIdx.empty())
      return;
    const auto pairs =
        matchUnder(distances(trackIdx, detIdx, fuse, appearance), limit);
    std::vector<char> trackTaken(trackIdx.size(), 0),
        detTaken(detIdx.size(), 0);
    for (const auto &[r, c] : pairs) {
      give(tracks[static_cast<size_t>(trackIdx[static_cast<size_t>(r)])],
           detIdx[static_cast<size_t>(c)]);
      trackTaken[static_cast<size_t>(r)] = 1;
      detTaken[static_cast<size_t>(c)] = 1;
    }
    trackIdx = leftOf(trackIdx, trackTaken);
    detIdx = leftOf(detIdx, detTaken);
  }

  void byteStep(std::vector<int> high, std::vector<int> low) {
    std::vector<int> pool, unconfirmed;
    for (size_t t = 0; t < tracks.size(); ++t)
      (tracks[t].confirmed ? pool : unconfirmed).push_back(static_cast<int>(t));

    // The sure ones, to everything followed or lost.
    byteRound(pool, high, options.fuseScore, true,
              1.0f - options.matchOverlap);
    // The unsure ones, to what was being followed until now.
    std::vector<int> following, lost;
    for (const int t : pool)
      (tracks[static_cast<size_t>(t)].missed == 0 ? following : lost)
          .push_back(t);
    if (options.useLowScores)
      byteRound(following, low, false, false, 1.0f - options.lowMatchOverlap);
    for (const int t : following)
      miss(tracks[static_cast<size_t>(t)]);
    for (const int t : lost)
      miss(tracks[static_cast<size_t>(t)]);
    // What only started last time, to the sure ones left.
    byteRound(unconfirmed, high, options.fuseScore, true,
              1.0f - options.unconfirmedOverlap);
    for (const int t : unconfirmed)
      miss(tracks[static_cast<size_t>(t)]);
    for (const int d : high)
      if (detections[static_cast<size_t>(d)].score >= options.newTrackScore)
        birth(d);

    // One thing followed twice, found and lost: the shorter lived goes.
    for (Track &a : tracks) {
      if (!a.confirmed || a.missed != 0 || a.dropped)
        continue;
      for (Track &b : tracks) {
        if (!b.confirmed || b.missed == 0 || b.dropped)
          continue;
        if (overlap(a.filter.box(), b.filter.box()) > kDuplicateOverlap) {
          if (a.age > b.age)
            b.dropped = true;
          else
            a.dropped = true;
        }
      }
    }
  }

  void ocStep(std::vector<int> high, std::vector<int> low) {
    std::vector<int> all;
    for (size_t t = 0; t < tracks.size(); ++t)
      all.push_back(static_cast<int>(t));

    // The sure ones: overlap with where each is expected, and how well the
    // way there agrees with the way it was going.
    if (!all.empty() && !high.empty()) {
      std::vector<std::vector<float>> iou(all.size(),
                                          std::vector<float>(high.size()));
      std::vector<std::vector<float>> cost = iou;
      const float threshold = options.matchOverlap;
      for (size_t r = 0; r < all.size(); ++r) {
        const Track &track = tracks[static_cast<size_t>(all[r])];
        const Box expected = track.filter.box();
        const Box before = boxOf(previous(track));
        for (size_t c = 0; c < high.size(); ++c) {
          const PhDetection &found = detections[static_cast<size_t>(high[c])];
          const Box at = boxOf(found);
          iou[r][c] = overlap(expected, at);
          const float dx = at.cx - before.cx, dy = at.cy - before.cy;
          const float norm = std::hypot(dx, dy) + 1e-6f;
          const float cosine =
              std::clamp((track.direction.x() * dx + track.direction.y() * dy) /
                             norm,
                         -1.0f, 1.0f);
          const float agree =
              (std::numbers::pi_v<float> / 2.0f - std::acos(cosine)) /
              std::numbers::pi_v<float>;
          cost[r][c] = -(iou[r][c] + options.inertia * agree * found.score);
        }
      }
      // Each over the threshold only once either way: those are the matches.
      std::vector<int> rowsOver(all.size(), 0), columnsOver(high.size(), 0);
      for (size_t r = 0; r < all.size(); ++r)
        for (size_t c = 0; c < high.size(); ++c)
          if (iou[r][c] > threshold) {
            ++rowsOver[r];
            ++columnsOver[c];
          }
      const bool plain =
          std::ranges::max(rowsOver) <= 1 && std::ranges::max(columnsOver) <= 1;
      std::vector<std::pair<int, int>> pairs;
      if (plain) {
        for (size_t r = 0; r < all.size(); ++r)
          for (size_t c = 0; c < high.size(); ++c)
            if (iou[r][c] > threshold)
              pairs.emplace_back(static_cast<int>(r), static_cast<int>(c));
      } else {
        pairs = cheapest(cost);
      }
      std::vector<char> trackTaken(all.size(), 0), detTaken(high.size(), 0);
      for (const auto &[r, c] : pairs) {
        if (iou[static_cast<size_t>(r)][static_cast<size_t>(c)] < threshold)
          continue;
        give(tracks[static_cast<size_t>(all[static_cast<size_t>(r)])],
             high[static_cast<size_t>(c)]);
        trackTaken[static_cast<size_t>(r)] = 1;
        detTaken[static_cast<size_t>(c)] = 1;
      }
      all = leftOf(all, trackTaken);
      high = leftOf(high, detTaken);
    }

    // By overlap alone: the unsure ones with where the rest are expected,
    // then the sure ones left with where they were last seen.
    const auto byOverlap = [&](std::vector<int> &trackIdx,
                               std::vector<int> &detIdx, bool lastSeen,
                               float threshold) {
      if (trackIdx.empty() || detIdx.empty())
        return;
      std::vector<std::vector<float>> cost(trackIdx.size(),
                                           std::vector<float>(detIdx.size()));
      float most = 0.0f;
      for (size_t r = 0; r < trackIdx.size(); ++r) {
        const Track &track = tracks[static_cast<size_t>(trackIdx[r])];
        const Box from =
            lastSeen ? boxOf(track.observed) : track.filter.box();
        for (size_t c = 0; c < detIdx.size(); ++c) {
          const float iou = overlap(
              from, boxOf(detections[static_cast<size_t>(detIdx[c])]));
          cost[r][c] = -iou;
          most = std::max(most, iou);
        }
      }
      if (most <= threshold)
        return;
      std::vector<char> trackTaken(trackIdx.size(), 0),
          detTaken(detIdx.size(), 0);
      for (const auto &[r, c] : cheapest(cost)) {
        if (-cost[static_cast<size_t>(r)][static_cast<size_t>(c)] < threshold)
          continue;
        give(tracks[static_cast<size_t>(trackIdx[static_cast<size_t>(r)])],
             detIdx[static_cast<size_t>(c)]);
        trackTaken[static_cast<size_t>(r)] = 1;
        detTaken[static_cast<size_t>(c)] = 1;
      }
      trackIdx = leftOf(trackIdx, trackTaken);
      detIdx = leftOf(detIdx, detTaken);
    };
    if (options.useLowScores)
      byOverlap(all, low, false, options.lowMatchOverlap);
    byOverlap(all, high, true, options.matchOverlap);

    for (const int t : all)
      miss(tracks[static_cast<size_t>(t)]);
    for (const int d : high)
      if (detections[static_cast<size_t>(d)].score >= options.newTrackScore)
        birth(d);
  }

  void publish() {
    published.clear();
    for (const Track &track : tracks) {
      if (!track.confirmed)
        continue;
      PhTrackedDetection out;
      out.id = track.id;
      if (ocSort() && track.seen) {
        out.x = track.observed.x;
        out.y = track.observed.y;
        out.width = track.observed.width;
        out.height = track.observed.height;
      } else {
        const Box b = track.filter.box();
        out.x = b.cx - 0.5f * b.w;
        out.y = b.cy - 0.5f * b.h;
        out.width = b.w;
        out.height = b.h;
      }
      out.score = track.observed.score;
      const auto [label, share] = track.label();
      out.label = label;
      out.labelShare = share;
      out.velocity = PhVector2f(track.filter.x[4] * options.frameRate,
                                track.filter.x[5] * options.frameRate);
      out.seen = track.seen;
      out.foundAs = track.seen ? track.observed.label : -1;
      out.detection = track.detection;
      out.hits = track.hits;
      out.age = track.age;
      published.push_back(out);
    }
    std::ranges::sort(published, {}, &PhTrackedDetection::id);
  }
};

PhDetectionTracker::PhDetectionTracker(const PhDetectionTrackerOptions &options)
    : _impl(std::make_unique<Impl>()) {
  _impl->options = options;
}

PhDetectionTracker::~PhDetectionTracker() = default;

const PhDetectionTrackerOptions &PhDetectionTracker::options() const {
  return _impl->options;
}

void PhDetectionTracker::setOptions(const PhDetectionTrackerOptions &options) {
  const bool other = options.method != _impl->options.method;
  _impl->options = options;
  if (other)
    reset();
}

const std::vector<PhTrackedDetection> &
PhDetectionTracker::update(std::span<const PhDetection> detections, float dt,
                           std::span<const std::vector<float>> features) {
  Impl &impl = *_impl;
  const PhDetectionTrackerOptions &o = impl.options;
  const float rate = std::max(o.frameRate, 1e-3f);
  impl.seconds = dt > 0.0f ? dt : 1.0f / rate;
  const float steps = std::clamp(impl.seconds * rate, 1e-3f, 10.0f * rate);
  ++impl.step;
  impl.detections = detections;
  impl.features = features;

  for (Track &track : impl.tracks) {
    track.steps = steps;
    track.filter.predict(steps, track.missed > 0);
    track.age += impl.seconds;
    track.seen = false;
    track.detection = -1;
  }

  std::vector<int> high, low;
  for (size_t d = 0; d < detections.size(); ++d) {
    const PhDetection &found = detections[d];
    if (found.width <= 0.0f || found.height <= 0.0f)
      continue;
    if (found.score >= o.highScore)
      high.push_back(static_cast<int>(d));
    else if (found.score >= o.lowScore)
      low.push_back(static_cast<int>(d));
  }
  if (impl.ocSort())
    impl.ocStep(std::move(high), std::move(low));
  else
    impl.byteStep(std::move(high), std::move(low));

  std::erase_if(impl.tracks, [&](const Track &track) {
    return track.dropped || track.missing > o.lostTime;
  });
  impl.publish();
  impl.detections = {};
  impl.features = {};
  return impl.published;
}

const std::vector<PhTrackedDetection> &PhDetectionTracker::tracks() const {
  return _impl->published;
}

void PhDetectionTracker::reset() {
  _impl->tracks.clear();
  _impl->published.clear();
  _impl->step = 0;
  _impl->nextId = 1;
}
