#include "calibration/PhProjectorColor.hpp"

#include <algorithm>
#include <cmath>
#include <map>

#include <Eigen/Dense>

namespace {

using Rgb = std::array<double, 3>;

constexpr double kSame = 1e-4; // two levels sent this close are one
// A ramp's shares are kept along this curve: nearly straight for a projector,
// and exactly straight for one that is already a display, so that what lies
// between its steps -- in the shadows above all -- is drawn as it is.
constexpr double kWarp = 2.2;
// Ramp levels closer than this are one: about two of a projector's 8-bit
// steps.
constexpr double kOneLevel = 0.008;

void fail(std::string *error, const std::string &why) {
  if (error)
    *error = why;
}

double channelOf(const PhColor &color, int channel) {
  return channel == 0 ? color.r : channel == 1 ? color.g : color.b;
}

Rgb linear(const PhColor &seen, float gamma) {
  return {std::pow(std::clamp<double>(seen.r, 0.0, 1.0), gamma),
          std::pow(std::clamp<double>(seen.g, 0.0, 1.0), gamma),
          std::pow(std::clamp<double>(seen.b, 0.0, 1.0), gamma)};
}

Rgb minus(const Rgb &a, const Rgb &b) {
  return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

double dot(const Rgb &a, const Rgb &b) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

double length(const Rgb &a) { return std::sqrt(dot(a, a)); }

bool near(double a, double b) { return std::abs(a - b) < kSame; }

bool sameColor(const PhColor &a, const PhColor &b) {
  return near(a.r, b.r) && near(a.g, b.g) && near(a.b, b.b);
}

// Each channel's full light as a column: what light the three shares make, if
// the channels only added.
Eigen::Matrix3d primariesOf(const PhProjectorColorModel &model) {
  Eigen::Matrix3d columns;
  for (int c = 0; c < 3; ++c)
    for (int r = 0; r < 3; ++r)
      columns(r, c) = model.primary(c)[r];
  return columns;
}

// Fritsch-Carlson: a cubic between points that never overshoots them, so a
// rising ramp stays rising between its steps.
std::vector<double> monotoneSlopes(const std::vector<double> &x,
                                   const std::vector<double> &y) {
  const size_t n = x.size();
  std::vector<double> slopes(n, 0.0);
  if (n < 2)
    return slopes;
  std::vector<double> secant(n - 1);
  for (size_t i = 0; i + 1 < n; ++i)
    secant[i] = (y[i + 1] - y[i]) / (x[i + 1] - x[i]);
  slopes[0] = secant[0];
  slopes[n - 1] = secant[n - 2];
  for (size_t i = 1; i + 1 < n; ++i)
    slopes[i] = secant[i - 1] * secant[i] <= 0.0
                    ? 0.0
                    : 0.5 * (secant[i - 1] + secant[i]);
  for (size_t i = 0; i + 1 < n; ++i) {
    if (secant[i] == 0.0) {
      slopes[i] = slopes[i + 1] = 0.0;
      continue;
    }
    const double a = slopes[i] / secant[i];
    const double b = slopes[i + 1] / secant[i];
    const double sum = a * a + b * b;
    if (sum > 9.0) {
      const double t = 3.0 / std::sqrt(sum);
      slopes[i] = t * a * secant[i];
      slopes[i + 1] = t * b * secant[i];
    }
  }
  return slopes;
}

// Pool adjacent violators: the nearest rising sequence, for a ramp the grain
// made dip.
void makeRising(std::vector<double> &y) {
  struct Block {
    double sum;
    size_t count;
  };
  std::vector<Block> blocks;
  for (double value : y) {
    blocks.push_back({value, 1});
    while (blocks.size() > 1 &&
           blocks[blocks.size() - 2].sum / blocks[blocks.size() - 2].count >
               blocks.back().sum / blocks.back().count) {
      const Block last = blocks.back();
      blocks.pop_back();
      blocks.back().sum += last.sum;
      blocks.back().count += last.count;
    }
  }
  size_t at = 0;
  for (const Block &block : blocks)
    for (size_t i = 0; i < block.count; ++i)
      y[at++] = block.sum / static_cast<double>(block.count);
}

// Where `value` falls between the nodes of a rising axis: the cell and how far
// into it.
std::pair<size_t, double> cellOf(const std::vector<double> &axis,
                                 double value) {
  const size_t last = axis.size() - 1;
  size_t cell = 0;
  while (cell + 1 < last && value > axis[cell + 1])
    ++cell;
  const double width = axis[cell + 1] - axis[cell];
  const double along =
      width > 1e-12 ? std::clamp((value - axis[cell]) / width, 0.0, 1.0) : 0.0;
  return {cell, along};
}

} // namespace

std::vector<PhColor> phProjectorColorRamps(int rampLevels) {
  rampLevels = std::clamp(rampLevels, 2, 64);
  std::vector<PhColor> plan = {PhColor(0.0f, 0.0f, 0.0f),
                               PhColor(1.0f, 1.0f, 1.0f)};
  for (int c = 0; c < 3; ++c)
    for (int k = 1; k < rampLevels; ++k) {
      const float level =
          static_cast<float>(k) / static_cast<float>(rampLevels - 1);
      plan.emplace_back(c == 0 ? level : 0.0f, c == 1 ? level : 0.0f,
                        c == 2 ? level : 0.0f);
    }
  return plan;
}

std::vector<PhColor> phProjectorColorLattice(const PhProjectorColorModel &ramps,
                                             int gridLevels) {
  gridLevels = std::clamp(gridLevels, 2, 9);
  std::array<std::vector<float>, 3> levels;
  for (int c = 0; c < 3; ++c)
    for (int k = 0; k < gridLevels; ++k) {
      // Even after a 2.2 curve in each channel's own light: the steps fall
      // evenly as the eye sees them rather than crowding into the highlights.
      const double share = std::pow(
          static_cast<double>(k) / static_cast<double>(gridLevels - 1), 2.2);
      levels[c].push_back(
          k == 0 ? 0.0f
          : k == gridLevels - 1
              ? 1.0f
              : static_cast<float>(ramps.isValid()
                                       ? ramps.responseInverse(c, share)
                                       : std::pow(share, 1.0 / 2.2)));
    }
  std::vector<PhColor> lattice;
  for (float b : levels[2])
    for (float g : levels[1])
      for (float r : levels[0]) {
        const int on = (r > 0.0f) + (g > 0.0f) + (b > 0.0f);
        const bool full = (r == 0.0f || r == 1.0f) &&
                          (g == 0.0f || g == 1.0f) && (b == 0.0f || b == 1.0f);
        // Black, white and each channel full are the ramps' already.
        if (full && (on <= 1 || on == 3))
          continue;
        lattice.emplace_back(r, g, b);
      }
  return lattice;
}

PhProjectorColorModel
PhProjectorColorModel::fit(const std::vector<PhColorPatch> &patches,
                           float cameraGamma, std::string *error) {
  PhProjectorColorModel model;
  const float gamma = std::clamp(cameraGamma, 0.2f, 5.0f);
  const auto find = [&](const PhColor &shown) -> const PhColorPatch * {
    for (const PhColorPatch &patch : patches)
      if (sameColor(patch.shown, shown))
        return &patch;
    return nullptr;
  };
  const PhColorPatch *dark = find(PhColor(0.0f, 0.0f, 0.0f));
  const PhColorPatch *light = find(PhColor(1.0f, 1.0f, 1.0f));
  if (!dark || !light) {
    fail(error, "black and white were not measured");
    return {};
  }
  model._black = linear(dark->seen, gamma);

  static const char *const kNames[3] = {"red", "green", "blue"};
  for (int c = 0; c < 3; ++c) {
    const PhColorPatch *full = find(PhColor(
        c == 0 ? 1.0f : 0.0f, c == 1 ? 1.0f : 0.0f, c == 2 ? 1.0f : 0.0f));
    if (!full) {
      fail(error, std::string(kNames[c]) + " was not measured on its own");
      return {};
    }
    model._primary[c] = minus(linear(full->seen, gamma), model._black);
    const double reach = dot(model._primary[c], model._primary[c]);
    if (reach < 1e-8) {
      fail(error, std::string("the camera sees no ") + kNames[c] +
                      ": is the projector showing it, and the camera "
                      "looking where it lands?");
      return {};
    }

    // The ramp: this channel alone, the others at nothing.
    std::map<double, std::pair<double, int>> ramp;
    ramp[0.0] = {0.0, 1};
    ramp[1.0] = {1.0, 1};
    for (const PhColorPatch &patch : patches) {
      bool alone = true;
      for (int o = 0; o < 3; ++o)
        if (o != c && !near(channelOf(patch.shown, o), 0.0))
          alone = false;
      const double level = channelOf(patch.shown, c);
      if (!alone || near(level, 0.0) || near(level, 1.0))
        continue;
      const Rgb light = minus(linear(patch.seen, gamma), model._black);
      auto &entry = ramp[level];
      entry.first += dot(light, model._primary[c]) / reach;
      ++entry.second;
    }
    // Levels a hair apart are one level measured twice: kept as two, the
    // camera's grain between them would be a slope, and the curve would swing
    // either side of it.
    std::vector<std::pair<double, double>> merged; // level, share
    std::vector<int> counts;
    for (const auto &[level, sum] : ramp) {
      if (!merged.empty() && level - merged.back().first < kOneLevel &&
          level < 1.0 && merged.back().first > 0.0) {
        const int n = counts.back();
        merged.back().first =
            (merged.back().first * n + level * sum.second) / (n + sum.second);
        merged.back().second += sum.first;
        counts.back() += sum.second;
        continue;
      }
      merged.emplace_back(level, sum.first);
      counts.push_back(sum.second);
    }
    for (size_t i = 0; i < merged.size(); ++i) {
      model._levels[c].push_back(merged[i].first);
      model._shares[c].push_back(
          std::pow(std::max(merged[i].second / counts[i], 0.0), 1.0 / kWarp));
    }
    makeRising(model._shares[c]);
    model._slopes[c] = monotoneSlopes(model._levels[c], model._shares[c]);
  }

  // The lattice: on each axis, the levels of that channel among the colours
  // that mixed channels, and every colour made of them.
  std::array<std::vector<double>, 3> axes;
  for (int c = 0; c < 3; ++c) {
    axes[c] = {0.0, 1.0};
    for (const PhColorPatch &patch : patches) {
      const int on = (patch.shown.r > kSame) + (patch.shown.g > kSame) +
                     (patch.shown.b > kSame);
      if (on >= 2)
        axes[c].push_back(channelOf(patch.shown, c));
    }
    std::ranges::sort(axes[c]);
    axes[c].erase(std::unique(axes[c].begin(), axes[c].end(), near),
                  axes[c].end());
  }
  std::vector<Rgb> grid;
  bool whole = true;
  for (double b : axes[2])
    for (double g : axes[1])
      for (double r : axes[0]) {
        if (!whole)
          continue;
        const PhColorPatch *node =
            find(PhColor(static_cast<float>(r), static_cast<float>(g),
                         static_cast<float>(b)));
        if (!node)
          whole = false;
        else
          grid.push_back(minus(linear(node->seen, gamma), model._black));
      }
  // Without a whole lattice the channels are taken to add, which a projector
  // with a white segment does not: it is worth saying, not refusing.
  const bool square =
      axes[0].size() == axes[1].size() && axes[1].size() == axes[2].size();
  if (whole && square) {
    model._grid = std::move(grid);
    for (int c = 0; c < 3; ++c) {
      model._gridLevels[c] = axes[c];
      for (double level : axes[c])
        model._gridAxes[c].push_back(model.response(c, level));
    }
  }
  model._valid = true;
  return model;
}

double PhProjectorColorModel::response(int channel, double level) const {
  const auto &x = _levels[channel];
  const auto &y = _shares[channel];
  if (x.size() < 2)
    return level;
  level = std::clamp(level, 0.0, 1.0);
  size_t i = 0;
  while (i + 2 < x.size() && level > x[i + 1])
    ++i;
  const double h = x[i + 1] - x[i];
  const double t = (level - x[i]) / h;
  const double t2 = t * t;
  const double t3 = t2 * t;
  const double warped = (2 * t3 - 3 * t2 + 1) * y[i] +
                        (t3 - 2 * t2 + t) * h * _slopes[channel][i] +
                        (-2 * t3 + 3 * t2) * y[i + 1] +
                        (t3 - t2) * h * _slopes[channel][i + 1];
  return std::pow(std::max(warped, 0.0), kWarp);
}

double PhProjectorColorModel::responseInverse(int channel, double share) const {
  if (share <= response(channel, 0.0))
    return 0.0;
  if (share >= response(channel, 1.0))
    return 1.0;
  double low = 0.0;
  double high = 1.0;
  for (int i = 0; i < 40; ++i) {
    const double middle = 0.5 * (low + high);
    (response(channel, middle) < share ? low : high) = middle;
  }
  return 0.5 * (low + high);
}

std::array<double, 3>
PhProjectorColorModel::forward(const std::array<double, 3> &shown) const {
  Rgb out = _black;
  if (_grid.empty()) {
    for (int c = 0; c < 3; ++c) {
      const double share = response(c, shown[c]);
      for (int r = 0; r < 3; ++r)
        out[r] += share * _primary[c][r];
    }
    return out;
  }
  // In light rather than in what was sent: each axis's nodes are where its
  // own curve put them. And tetrahedral, as colour management interpolates:
  // a cell is cut along its diagonal into six, by which channel is most on,
  // so what is linear in each -- channels that add, and a white segment, which
  // adds as much as the least of them -- comes out exact.
  const size_t n = _gridLevels[0].size();
  std::array<size_t, 3> cell{};
  std::array<double, 3> along{};
  for (int c = 0; c < 3; ++c)
    std::tie(cell[c], along[c]) = cellOf(_gridAxes[c], response(c, shown[c]));
  std::array<int, 3> order = {0, 1, 2};
  std::ranges::sort(order, [&](int a, int b) { return along[a] > along[b]; });
  const auto node = [&](const std::array<size_t, 3> &at) -> const Rgb & {
    return _grid[(at[2] * n + at[1]) * n + at[0]];
  };
  std::array<size_t, 3> at = cell;
  double before = 1.0;
  for (int step = 0; step <= 3; ++step) {
    const double next = step < 3 ? along[order[step]] : 0.0;
    const double weight = before - next;
    if (weight != 0.0) {
      const Rgb &value = node(at);
      for (int r = 0; r < 3; ++r)
        out[r] += weight * value[r];
    }
    if (step < 3)
      ++at[order[step]];
    before = next;
  }
  return out;
}

std::array<double, 3>
PhProjectorColorModel::inverse(const std::array<double, 3> &seen) const {
  // Start where the channels would put it if they only added, then let the
  // whole model have its say: a damped Gauss-Newton inside the cube.
  const Eigen::Matrix3d columns = primariesOf(*this);
  const Rgb wanted = minus(seen, _black);
  const Eigen::Vector3d shares = columns.colPivHouseholderQr().solve(
      Eigen::Vector3d(wanted[0], wanted[1], wanted[2]));
  Rgb sent;
  for (int c = 0; c < 3; ++c)
    sent[c] = responseInverse(c, std::clamp(shares[c], 0.0, 1.0));

  const auto residual = [&](const Rgb &at) {
    const Rgb made = forward(at);
    return Eigen::Vector3d(made[0] - seen[0], made[1] - seen[1],
                           made[2] - seen[2]);
  };
  Eigen::Vector3d off = residual(sent);
  double damping = 1e-3;
  for (int iteration = 0; iteration < 12 && off.squaredNorm() > 1e-14;
       ++iteration) {
    Eigen::Matrix3d jacobian;
    for (int c = 0; c < 3; ++c) {
      Rgb low = sent;
      Rgb high = sent;
      low[c] = std::max(0.0, sent[c] - 1e-4);
      high[c] = std::min(1.0, sent[c] + 1e-4);
      jacobian.col(c) =
          (residual(high) - residual(low)) / std::max(high[c] - low[c], 1e-9);
    }
    const Eigen::Matrix3d normal = jacobian.transpose() * jacobian;
    const Eigen::Vector3d gradient = jacobian.transpose() * off;
    bool better = false;
    for (int attempt = 0; attempt < 6 && !better; ++attempt) {
      Eigen::Matrix3d damped = normal;
      for (int c = 0; c < 3; ++c)
        damped(c, c) += damping * (normal(c, c) + 1e-9);
      const Eigen::Vector3d step = damped.ldlt().solve(-gradient);
      Rgb next;
      for (int c = 0; c < 3; ++c)
        next[c] = std::clamp(sent[c] + step[c], 0.0, 1.0);
      const Eigen::Vector3d nextOff = residual(next);
      if (nextOff.squaredNorm() < off.squaredNorm()) {
        sent = next;
        off = nextOff;
        damping = std::max(damping * 0.3, 1e-7);
        better = true;
      } else {
        damping *= 10.0;
      }
    }
    if (!better)
      break;
  }
  return sent;
}

std::array<double, 3> PhProjectorColorModel::white() const {
  return minus(forward({1.0, 1.0, 1.0}), _black);
}

float PhProjectorColorModel::channelGamma(int channel) const {
  double above = 0.0;
  double below = 0.0;
  const auto &x = _levels[channel];
  const auto &y = _shares[channel];
  for (size_t i = 0; i < x.size(); ++i)
    if (x[i] > 0.05 && x[i] < 0.999 && y[i] > 1e-3) {
      above += kWarp * std::log(y[i]) * std::log(x[i]);
      below += std::log(x[i]) * std::log(x[i]);
    }
  return below > 0.0 ? static_cast<float>(above / below) : 1.0f;
}

float PhProjectorColorModel::whiteSurplus() const {
  const Rgb all = white();
  double together = 0.0;
  for (int c = 0; c < 3; ++c)
    together += _primary[c][0] + _primary[c][1] + _primary[c][2];
  return together > 0.0
             ? static_cast<float>((all[0] + all[1] + all[2]) / together - 1.0)
             : 0.0f;
}

PhProjectorColorTarget phOwnColorTarget(const PhProjectorColorModel &model,
                                        float gamma) {
  PhProjectorColorTarget target;
  target.black = model.black();
  const auto white = model.white();
  for (int r = 0; r < 3; ++r)
    target.white[r] = model.black()[r] + white[r];
  target.gamma = gamma;
  return target;
}

std::array<double, 3> phColorTargetAt(const PhProjectorColorModel &model,
                                      const PhProjectorColorTarget &target,
                                      const PhColor &color) {
  // The projector's own channels, each weighted so that the three together
  // make the target's white: its colours stay its own, only balanced.
  const Eigen::Matrix3d columns = primariesOf(model);
  const Eigen::Vector3d span(target.white[0] - target.black[0],
                             target.white[1] - target.black[1],
                             target.white[2] - target.black[2]);
  const Eigen::Vector3d weights = columns.colPivHouseholderQr().solve(span);
  const float gamma = std::max(target.gamma, 0.1f);
  Rgb out = target.black;
  for (int c = 0; c < 3; ++c) {
    const double level =
        std::pow(std::clamp<double>(channelOf(color, c), 0.0, 1.0), gamma);
    for (int r = 0; r < 3; ++r)
      out[r] += weights[c] * level * model.primary(c)[r];
  }
  return out;
}

std::vector<PhProjectorColorTarget>
phMatchColorTargets(const std::vector<const PhProjectorColorModel *> &models,
                    bool matchBlack, float gamma, std::string *error) {
  if (models.empty()) {
    fail(error, "nothing to match");
    return {};
  }
  for (const auto *model : models)
    if (!model || !model->isValid()) {
      fail(error, "one of them has not been measured");
      return {};
    }

  // One colour of white: of their whites together, each counted alike.
  Rgb direction{};
  double dimmest = 1e30;
  for (const auto *model : models) {
    const Rgb white = model->white();
    const double size = length(white);
    if (size <= 1e-9) {
      fail(error, "one of them makes no white the camera sees");
      return {};
    }
    dimmest = std::min(dimmest, size);
    for (int r = 0; r < 3; ++r)
      direction[r] += white[r] / size;
  }
  const double size = length(direction);
  for (double &value : direction)
    value /= size;

  Rgb highestBlack = models.front()->black();
  for (const auto *model : models)
    for (int r = 0; r < 3; ++r)
      highestBlack[r] = std::max(highestBlack[r], model->black()[r]);

  // The brightest of it each can make, found by asking: what it sends for that
  // light has to come back as that light.
  double brightest = 1e30;
  for (const auto *model : models) {
    const Rgb black = matchBlack ? highestBlack : model->black();
    const auto reaches = [&](double scale) {
      Rgb wanted;
      for (int r = 0; r < 3; ++r)
        wanted[r] = black[r] + scale * direction[r];
      const Rgb made = model->forward(model->inverse(wanted));
      return length(minus(made, wanted)) <= 0.005 * scale + 1e-6;
    };
    double low = 0.0;
    double high = 2.0 * length(model->white());
    for (int i = 0; i < 40; ++i) {
      const double middle = 0.5 * (low + high);
      (reaches(middle) ? low : high) = middle;
    }
    brightest = std::min(brightest, low);
  }
  if (brightest < 0.05 * dimmest) {
    fail(error, "their whites are too far apart for one to make the others'");
    return {};
  }

  std::vector<PhProjectorColorTarget> targets;
  for (const auto *model : models) {
    PhProjectorColorTarget target;
    target.black = matchBlack ? highestBlack : model->black();
    for (int r = 0; r < 3; ++r)
      target.white[r] = target.black[r] + brightest * direction[r];
    target.gamma = gamma;
    targets.push_back(target);
  }
  return targets;
}

PhColorLut phProjectorColorLut(const PhProjectorColorModel &model,
                               const PhProjectorColorTarget &target, int size) {
  size = std::clamp(size, 2, PhColorLut::MaxSize);
  PhColorLut lut = PhColorLut::identity(size);
  if (!model.isValid())
    return lut;
  const float step = 1.0f / static_cast<float>(size - 1);
  for (int b = 0; b < size; ++b)
    for (int g = 0; g < size; ++g)
      for (int r = 0; r < size; ++r) {
        const PhColor wanted(r * step, g * step, b * step);
        const auto sent = model.inverse(phColorTargetAt(model, target, wanted));
        lut.setEntry(r, g, b,
                     PhColor(static_cast<float>(sent[0]),
                             static_cast<float>(sent[1]),
                             static_cast<float>(sent[2])));
      }
  lut.setTitle("Projector colour");
  return lut;
}
