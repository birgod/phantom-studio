#include "cv/PhPanoramaStitcher.hpp"

#include "core/PhImageOps.hpp"
#include "os/PhParallel.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <numbers>

namespace {

// A place is read from this many cameras at most, the ones it is deepest in.
constexpr int kMostPerPlace = 3;
constexpr uint32_t kWholeShare = 1u << 15;

struct Source {
  const uint8_t *data = nullptr;
  size_t width = 0;
  size_t bytes = 0;
};

inline void readInto(const Source &source, uint32_t pixel, int alongX,
                     int alongY, int out[3]) {
  const size_t bytes = source.bytes;
  const uint8_t *a = source.data + pixel * bytes;
  const uint8_t *b = a + bytes;
  const uint8_t *c = a + source.width * bytes;
  const uint8_t *d = c + bytes;
  const int x0 = 256 - alongX;
  const int y0 = 256 - alongY;
  for (int i = 0; i < 3; ++i)
    out[i] = (((a[i] * x0 + b[i] * alongX) * y0 +
               (c[i] * x0 + d[i] * alongX) * alongY) +
              (1 << 15)) >>
             16;
}

// The picture as something to read from: what it is if that can be read, and
// otherwise a copy that can, which `kept` holds on to.
Source sourceOf(const PhImage *picture,
                std::vector<std::shared_ptr<PhImage>> &kept) {
  if (!picture || !picture->isValid() || picture->width() < 2 ||
      picture->height() < 2)
    return {};
  const uint8_t *data = picture->data();
  size_t bytes = 0;
  if (picture->format() == PhPixelFormat::RGBA8)
    bytes = 4;
  else if (picture->format() == PhPixelFormat::RGB8)
    bytes = 3;
  else {
    auto converted = PhImageOps::convert(*picture, PhPixelFormat::RGBA8);
    if (!converted)
      return {};
    data = converted->data();
    bytes = 4;
    kept.push_back(std::shared_ptr<PhImage>(std::move(converted)));
  }
  return {data, static_cast<size_t>(picture->width()), bytes};
}

} // namespace

bool PhPanoramaOptions::operator==(const PhPanoramaOptions &other) const {
  return layout == other.layout && height == other.height &&
         orientation == other.orientation && maxAngle == other.maxAngle &&
         seamSharpness == other.seamSharpness;
}

int phPanoramaWidth(PhEnvironmentLayout layout, int height) {
  return static_cast<int>(
      std::lround(static_cast<float>(height) * phEnvLayoutAspect(layout)));
}

void PhPanoramaStitcher::build(const std::vector<PhPanoramaCamera> &cameras,
                               const PhPanoramaOptions &options, int width,
                               int height) {
  _cameras = cameras;
  _options = options;
  _width = width;
  _height = height;
  _rows.assign(height, Row{});

  // A direction as the layout has it is the scene's, x right, y up, z forward;
  // with the picture's middle at -z, what looks along it is turned half way
  // round, and the frame of a camera has y down, which comes to -d.
  const Eigen::Matrix3f sceneFromPanorama =
      options.orientation.toEigen().conjugate().toRotationMatrix();
  std::vector<Eigen::Matrix3f> cameraFromPanorama;
  cameraFromPanorama.reserve(cameras.size());
  for (const PhPanoramaCamera &camera : cameras)
    cameraFromPanorama.push_back(
        camera.rotation.toEigen().conjugate().toRotationMatrix() *
        -sceneFromPanorama);
  const float maxAngle =
      options.maxAngle * static_cast<float>(std::numbers::pi) / 180.0f;
  const float sharpness = std::max(options.seamSharpness, 0.25f);

  phParallelRows(width, height, [&](int firstRow, int lastRow) {
    struct Found {
      float weight = 0.0f;
      Sample sample;
    };
    for (int v = firstRow; v < lastRow; ++v) {
      Row &row = _rows[v];
      row.counts.assign(width, 0);
      const float pv = (static_cast<float>(v) + 0.5f) / height;
      for (int u = 0; u < width; ++u) {
        PhVector3f direction;
        if (!phEnvUvToDirection(
                PhVector2f((static_cast<float>(u) + 0.5f) / width, pv),
                options.layout, direction))
          continue;
        Found found[kMostPerPlace];
        int count = 0;
        for (size_t c = 0; c < cameras.size(); ++c) {
          const PhCameraIntrinsics &lens = cameras[c].lens;
          if (!lens.isValid())
            continue;
          const Eigen::Vector3f inCamera =
              cameraFromPanorama[c] * direction.toEigen();
          PhVector2f pixel;
          if (!lens.projectDirection(PhVector3f(inCamera), pixel))
            continue;
          const float lensWidth = static_cast<float>(lens.width);
          const float lensHeight = static_cast<float>(lens.height);
          const float px = pixel.x();
          const float py = pixel.y();
          if (!(px >= -0.5f && py >= -0.5f && px <= lensWidth - 0.5f &&
                py <= lensHeight - 0.5f))
            continue;
          float margin = std::min({px + 0.5f, lensWidth - 0.5f - px, py + 0.5f,
                                   lensHeight - 0.5f - py}) /
                         (0.5f * std::min(lensWidth, lensHeight));
          if (maxAngle > 0.0f) {
            const float off = std::atan2(std::hypot(inCamera.x(), inCamera.y()),
                                         inCamera.z());
            if (off >= maxAngle)
              continue;
            margin = std::min(margin, (maxAngle - off) / maxAngle);
          }
          const float weight = std::pow(std::max(margin, 1e-4f), sharpness);
          // The deepest few, in order.
          int place = count;
          while (place > 0 && found[place - 1].weight < weight)
            --place;
          if (place >= kMostPerPlace)
            continue;
          for (int i = std::min(count, kMostPerPlace - 1); i > place; --i)
            found[i] = found[i - 1];
          count = std::min(count + 1, kMostPerPlace);

          const float sx = std::clamp(px, 0.0f, lensWidth - 1.0f);
          const float sy = std::clamp(py, 0.0f, lensHeight - 1.0f);
          const int ix = std::min(static_cast<int>(sx), lens.width - 2);
          const int iy = std::min(static_cast<int>(sy), lens.height - 2);
          Sample sample;
          sample.pixel = static_cast<uint32_t>(iy) * lens.width + ix;
          sample.alongX = static_cast<uint16_t>(
              std::lround((sx - static_cast<float>(ix)) * 256.0f));
          sample.alongY = static_cast<uint16_t>(
              std::lround((sy - static_cast<float>(iy)) * 256.0f));
          sample.camera = static_cast<uint16_t>(c);
          found[place] = {weight, sample};
        }
        if (count == 0)
          continue;
        float total = 0.0f;
        for (int i = 0; i < count; ++i)
          total += found[i].weight;
        // Adding up to the whole exactly, which is what lets the sum be shifted
        // rather than divided. The deepest takes what rounding leaves.
        uint32_t others = 0;
        for (int i = count - 1; i > 0; --i) {
          const uint32_t share = static_cast<uint32_t>(
              std::lround(found[i].weight / total * kWholeShare));
          found[i].sample.weight = static_cast<uint16_t>(share);
          others += share;
        }
        found[0].sample.weight = static_cast<uint16_t>(kWholeShare - others);
        row.counts[u] = static_cast<uint8_t>(count);
        for (int i = 0; i < count; ++i)
          row.samples.push_back(found[i].sample);
      }
      row.samples.shrink_to_fit();
    }
  });
}

void PhPanoramaStitcher::setGains(const std::vector<PhVector3f> &gains) {
  _gains = gains;
  _gainTables.clear();
}

std::shared_ptr<PhImage>
PhPanoramaStitcher::stitch(const std::vector<const PhImage *> &pictures,
                           const std::vector<PhPanoramaCamera> &cameras,
                           const PhPanoramaOptions &options) {
  const int height = std::max(options.height, 2);
  auto into = std::make_shared<PhImage>(phPanoramaWidth(options.layout, height),
                                        height, PhPixelFormat::RGBA8);
  return stitchInto(pictures, cameras, options, *into) ? into : nullptr;
}

bool PhPanoramaStitcher::stitchInto(
    const std::vector<const PhImage *> &pictures,
    const std::vector<PhPanoramaCamera> &cameras,
    const PhPanoramaOptions &options, PhImage &into) {
  if (pictures.size() != cameras.size() || cameras.empty() || !into.isValid() ||
      into.format() != PhPixelFormat::RGBA8)
    return false;

  // Each lens on the grid its picture came on. A camera with no picture keeps
  // the grid it last had, so losing one does not cost a new table.
  std::vector<PhPanoramaCamera> placed = cameras;
  for (size_t c = 0; c < placed.size(); ++c) {
    PhCameraIntrinsics &lens = placed[c].lens;
    int width = lens.width;
    int height = lens.height;
    if (pictures[c] && pictures[c]->isValid()) {
      width = pictures[c]->width();
      height = pictures[c]->height();
    } else if (c < _cameras.size() && _cameras[c].lens.isValid()) {
      width = _cameras[c].lens.width;
      height = _cameras[c].lens.height;
    }
    if (lens.isValid() && (width != lens.width || height != lens.height))
      lens = lens.filling(width, height);
  }
  if (_width != into.width() || _height != into.height() ||
      !(options == _options) ||
      !std::ranges::equal(placed, _cameras, [](const auto &x, const auto &y) {
        return x.lens == y.lens && x.rotation == y.rotation;
      }))
    build(placed, options, into.width(), into.height());

  std::vector<std::shared_ptr<PhImage>> kept;
  std::vector<Source> sources;
  sources.reserve(pictures.size());
  for (const PhImage *picture : pictures)
    sources.push_back(sourceOf(picture, kept));

  if (_gainTables.size() != cameras.size()) {
    _gainTables.resize(cameras.size());
    for (size_t c = 0; c < cameras.size(); ++c)
      for (int channel = 0; channel < 3; ++channel) {
        const float gain =
            c < _gains.size() ? _gains[c].toEigen()[channel] : 1.0f;
        for (int value = 0; value < 256; ++value)
          _gainTables[c][channel][value] = static_cast<uint8_t>(std::clamp(
              std::lround(static_cast<float>(value) * gain), 0l, 255l));
      }
  }

  const int width = _width;
  uint8_t *written = into.data();
  const size_t rowBytes = static_cast<size_t>(width) * 4;
  phParallelRows(width, _height, [&](int firstRow, int lastRow) {
    for (int v = firstRow; v < lastRow; ++v) {
      const Row &row = _rows[v];
      uint8_t *out = written + static_cast<size_t>(v) * rowBytes;
      std::memset(out, 0, rowBytes);
      const Sample *sample = row.samples.data();
      for (int u = 0; u < width; ++u, out += 4) {
        const int count = row.counts[u];
        if (count == 0)
          continue;
        uint32_t sum[3] = {0, 0, 0};
        uint32_t share = 0;
        for (int i = 0; i < count; ++i, ++sample) {
          const Source &source = sources[sample->camera];
          if (!source.data)
            continue;
          int value[3];
          readInto(source, sample->pixel, sample->alongX, sample->alongY,
                   value);
          const auto &tables = _gainTables[sample->camera];
          for (int channel = 0; channel < 3; ++channel)
            sum[channel] += tables[channel][value[channel]] * sample->weight;
          share += sample->weight;
        }
        if (share == kWholeShare) {
          for (int channel = 0; channel < 3; ++channel)
            out[channel] =
                static_cast<uint8_t>((sum[channel] + (kWholeShare >> 1)) >> 15);
          out[3] = 255;
        } else if (share != 0) {
          for (int channel = 0; channel < 3; ++channel)
            out[channel] =
                static_cast<uint8_t>((sum[channel] + (share >> 1)) / share);
          out[3] = 255;
        }
      }
    }
  });
  return true;
}

std::vector<PhRigOverlapColour> PhPanoramaStitcher::measureOverlaps(
    const std::vector<const PhImage *> &pictures, int spacing) const {
  if (pictures.size() != _cameras.size())
    return {};
  std::vector<std::shared_ptr<PhImage>> kept;
  std::vector<Source> sources;
  for (const PhImage *picture : pictures)
    sources.push_back(sourceOf(picture, kept));

  struct Sums {
    double a[3] = {0.0, 0.0, 0.0};
    double b[3] = {0.0, 0.0, 0.0};
    double count = 0.0;
  };
  std::map<std::pair<int, int>, Sums> found;
  spacing = std::max(spacing, 1);
  for (int v = 0; v < _height; v += spacing) {
    const Row &row = _rows[v];
    const Sample *sample = row.samples.data();
    for (int u = 0; u < _width; ++u) {
      const int count = row.counts[u];
      if (count >= 2 && u % spacing == 0)
        for (int i = 0; i < count; ++i)
          for (int j = i + 1; j < count; ++j) {
            const Source &first = sources[sample[i].camera];
            const Source &second = sources[sample[j].camera];
            if (!first.data || !second.data)
              continue;
            const bool inOrder = sample[i].camera < sample[j].camera;
            const Sample &a = inOrder ? sample[i] : sample[j];
            const Sample &b = inOrder ? sample[j] : sample[i];
            int va[3], vb[3];
            readInto(sources[a.camera], a.pixel, a.alongX, a.alongY, va);
            readInto(sources[b.camera], b.pixel, b.alongX, b.alongY, vb);
            Sums &sums = found[{a.camera, b.camera}];
            for (int channel = 0; channel < 3; ++channel) {
              sums.a[channel] += va[channel];
              sums.b[channel] += vb[channel];
            }
            sums.count += 1.0;
          }
      sample += count;
    }
  }
  std::vector<PhRigOverlapColour> overlaps;
  for (const auto &[pair, sums] : found) {
    PhRigOverlapColour overlap;
    overlap.a = pair.first;
    overlap.b = pair.second;
    overlap.count = sums.count;
    overlap.meanA = PhVector3f(static_cast<float>(sums.a[0] / sums.count),
                               static_cast<float>(sums.a[1] / sums.count),
                               static_cast<float>(sums.a[2] / sums.count));
    overlap.meanB = PhVector3f(static_cast<float>(sums.b[0] / sums.count),
                               static_cast<float>(sums.b[1] / sums.count),
                               static_cast<float>(sums.b[2] / sums.count));
    overlaps.push_back(overlap);
  }
  return overlaps;
}
