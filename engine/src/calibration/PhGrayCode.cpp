#include "calibration/PhGrayCode.hpp"

#include "core/PhImage.hpp"
#include "os/PhParallel.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>

#include <Eigen/Dense>

namespace {

// How far apart a bit and its inverse have to be, as a share of white over
// black on average, for the camera to be reading that bit. Stripes finer than
// its pixels blur to the same grey in both.
constexpr float kReadableBit = 0.25f;
constexpr double kCoherentShare = 0.85; // of neighbours, to a stripe
constexpr int kFewestCrossings = 6;
constexpr int kWidestWindow = 32;
constexpr float kWorstFit = 0.75f;       // of a stripe, or of a pixel if more
constexpr double kWorstSurfaceFit = 6.0; // projector pixels

bool isBright(int position, int bits, int bit, bool inverted) {
  return (((phGrayEncode(position) >> (bits - 1 - bit)) & 1) != 0) != inverted;
}

// Where an edge between two stripes crosses between two pixels.
struct Crossing {
  float along = -1.0f; // 0..1 from the first pixel towards the next
  float value = 0.0f;  // in projector pixels
};

// One direction of the projector, columns or rows.
class Axis {
public:
  const std::vector<std::shared_ptr<const PhImage>> &frames;
  const uint8_t *black;
  const uint8_t *white;
  int firstFrame; // of its first bit
  int bits;
  int length; // in projector pixels
  int width;
  int height;
  float minContrast;
  int window;

  int readBits = 0;
  std::vector<int> codes; // -1 unknown
  std::vector<Crossing> across;
  std::vector<Crossing> down;
  std::vector<float> values; // negative unknown
  size_t crossings = 0;

  const uint8_t *frame(int bit, bool inverted) const {
    return frames[firstFrame + 2 * bit + (inverted ? 1 : 0)]->data();
  }
  int stripe() const { return 1 << (bits - readBits); }

  // The bits that can be told apart, from the coarsest down.
  void chooseBits() {
    readBits = 0;
    for (int bit = 0; bit < bits; ++bit) {
      const uint8_t *bright = frame(bit, false);
      const uint8_t *dark = frame(bit, true);
      double difference = 0.0;
      double range = 0.0;
      const size_t count = static_cast<size_t>(width) * height;
      for (size_t i = 0; i < count; i += 7) {
        const float contrast = static_cast<float>(white[i]) - black[i];
        if (contrast < minContrast)
          continue;
        difference += std::abs(static_cast<float>(bright[i]) - dark[i]);
        range += contrast;
      }
      if (range <= 0.0 || difference / range < kReadableBit)
        break;
      readBits = bit + 1;
    }
    trimToCoherentBits();
  }

  // Stripes finer than a camera's pixels should blur away, and through a sharp
  // lens they alias instead: moire, as bright and dark as anything, that spells
  // out codes jumping about from pixel to pixel. The surface is smooth nearly
  // everywhere, so neighbours have to agree to a stripe; where they mostly do
  // not, the finest bits are not being read.
  void trimToCoherentBits() {
    if (readBits == 0)
      return;
    const size_t count = static_cast<size_t>(width) * height;
    std::vector<int> grays(count, -1);
    std::vector<const uint8_t *> bright(readBits);
    std::vector<const uint8_t *> dark(readBits);
    for (int bit = 0; bit < readBits; ++bit) {
      bright[bit] = frame(bit, false);
      dark[bit] = frame(bit, true);
    }
    phParallelRows(width, height, [&](int first, int last) {
      for (size_t i = static_cast<size_t>(first) * width;
           i < static_cast<size_t>(last) * width; ++i) {
        if (static_cast<float>(white[i]) - black[i] < minContrast)
          continue;
        int gray = 0;
        for (int bit = 0; bit < readBits; ++bit)
          gray = (gray << 1) | (bright[bit][i] > dark[bit][i] ? 1 : 0);
        grays[i] = gray;
      }
    });
    for (int keep = readBits; keep > 1; --keep) {
      const int shift = readBits - keep;
      size_t agreeing = 0;
      size_t pairs = 0;
      const auto compare = [&](int a, int b) {
        if (a < 0 || b < 0)
          return;
        ++pairs;
        agreeing +=
            std::abs(phGrayDecode(a >> shift) - phGrayDecode(b >> shift)) <= 1;
      };
      for (int y = 0; y + 1 < height; y += 2) {
        const size_t row = static_cast<size_t>(y) * width;
        for (int x = 0; x + 1 < width; x += 2) {
          compare(grays[row + x], grays[row + x + 1]);
          compare(grays[row + x], grays[row + x + width]);
        }
      }
      if (pairs == 0 ||
          static_cast<double>(agreeing) >= kCoherentShare * pairs) {
        readBits = keep;
        return;
      }
    }
    readBits = 1;
  }

  void readCodes() {
    codes.assign(static_cast<size_t>(width) * height, -1);
    std::vector<const uint8_t *> bright(readBits);
    std::vector<const uint8_t *> dark(readBits);
    for (int bit = 0; bit < readBits; ++bit) {
      bright[bit] = frame(bit, false);
      dark[bit] = frame(bit, true);
    }
    const int limit = (length + stripe() - 1) / stripe();
    phParallelRows(width, height, [&](int first, int last) {
      for (size_t i = static_cast<size_t>(first) * width;
           i < static_cast<size_t>(last) * width; ++i) {
        if (static_cast<float>(white[i]) - black[i] < minContrast)
          continue;
        int gray = 0;
        for (int bit = 0; bit < readBits; ++bit)
          gray = (gray << 1) | (bright[bit][i] > dark[bit][i] ? 1 : 0);
        const int code = phGrayDecode(gray);
        if (code < limit)
          codes[i] = code;
      }
    });
  }

  // The edge between two neighbouring pixels on two neighbouring stripes: where
  // the bit and its inverse change places, between the two pixels. Bright and
  // dark blur into each other the same way either way round, so that place is
  // the edge's, and it is known far better than to the pixel.
  Crossing crossingBetween(size_t a, size_t b) const {
    const int ca = codes[a];
    const int cb = codes[b];
    if (ca < 0 || cb < 0 || std::abs(ca - cb) != 1)
      return {};
    const int changed = phGrayEncode(ca) ^ phGrayEncode(cb);
    int bit = readBits - 1;
    for (int shifted = changed; shifted >>= 1;)
      --bit;
    const uint8_t *bright = frame(bit, false);
    const uint8_t *dark = frame(bit, true);
    const float da = static_cast<float>(bright[a]) - dark[a];
    const float db = static_cast<float>(bright[b]) - dark[b];
    if ((da > 0.0f) == (db > 0.0f) || da == db)
      return {};
    return {da / (da - db),
            static_cast<float>(std::max(ca, cb) * stripe()) - 0.5f};
  }

  void findCrossings() {
    const size_t count = static_cast<size_t>(width) * height;
    across.assign(count, {});
    down.assign(count, {});
    std::vector<size_t> found(static_cast<size_t>(height), 0);
    phParallelRows(width, height, [&](int first, int last) {
      for (int y = first; y < last; ++y) {
        const size_t row = static_cast<size_t>(y) * width;
        for (int x = 0; x < width; ++x) {
          const size_t i = row + x;
          if (x + 1 < width &&
              (across[i] = crossingBetween(i, i + 1)).along >= 0.0f)
            ++found[y];
          if (y + 1 < height &&
              (down[i] = crossingBetween(i, i + width)).along >= 0.0f)
            ++found[y];
        }
      }
    });
    crossings = 0;
    for (const size_t n : found)
      crossings += n;
  }

  // Every pixel's place, from the edges around it: a plane through them. It is
  // what makes it finer than the stripes, and where it cannot be fitted is
  // where the projector's picture does not run smoothly, as at the edge of a
  // thing.
  void fitValues() {
    values.assign(static_cast<size_t>(width) * height, -1.0f);
    size_t knownPixels = 0;
    for (const int code : codes)
      knownPixels += code >= 0 ? 1 : 0;
    if (knownPixels == 0 || crossings == 0)
      return;
    const double spacing =
        static_cast<double>(knownPixels) / static_cast<double>(crossings);
    const int reach =
        std::clamp(std::max(window, static_cast<int>(std::ceil(1.5 * spacing))),
                   1, kWidestWindow);
    const float wide = static_cast<float>(stripe());
    const double worst = kWorstFit * std::max(wide, 1.0f);

    phParallelRows(width, height, [&](int first, int last) {
      for (int y = first; y < last; ++y)
        for (int x = 0; x < width; ++x) {
          const size_t i = static_cast<size_t>(y) * width + x;
          if (codes[i] < 0)
            continue;
          // About this pixel and its own stripe's middle, so the sums stay
          // small.
          const double middle =
              static_cast<double>(codes[i]) * wide + 0.5 * (wide - 1.0f);
          double n = 0, sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0, sw = 0,
                 sxw = 0, syw = 0, sww = 0;
          const auto add = [&](double dx, double dy, double w) {
            n += 1.0;
            sx += dx;
            sy += dy;
            sxx += dx * dx;
            syy += dy * dy;
            sxy += dx * dy;
            sw += w;
            sxw += dx * w;
            syw += dy * w;
            sww += w * w;
          };
          for (int oy = std::max(y - reach, 0);
               oy <= std::min(y + reach, height - 1); ++oy) {
            const size_t row = static_cast<size_t>(oy) * width;
            for (int ox = std::max(x - reach, 0);
                 ox <= std::min(x + reach, width - 1); ++ox) {
              const Crossing &right = across[row + ox];
              if (right.along >= 0.0f)
                add(ox - x + right.along, oy - y, right.value - middle);
              const Crossing &under = down[row + ox];
              if (under.along >= 0.0f)
                add(ox - x, oy - y + under.along, under.value - middle);
            }
          }
          if (n < kFewestCrossings)
            continue;
          // value = a dx + b dy + c
          const double m00 = sxx, m01 = sxy, m02 = sx;
          const double m11 = syy, m12 = sy, m22 = n;
          const double c00 = m11 * m22 - m12 * m12;
          const double c01 = m02 * m12 - m01 * m22;
          const double c02 = m01 * m12 - m02 * m11;
          const double det = m00 * c00 + m01 * c01 + m02 * c02;
          // All on one line says nothing of the slope across it.
          if (std::abs(det) < 1e-3 * n * sxx * syy + 1e-9)
            continue;
          const double c11 = m00 * m22 - m02 * m02;
          const double c12 = m01 * m02 - m00 * m12;
          const double c22 = m00 * m11 - m01 * m01;
          const double a = (c00 * sxw + c01 * syw + c02 * sw) / det;
          const double b = (c01 * sxw + c11 * syw + c12 * sw) / det;
          const double c = (c02 * sxw + c12 * syw + c22 * sw) / det;
          const double squares = sww - a * sxw - b * syw - c * sw;
          if (squares > worst * worst * n)
            continue;
          // It has to agree with the stripe the pixel read.
          if (std::abs(c) > 0.5 * wide + worst)
            continue;
          values[i] = static_cast<float>(
              std::clamp(middle + c, 0.0, static_cast<double>(length - 1)));
        }
    });
  }
};

} // namespace

int phGrayCodeBits(int length) {
  int bits = 1;
  while ((1 << bits) < length)
    ++bits;
  return bits;
}

int PhGrayCodeLayout::stepCount() const {
  return 2 + 2 * (phGrayCodeBits(width) + phGrayCodeBits(height));
}

PhGrayCodeStep PhGrayCodeLayout::step(int index) const {
  PhGrayCodeStep step;
  if (index <= 0)
    return step;
  if (index == 1) {
    step.kind = PhGrayCodeStepKind::White;
    return step;
  }
  index = std::min(index, stepCount() - 1) - 2;
  const int columnSteps = 2 * phGrayCodeBits(width);
  step.kind = index < columnSteps ? PhGrayCodeStepKind::Column
                                  : PhGrayCodeStepKind::Row;
  if (index >= columnSteps)
    index -= columnSteps;
  step.bit = index / 2;
  step.inverted = index % 2 != 0;
  return step;
}

bool PhGrayCodeLayout::isValid() const {
  return width > 0 && height > 0 && left >= 0 && top >= 0 &&
         left + width <= pictureWidth && top + height <= pictureHeight;
}

std::shared_ptr<PhImage> phDrawGrayCode(const PhGrayCodeLayout &layout,
                                        int index) {
  if (!layout.isValid())
    return nullptr;
  auto image = std::make_shared<PhImage>(
      layout.pictureWidth, layout.pictureHeight, PhPixelFormat::RGBA8);
  image->fill(0, 0, 0, 255);
  const PhGrayCodeStep step = layout.step(index);
  if (step.kind == PhGrayCodeStepKind::Black)
    return image;
  const int columnBits = phGrayCodeBits(layout.width);
  const int rowBits = phGrayCodeBits(layout.height);
  std::vector<uint8_t> along(static_cast<size_t>(layout.width) * 4);
  const auto put = [](uint8_t *p, bool on) {
    p[0] = p[1] = p[2] = on ? 255 : 0;
    p[3] = 255;
  };
  for (int x = 0; x < layout.width; ++x)
    put(along.data() + static_cast<size_t>(x) * 4,
        step.kind == PhGrayCodeStepKind::Column
            ? isBright(x, columnBits, step.bit, step.inverted)
            : true);
  for (int y = 0; y < layout.height; ++y) {
    if (step.kind == PhGrayCodeStepKind::Row &&
        !isBright(y, rowBits, step.bit, step.inverted))
      continue;
    std::memcpy(image->data() +
                    (static_cast<size_t>(layout.top + y) * layout.pictureWidth +
                     layout.left) *
                        4,
                along.data(), along.size());
  }
  return image;
}

PhGrayCodeMap
phDecodeGrayCode(const PhGrayCodeLayout &layout,
                 const std::vector<std::shared_ptr<const PhImage>> &frames,
                 const PhGrayCodeOptions &options) {
  PhGrayCodeMap map;
  if (!layout.isValid() ||
      static_cast<int>(frames.size()) != layout.stepCount()) {
    map.error = "the sequence is not whole";
    return map;
  }
  for (const auto &frame : frames)
    if (!frame || frame->format() != PhPixelFormat::R8 ||
        frame->width() != frames.front()->width() ||
        frame->height() != frames.front()->height()) {
      map.error = "the pictures of the sequence differ";
      return map;
    }
  map.width = frames.front()->width();
  map.height = frames.front()->height();
  map.projectorWidth = layout.width;
  map.projectorHeight = layout.height;
  const size_t count = static_cast<size_t>(map.width) * map.height;
  map.u.assign(count, -1.0f);
  map.v.assign(count, -1.0f);

  const int columnBits = phGrayCodeBits(layout.width);
  const int rowBits = phGrayCodeBits(layout.height);
  const uint8_t *black = frames[0]->data();
  const uint8_t *white = frames[1]->data();
  Axis columns{frames,
               black,
               white,
               2,
               columnBits,
               layout.width,
               map.width,
               map.height,
               options.minContrast,
               options.window};
  Axis rows{frames,
            black,
            white,
            2 + 2 * columnBits,
            rowBits,
            layout.height,
            map.width,
            map.height,
            options.minContrast,
            options.window};
  for (Axis *axis : {&columns, &rows}) {
    axis->chooseBits();
    if (axis->readBits == 0) {
      map.error = "showing the stripes changed nothing the camera could read";
      return map;
    }
    axis->readCodes();
    axis->findCrossings();
    axis->fitValues();
  }
  map.columnStripe = columns.stripe();
  map.rowStripe = rows.stripe();
  for (size_t i = 0; i < count; ++i)
    if (columns.values[i] >= 0.0f && rows.values[i] >= 0.0f) {
      map.u[i] = columns.values[i];
      map.v[i] = rows.values[i];
      ++map.known;
    }
  if (map.known == 0)
    map.error = "no part of the picture could be read";
  return map;
}

bool PhProjectionSamples::at(float x, float y, PhVector2f &projector) const {
  if (!isValid() || x < 0.0f || y < 0.0f)
    return false;
  const float gridX = x / static_cast<float>(spacing);
  const float gridY = y / static_cast<float>(spacing);
  const int across = columns();
  const int down = rows();
  const int ix = static_cast<int>(gridX);
  const int iy = static_cast<int>(gridY);
  if (ix >= across || iy >= down)
    return false;
  const int nx = std::min(ix + 1, across - 1);
  const int ny = std::min(iy + 1, down - 1);
  const float fx = gridX - static_cast<float>(ix);
  const float fy = gridY - static_cast<float>(iy);
  const auto node = [&](int column, int row) {
    return values.data() + (static_cast<size_t>(row) * across + column) * 2;
  };
  const float *a = node(ix, iy);
  const float *b = node(nx, iy);
  const float *c = node(ix, ny);
  const float *d = node(nx, ny);
  if (a[0] < 0.0f || b[0] < 0.0f || c[0] < 0.0f || d[0] < 0.0f)
    return false;
  const auto mix = [&](int i) {
    return (a[i] * (1.0f - fx) + b[i] * fx) * (1.0f - fy) +
           (c[i] * (1.0f - fx) + d[i] * fx) * fy;
  };
  projector = PhVector2f(mix(0), mix(1));
  return true;
}

PhProjectionSamples phSampleProjection(const PhGrayCodeMap &map,
                                       const PhGrayCodeLayout &layout,
                                       int spacing) {
  PhProjectionSamples samples;
  samples.width = map.width;
  samples.height = map.height;
  samples.projectorWidth = map.projectorWidth;
  samples.projectorHeight = map.projectorHeight;
  samples.left = layout.left;
  samples.top = layout.top;
  samples.pictureWidth = layout.pictureWidth;
  samples.pictureHeight = layout.pictureHeight;
  samples.spacing = std::max(spacing, 1);
  samples.values.reserve(static_cast<size_t>(samples.columns()) *
                         samples.rows() * 2);
  for (int row = 0; row < samples.rows(); ++row)
    for (int column = 0; column < samples.columns(); ++column) {
      const size_t i = static_cast<size_t>(row * samples.spacing) * map.width +
                       column * samples.spacing;
      samples.values.push_back(map.u[i]);
      samples.values.push_back(map.v[i]);
    }
  return samples;
}

namespace {

// Filled inwards from what is known, carrying the slope on where it can.
void fillUnknownNodes(std::vector<PhVector2f> &grid,
                      std::vector<uint8_t> &known, int columns, int rows,
                      size_t missing) {
  while (missing > 0) {
    std::vector<std::pair<size_t, PhVector2f>> filled;
    for (int row = 0; row < rows; ++row)
      for (int column = 0; column < columns; ++column) {
        const size_t i = static_cast<size_t>(row) * columns + column;
        if (known[i])
          continue;
        PhVector2f sum = PhVector2f::Zero();
        int count = 0;
        const auto look = [&](int dx, int dy) {
          const int c1 = column + dx, r1 = row + dy;
          if (c1 < 0 || r1 < 0 || c1 >= columns || r1 >= rows)
            return;
          const size_t near = static_cast<size_t>(r1) * columns + c1;
          if (!known[near])
            return;
          const int c2 = c1 + dx, r2 = r1 + dy;
          PhVector2f value = grid[near];
          if (c2 >= 0 && r2 >= 0 && c2 < columns && r2 < rows) {
            const size_t next = static_cast<size_t>(r2) * columns + c2;
            if (known[next])
              value = PhVector2f(2.0f * grid[near] - grid[next]);
          }
          sum += value;
          ++count;
        };
        look(1, 0);
        look(-1, 0);
        look(0, 1);
        look(0, -1);
        if (count > 0)
          filled.emplace_back(i, PhVector2f(sum / static_cast<float>(count)));
      }
    if (filled.empty())
      break;
    for (const auto &[i, value] : filled) {
      grid[i] = value;
      known[i] = 1;
      --missing;
    }
  }
}

// The middle of a projector pixel of the area, as a share of the picture from
// the bottom left.
PhVector2f pictureShare(const PhProjectionSamples &samples, float u, float v) {
  return PhVector2f((u + static_cast<float>(samples.left) + 0.5f) /
                        static_cast<float>(samples.pictureWidth),
                    1.0f - (v + static_cast<float>(samples.top) + 0.5f) /
                               static_cast<float>(samples.pictureHeight));
}

} // namespace

std::vector<PhVector2f>
phFitGridToProjection(const PhProjectionSamples &samples, PhVector4f region,
                      int columns, int rows) {
  if (!samples.isValid() || columns < 2 || rows < 2 ||
      samples.pictureWidth <= 0 || samples.pictureHeight <= 0)
    return {};
  if (!(region.z() > 0.0f) || !(region.w() > 0.0f)) {
    int left = samples.columns(), right = -1, top = samples.rows(), bottom = -1;
    for (int row = 0; row < samples.rows(); ++row)
      for (int column = 0; column < samples.columns(); ++column)
        if (samples.values[(static_cast<size_t>(row) * samples.columns() +
                            column) *
                           2] >= 0.0f) {
          left = std::min(left, column);
          right = std::max(right, column);
          top = std::min(top, row);
          bottom = std::max(bottom, row);
        }
    if (right < left)
      return {};
    region = PhVector4f(static_cast<float>(left * samples.spacing),
                        static_cast<float>(top * samples.spacing),
                        static_cast<float>((right - left) * samples.spacing),
                        static_cast<float>((bottom - top) * samples.spacing));
    if (!(region.z() > 0.0f) || !(region.w() > 0.0f))
      return {};
  }

  std::vector<PhVector2f> grid(static_cast<size_t>(columns) * rows);
  std::vector<uint8_t> known(grid.size(), 0);
  size_t missing = 0;
  for (int row = 0; row < rows; ++row)
    for (int column = 0; column < columns; ++column) {
      // Up from the bottom of the picture; the camera's y is down from the top.
      const float across = static_cast<float>(column) / (columns - 1);
      const float up = static_cast<float>(row) / (rows - 1);
      PhVector2f projector;
      const size_t i = static_cast<size_t>(row) * columns + column;
      if (samples.at(region.x() + across * region.z(),
                     region.y() + (1.0f - up) * region.w(), projector)) {
        grid[i] = pictureShare(samples, projector.x(), projector.y());
        known[i] = 1;
      } else {
        ++missing;
      }
    }
  if (missing == grid.size())
    return {};

  fillUnknownNodes(grid, known, columns, rows, missing);
  return grid;
}

std::vector<PhVector2f> phFitGridToSurface(const std::vector<float> &points,
                                           const PhProjectionSamples &samples,
                                           int columns, int rows) {
  constexpr size_t kNeighbours = 24;
  const size_t count = points.size() / 4;
  if (count < kNeighbours || columns < 2 || rows < 2 ||
      samples.pictureWidth <= 0 || samples.pictureHeight <= 0)
    return {};

  std::vector<PhVector2f> grid(static_cast<size_t>(columns) * rows);
  std::vector<uint8_t> known(grid.size(), 0);
  size_t missing = 0;
  // How far apart points are, for when a node has none anywhere near it.
  const double typical = std::sqrt(1.0 / static_cast<double>(count));
  std::vector<std::pair<double, size_t>> nearest;
  nearest.reserve(count);
  for (int row = 0; row < rows; ++row)
    for (int column = 0; column < columns; ++column) {
      const size_t node = static_cast<size_t>(row) * columns + column;
      // Up from the bottom of the picture; a texture's v is down from the top.
      const double su = static_cast<double>(column) / (columns - 1);
      const double sv = 1.0 - static_cast<double>(row) / (rows - 1);
      nearest.clear();
      for (size_t i = 0; i < count; ++i) {
        const double du = points[i * 4] - su;
        const double dv = points[i * 4 + 1] - sv;
        nearest.emplace_back(du * du + dv * dv, i);
      }
      std::nth_element(nearest.begin(), nearest.begin() + kNeighbours - 1,
                       nearest.end());
      // Out on its own, it has nothing to say about this node.
      if (std::sqrt(nearest[kNeighbours - 1].first) > 8.0 * typical + 0.02) {
        ++missing;
        continue;
      }
      // A local plane each for u and v of the projector, about the node.
      Eigen::Matrix3d normal = Eigen::Matrix3d::Zero();
      Eigen::Vector3d alongU = Eigen::Vector3d::Zero();
      Eigen::Vector3d alongV = Eigen::Vector3d::Zero();
      for (size_t k = 0; k < kNeighbours; ++k) {
        const size_t i = nearest[k].second;
        const Eigen::Vector3d row3(points[i * 4] - su, points[i * 4 + 1] - sv,
                                   1.0);
        normal += row3 * row3.transpose();
        alongU += row3 * points[i * 4 + 2];
        alongV += row3 * points[i * 4 + 3];
      }
      const Eigen::ColPivHouseholderQR<Eigen::Matrix3d> solver(normal);
      if (solver.rank() < 3) {
        ++missing;
        continue;
      }
      const Eigen::Vector3d u = solver.solve(alongU);
      const Eigen::Vector3d v = solver.solve(alongV);
      // Parts of the texture lying in two places (mirrored, a seam): the plane
      // fits neither.
      double squares = 0.0;
      for (size_t k = 0; k < kNeighbours; ++k) {
        const size_t i = nearest[k].second;
        const Eigen::Vector3d row3(points[i * 4] - su, points[i * 4 + 1] - sv,
                                   1.0);
        const double eu = u.dot(row3) - points[i * 4 + 2];
        const double ev = v.dot(row3) - points[i * 4 + 3];
        squares += eu * eu + ev * ev;
      }
      if (std::sqrt(squares / kNeighbours) > kWorstSurfaceFit) {
        ++missing;
        continue;
      }
      grid[node] = pictureShare(samples, static_cast<float>(u.z()),
                                static_cast<float>(v.z()));
      known[node] = 1;
    }
  if (missing == grid.size())
    return {};
  fillUnknownNodes(grid, known, columns, rows, missing);
  return grid;
}

PH_REGISTRATION {
  PhType<PhProjectionSamples>("ProjectionSamples")
      .module("Calibration")
      .constructor<>()
      .property("width", &PhProjectionSamples::width)
      .property("height", &PhProjectionSamples::height)
      .property("projectorWidth", &PhProjectionSamples::projectorWidth)
      .property("projectorHeight", &PhProjectionSamples::projectorHeight)
      .property("left", &PhProjectionSamples::left)
      .property("top", &PhProjectionSamples::top)
      .property("pictureWidth", &PhProjectionSamples::pictureWidth)
      .property("pictureHeight", &PhProjectionSamples::pictureHeight)
      .property("spacing", &PhProjectionSamples::spacing)
      .property("values", &PhProjectionSamples::values);
}
