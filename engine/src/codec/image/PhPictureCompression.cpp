#include "codec/image/PhPictureCompression.hpp"

#include "math/PhHalf.hpp"
#include "os/PhParallel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numeric>
#include <utility>
#include <vector>

#include <ConvectionKernels.h>
#include <bc7enc.h>
#include <rgbcx.h>

namespace {

using Pixel = std::array<float, 4>;

bool isLight(const PhImage &picture) {
  return picture.format() == PhPixelFormat::RGBA16F;
}

bool canBeRead(const PhImage &picture) {
  switch (picture.format()) {
  case PhPixelFormat::R8:
  case PhPixelFormat::RGB8:
  case PhPixelFormat::RGBA8:
  case PhPixelFormat::RGBA16F:
    return picture.isValid();
  default:
    return false;
  }
}

// Between what a picture holds and what can be averaged.
class Averaging {
public:
  Averaging(const PhImage &picture, PhPictureUse use)
      : _isLight(isLight(picture)), _channels(picture.channels()),
        // Light is that, whatever it is looked at for; and one channel is no
        // direction.
        _use(_isLight || use == PhPictureUse::Cutout ? PhPictureUse::Color
             : use == PhPictureUse::Normal && _channels < 3 ? PhPictureUse::Data
                                                            : use) {
    for (int i = 0; i < 256; ++i)
      _light[i] = std::pow(static_cast<float>(i) / 255.0f, 2.2f);
  }

  Pixel read(const uint8_t *at) const {
    Pixel pixel{0.0f, 0.0f, 0.0f, 1.0f};
    if (_isLight) {
      std::array<uint16_t, 4> halves;
      std::memcpy(halves.data(), at, sizeof(halves));
      for (int c = 0; c < 4; ++c)
        pixel[c] = phHalfToFloat(halves[c]);
    } else {
      for (int c = 0; c < _channels; ++c)
        pixel[c] = c < 3 && _use == PhPictureUse::Color
                       ? _light[at[c]]
                       : static_cast<float>(at[c]) / 255.0f;
    }
    if (_use == PhPictureUse::Normal)
      for (int c = 0; c < 3; ++c)
        pixel[c] = pixel[c] * 2.0f - 1.0f;
    return pixel;
  }

  void write(Pixel pixel, uint8_t *at) const {
    if (_isLight) {
      std::array<uint16_t, 4> halves;
      for (int c = 0; c < 4; ++c)
        halves[c] = phFloatToHalf(pixel[c]);
      std::memcpy(at, halves.data(), sizeof(halves));
      return;
    }
    if (_use == PhPictureUse::Normal) {
      const float length = std::sqrt(pixel[0] * pixel[0] + pixel[1] * pixel[1] +
                                     pixel[2] * pixel[2]);
      for (int c = 0; c < 3; ++c)
        pixel[c] =
            (length > 0.0f ? pixel[c] / length : (c == 2 ? 1.0f : 0.0f)) *
                0.5f +
            0.5f;
    }
    for (int c = 0; c < _channels; ++c) {
      const float value = c < 3 && _use == PhPictureUse::Color
                              ? std::pow(std::max(pixel[c], 0.0f), 1.0f / 2.2f)
                              : pixel[c];
      at[c] = static_cast<uint8_t>(
          std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    }
  }

  // Whether a pixel counts for as much as it is seen.
  bool weighsAlpha() const {
    return _use == PhPictureUse::Color && _channels == 4;
  }

private:
  bool _isLight;
  int _channels;
  PhPictureUse _use;
  std::array<float, 256> _light;
};

// Which pixels of `from` in a row one of `to` covers, and how much of each.
struct Cover {
  int first = 0;
  std::array<float, 4> parts{}; // three at most, as halving rounds down
  int count = 0;
};
std::vector<Cover> coversOf(int from, int to) {
  std::vector<Cover> covers(to);
  const double step = static_cast<double>(from) / to;
  for (int i = 0; i < to; ++i) {
    const double begin = i * step, end = begin + step;
    Cover &cover = covers[i];
    cover.first = static_cast<int>(begin);
    for (int at = cover.first; at < from && at < end && cover.count < 4; ++at)
      cover.parts[cover.count++] = static_cast<float>(
          (std::min(end, at + 1.0) - std::max<double>(begin, at)) / step);
  }
  return covers;
}

std::shared_ptr<PhImage> halved(const PhImage &from,
                                const Averaging &averaging) {
  const int width = std::max(1, from.width() / 2);
  const int height = std::max(1, from.height() / 2);
  auto to = std::make_shared<PhImage>(width, height, from.format());
  to->setColorSpace(from.colorSpace());
  const auto columns = coversOf(from.width(), width);
  const auto rows = coversOf(from.height(), height);
  const size_t size = from.bytesPerPixel();
  const size_t fromStride = size * from.width(), toStride = size * width;
  const uint8_t *source = from.data();
  uint8_t *target = to->data();
  phParallelRows(width, height, [&](int firstRow, int lastRow) {
    for (int y = firstRow; y < lastRow; ++y)
      for (int x = 0; x < width; ++x) {
        Pixel sum{}, seen{};
        for (int j = 0; j < rows[y].count; ++j)
          for (int i = 0; i < columns[x].count; ++i) {
            const Pixel pixel =
                averaging.read(source + (rows[y].first + j) * fromStride +
                               (columns[x].first + i) * size);
            const float part = rows[y].parts[j] * columns[x].parts[i];
            for (int c = 0; c < 4; ++c) {
              sum[c] += pixel[c] * part;
              seen[c] += pixel[c] * part * pixel[3];
            }
          }
        // What nobody sees has the colour it has.
        if (averaging.weighsAlpha() && sum[3] > 0.0f)
          for (int c = 0; c < 3; ++c)
            sum[c] = seen[c] / sum[3];
        averaging.write(sum, target + y * toStride + x * size);
      }
  });
  return to;
}

// Of the pixels of an RGBA8 picture, how many have each alpha.
std::array<size_t, 256> alphasOf(const PhImage &picture) {
  std::array<size_t, 256> counts{};
  const size_t count = static_cast<size_t>(picture.width()) * picture.height();
  for (size_t i = 0; i < count; ++i)
    ++counts[picture.data()[i * 4 + 3]];
  return counts;
}

constexpr int kThere = 128; // of an alpha: half

// The part of a picture that is there when it is cut out.
double partThere(const PhImage &picture) {
  const auto alphas = alphasOf(picture);
  const size_t there =
      std::accumulate(alphas.begin() + kThere, alphas.end(), size_t{0});
  return static_cast<double>(there) /
         (static_cast<double>(picture.width()) * picture.height());
}

// The picture with its alphas so much greater or less that `part` is there, or
// a pixel at least.
std::shared_ptr<const PhImage> withThere(const PhImage &picture, double part) {
  const auto alphas = alphasOf(picture);
  const size_t count = static_cast<size_t>(picture.width()) * picture.height();
  const auto wanted = std::max<size_t>(
      1, static_cast<size_t>(std::llround(part * static_cast<double>(count))));
  int least = 255;
  for (size_t there = alphas[255]; least > 1 && there < wanted;)
    there += alphas[--least];
  auto made = std::make_shared<PhImage>(picture.width(), picture.height(),
                                        picture.format());
  made->setColorSpace(picture.colorSpace());
  std::memcpy(made->data(), picture.data(), picture.totalBytes());
  for (size_t i = 0; i < count; ++i) {
    uint8_t &alpha = made->data()[i * 4 + 3];
    alpha = static_cast<uint8_t>(std::min(255, alpha * kThere / least));
  }
  return made;
}

// The picture and its mipmaps, not in blocks yet.
std::vector<std::shared_ptr<const PhImage>>
levelsOf(std::shared_ptr<const PhImage> picture, PhPictureUse use) {
  const Averaging averaging(*picture, use);
  std::vector<std::shared_ptr<const PhImage>> levels{std::move(picture)};
  while (levels.back()->width() > 1 || levels.back()->height() > 1)
    levels.push_back(halved(*levels.back(), averaging));
  if (use == PhPictureUse::Cutout &&
      levels.front()->format() == PhPixelFormat::RGBA8)
    if (const double part = partThere(*levels.front());
        part > 0.0 && part < 1.0)
      for (size_t i = 1; i < levels.size(); ++i)
        levels[i] = withThere(*levels[i], part);
  return levels;
}

// The 16 pixels of a block; those past the edge are the last before it.
template <typename Channel>
void takeBlock(const PhImage &picture, int blockX, int blockY,
               Channel (&out)[16][4]) {
  const int channels = picture.channels();
  const size_t size = picture.bytesPerPixel();
  for (int i = 0; i < 16; ++i) {
    const int x = std::min(blockX * 4 + i % 4, picture.width() - 1);
    const int y = std::min(blockY * 4 + i / 4, picture.height() - 1);
    const uint8_t *at =
        picture.data() + (static_cast<size_t>(y) * picture.width() + x) * size;
    if constexpr (sizeof(Channel) == 2) {
      std::memcpy(out[i], at, size);
    } else {
      out[i][3] = 255;
      if (channels == 1)
        std::fill_n(out[i], 3, *at);
      else
        std::memcpy(out[i], at, channels);
    }
  }
}

std::shared_ptr<const PhImage> inBlocks(const PhImage &picture,
                                        PhPixelFormat format,
                                        const std::stop_token &stop) {
  auto blocks =
      std::make_shared<PhImage>(picture.width(), picture.height(), format);
  blocks->setColorSpace(picture.colorSpace());
  const int across = (picture.width() + 3) / 4;
  const int down = (picture.height() + 3) / 4;
  const size_t size = phBlockBytes(format);
  const auto target = [&](int x, int y) {
    return blocks->data() + (static_cast<size_t>(y) * across + x) * size;
  };
  const auto eachRow = [&](const auto &work) {
    // As wide as a row of blocks has pixels.
    phParallelRows(across * 16, down, [&](int firstRow, int lastRow) {
      for (int y = firstRow; y < lastRow && !stop.stop_requested(); ++y)
        work(y);
    });
  };

  if (format == PhPixelFormat::BC6H_RGB) {
    // Eight at a time is how it works.
    constexpr int kAtOnce = cvtt::NumParallelBlocks;
    cvtt::Options options;
    // One round loses nothing over three, which take three times as long.
    options.refineRoundsBC6H = 1;
    options.flags = cvtt::Flags::BC6H_FastIndexing | cvtt::Flags::Uniform;
    eachRow([&](int y) {
      for (int x = 0; x < across; x += kAtOnce) {
        cvtt::PixelBlockF16 pixels[kAtOnce] = {};
        const int count = std::min(kAtOnce, across - x);
        for (int i = 0; i < count; ++i)
          takeBlock(picture, x + i, y, pixels[i].m_pixels);
        uint8_t made[kAtOnce * 16];
        cvtt::Kernels::EncodeBC6HU(made, pixels, options);
        std::memcpy(target(x, y), made, count * size);
      }
    });
    return blocks;
  }

  bc7enc_compress_block_params params;
  bc7enc_compress_block_params_init(&params);
  bc7enc_compress_block_params_init_linear_weights(&params);
  params.m_uber_level = BC7ENC_MAX_UBER_LEVEL;
  eachRow([&](int y) {
    for (int x = 0; x < across; ++x) {
      uint8_t pixels[16][4];
      takeBlock(picture, x, y, pixels);
      if (format == PhPixelFormat::BC5_RG)
        rgbcx::encode_bc5_hq(target(x, y), pixels[0]);
      else
        bc7enc_compress_block(target(x, y), pixels, &params);
    }
  });
  return blocks;
}

// Whether BC6H holds it: it has no alpha, and nothing below 0.
bool fitsLightBlocks(const PhImage &picture) {
  const auto *halves = reinterpret_cast<const uint16_t *>(picture.data());
  const size_t count = static_cast<size_t>(picture.width()) * picture.height();
  constexpr uint16_t kOne = 0x3C00, kNegative = 0x8000, kInfinite = 0x7C00;
  for (size_t i = 0; i < count; ++i, halves += 4) {
    if (halves[3] != kOne)
      return false;
    for (int c = 0; c < 3; ++c)
      if (halves[c] > kNegative || (halves[c] & kInfinite) == kInfinite)
        return false;
  }
  return true;
}

PhPixelFormat blocksFor(const PhImage &picture, PhPictureUse use) {
  if (picture.width() % 4 != 0 || picture.height() % 4 != 0)
    return PhPixelFormat::Unknown;
  if (isLight(picture))
    return fitsLightBlocks(picture) ? PhPixelFormat::BC6H_RGB
                                    : PhPixelFormat::Unknown;
  return use == PhPictureUse::Normal ? PhPixelFormat::BC5_RG
                                     : PhPixelFormat::BC7_RGBA;
}

// The first of `levels`, copied, with the rest as its mipmaps.
std::shared_ptr<PhImage>
pictureOf(const std::vector<std::shared_ptr<const PhImage>> &levels) {
  const PhImage &first = *levels.front();
  auto picture =
      std::make_shared<PhImage>(first.width(), first.height(), first.format());
  std::memcpy(picture->data(), first.data(), first.totalBytes());
  picture->setColorSpace(first.colorSpace());
  picture->setMipmaps({levels.begin() + 1, levels.end()});
  return picture;
}

} // namespace

PhPictureUse phUseForBoth(PhPictureUse one, PhPictureUse other) {
  const auto isSeen = [](PhPictureUse use) {
    return use == PhPictureUse::Color || use == PhPictureUse::Cutout;
  };
  return one == other                   ? one
         : isSeen(one) && isSeen(other) ? PhPictureUse::Color
                                        : PhPictureUse::Data;
}

void phMakeMipmaps(PhImage &picture, PhPictureUse use) {
  if (canBeRead(picture))
    picture.setMipmaps(phMipmapsOf(picture, use));
}

std::vector<std::shared_ptr<const PhImage>> phMipmapsOf(const PhImage &picture,
                                                        PhPictureUse use) {
  if (!canBeRead(picture))
    return {};
  // Not its owner: only looked at while this runs.
  auto levels = levelsOf({std::shared_ptr<const PhImage>(), &picture}, use);
  levels.erase(levels.begin());
  return levels;
}

std::shared_ptr<PhImage>
phCompressPicture(std::shared_ptr<const PhImage> picture, PhPictureUse use,
                  std::stop_token stop) {
  if (!picture || !canBeRead(*picture))
    return nullptr;
  static std::once_flag prepared;
  std::call_once(prepared, [] {
    bc7enc_compress_block_init();
    rgbcx::init();
  });
  const PhPixelFormat format = blocksFor(*picture, use);
  auto levels = levelsOf(std::move(picture), use);
  if (format != PhPixelFormat::Unknown)
    for (auto &level : levels)
      level = inBlocks(*level, format, stop);
  return stop.stop_requested() ? nullptr : pictureOf(levels);
}
