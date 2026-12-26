#include "codec/image/impl/PhExrWriter.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <miniz.h>

// The file is little-endian, as are the pictures.
static_assert(std::endian::native == std::endian::little);

namespace {
constexpr int kBlockLines = 16; // in one ZIP block
constexpr uint8_t kZip = 3;
constexpr int32_t kHalf = 1;
constexpr int32_t kFloat = 2;

class Bytes {
public:
  template <typename T> void put(T value) {
    const auto *raw = reinterpret_cast<const uint8_t *>(&value);
    _bytes.insert(_bytes.end(), raw, raw + sizeof(value));
  }
  void raw(const uint8_t *data, size_t size) {
    _bytes.insert(_bytes.end(), data, data + size);
  }
  // With its closing zero.
  void text(std::string_view value) {
    _bytes.insert(_bytes.end(), value.begin(), value.end());
    _bytes.push_back(0);
  }
  void attribute(std::string_view name, std::string_view type, int32_t size) {
    text(name);
    text(type);
    put(size);
  }
  template <typename T> void set(size_t at, T value) {
    std::memcpy(_bytes.data() + at, &value, sizeof(value));
  }
  size_t size() const { return _bytes.size(); }
  const std::vector<uint8_t> &all() const { return _bytes; }

private:
  std::vector<uint8_t> _bytes;
};

bool isWhole(const PhExrChannel &channel) {
  return channel.isWhole || channel.values;
}
size_t sizeOf(const PhExrChannel &channel) { return isWhole(channel) ? 4 : 2; }

// The colours and all else, by their names: the order the format has them in.
std::vector<PhExrChannel> channelsOf(const PhExrPicture &picture) {
  std::vector<PhExrChannel> channels = picture.others;
  const std::string_view colours = picture.alpha ? "RGBA" : "RGB";
  for (size_t i = 0; i < colours.size(); ++i)
    channels.push_back(
        {std::string(1, colours[i]), false, picture.halves + i * 2, 8});
  std::ranges::sort(channels, {}, &PhExrChannel::name);
  return channels;
}

void writeHeader(Bytes &out, const PhExrPicture &picture,
                 const std::vector<PhExrChannel> &channels) {
  out.put<uint32_t>(20000630); // the format's number
  out.put<uint32_t>(2);        // its version: scan lines, one part
  size_t listed = 1;
  for (const PhExrChannel &channel : channels)
    listed += channel.name.size() + 1 + 16;
  out.attribute("channels", "chlist", static_cast<int32_t>(listed));
  for (const PhExrChannel &channel : channels) {
    out.text(channel.name);
    out.put(isWhole(channel) ? kFloat : kHalf);
    out.put<uint32_t>(0); // linear, and three bytes unused
    out.put<int32_t>(1);  // every pixel, both ways
    out.put<int32_t>(1);
  }
  out.put<uint8_t>(0);
  out.attribute("compression", "compression", 1);
  out.put(kZip);
  for (const char *window : {"dataWindow", "displayWindow"}) {
    out.attribute(window, "box2i", 16);
    for (const int32_t edge : {0, 0, picture.width - 1, picture.height - 1})
      out.put(edge);
  }
  out.attribute("lineOrder", "lineOrder", 1);
  out.put<uint8_t>(0); // from the top
  out.attribute("pixelAspectRatio", "float", 4);
  out.put(1.0f);
  out.attribute("screenWindowCenter", "v2f", 8);
  out.put(0.0f);
  out.put(0.0f);
  out.attribute("screenWindowWidth", "float", 4);
  out.put(1.0f);
  if (picture.frameRate.numerator > 0 && picture.frameRate.denominator > 0) {
    out.attribute("framesPerSecond", "rational", 8);
    out.put<int32_t>(picture.frameRate.numerator);
    out.put<uint32_t>(static_cast<uint32_t>(picture.frameRate.denominator));
  }
  for (const auto &[name, value] : picture.texts) {
    out.attribute(name, "string", static_cast<int32_t>(value.size()));
    out.raw(reinterpret_cast<const uint8_t *>(value.data()), value.size());
  }
  out.put<uint8_t>(0);
}

// Of each line the channels one after another, in their names' order.
void gatherLines(const PhExrPicture &picture, int first, int lines,
                 const std::vector<PhExrChannel> &channels,
                 std::vector<uint8_t> &out) {
  const auto width = static_cast<size_t>(picture.width);
  size_t point = 0;
  for (const PhExrChannel &channel : channels)
    point += sizeOf(channel);
  out.resize(width * static_cast<size_t>(lines) * point);
  uint8_t *to = out.data();
  for (int y = first; y < first + lines; ++y)
    for (const PhExrChannel &channel : channels) {
      const uint8_t *from =
          channel.first + static_cast<size_t>(y) * width * channel.stride;
      const size_t size = sizeOf(channel);
      for (size_t x = 0; x < width; ++x, from += channel.stride, to += size) {
        if (!channel.values) {
          std::memcpy(to, from, size);
          continue;
        }
        uint16_t which = 0;
        std::memcpy(&which, from, sizeof(which));
        std::memcpy(to, channel.values + which, sizeof(float));
      }
    }
}

// What the format has ZIP work on: the low bytes, then the high ones, each as
// its difference from the one before.
void prepare(const std::vector<uint8_t> &lines, std::vector<uint8_t> &out) {
  out.resize(lines.size());
  const size_t half = (lines.size() + 1) / 2;
  for (size_t i = 0; i < lines.size(); ++i)
    out[(i & 1 ? half : 0) + i / 2] = lines[i];
  for (size_t i = out.size() - 1; i > 0; --i)
    out[i] = static_cast<uint8_t>(out[i] - out[i - 1] + 128);
}
} // namespace

PhByteArray phEncodeExr(const PhExrPicture &picture) {
  if (!picture.halves || picture.width <= 0 || picture.height <= 0)
    return {};
  const std::vector<PhExrChannel> channels = channelsOf(picture);

  Bytes out;
  writeHeader(out, picture, channels);
  const int blocks = (picture.height + kBlockLines - 1) / kBlockLines;
  const size_t offsets = out.size();
  for (int i = 0; i < blocks; ++i)
    out.put<uint64_t>(0);

  std::vector<uint8_t> lines, prepared, packed;
  for (int i = 0; i < blocks; ++i) {
    const int first = i * kBlockLines;
    gatherLines(picture, first, std::min(kBlockLines, picture.height - first),
                channels, lines);
    prepare(lines, prepared);
    mz_ulong size = mz_compressBound(static_cast<mz_ulong>(prepared.size()));
    packed.resize(size);
    // Beyond this level the files are hardly smaller, and take much longer.
    if (mz_compress2(packed.data(), &size, prepared.data(),
                     static_cast<mz_ulong>(prepared.size()), 4) != MZ_OK)
      return {};
    out.set<uint64_t>(offsets + static_cast<size_t>(i) * 8, out.size());
    out.put<int32_t>(first);
    // A block that does not get smaller is kept as it was.
    const bool smaller = size < lines.size();
    out.put<int32_t>(static_cast<int32_t>(smaller ? size : lines.size()));
    out.raw(smaller ? packed.data() : lines.data(),
            smaller ? static_cast<size_t>(size) : lines.size());
  }
  return PhByteArray(out.all().data(), out.size());
}
