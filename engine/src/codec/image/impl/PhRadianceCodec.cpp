#include "codec/image/impl/PhRadianceCodec.hpp"

#include "codec/image/impl/PhLightPixels.hpp"
#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "math/PhHalf.hpp"
#include "os/PhParallel.hpp"
#include "reflection/PhReflection.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

class Reader {
public:
  Reader(const uint8_t *data, size_t size) : _at(data), _end(data + size) {}

  size_t left() const { return static_cast<size_t>(_end - _at); }
  const uint8_t *at() const { return _at; }
  void skip(size_t bytes) { _at += bytes; }
  uint8_t byte() { return *_at++; } // with one left

  // To the end of the line, which is taken off; none without one.
  std::optional<std::string> line() {
    const auto *end =
        left() ? static_cast<const uint8_t *>(std::memchr(_at, '\n', left()))
               : nullptr;
    if (!end)
      return std::nullopt;
    std::string text(_at, end);
    _at = end + 1;
    if (text.ends_with('\r'))
      text.pop_back();
    return text;
  }

private:
  const uint8_t *_at;
  const uint8_t *_end;
};

struct Header {
  bool xyz = false;
  std::optional<PhHdrMasteringPrimaries> primaries;
  int width = 0, height = 0;
  bool bottomFirst = false, rightFirst = false;
};

// An empty string, or why not.
std::string readHeader(Reader &in, Header &out) {
  auto line = in.line();
  if (!line || !line->starts_with("#?"))
    return "it is not a Radiance picture";
  while ((line = in.line()) && !line->empty()) {
    if (line->starts_with("FORMAT=")) {
      out.xyz = line->find("xyze") != std::string::npos;
      if (!out.xyz && line->find("rgbe") == std::string::npos)
        return "its pixels are of a kind that is not known";
    } else if (line->starts_with("PRIMARIES=")) {
      PhHdrMasteringPrimaries p{};
      if (std::sscanf(line->c_str() + 10, "%lf %lf %lf %lf %lf %lf %lf %lf",
                      &p.red.x, &p.red.y, &p.green.x, &p.green.y, &p.blue.x,
                      &p.blue.y, &p.white.x, &p.white.y) == 8)
        out.primaries = p;
    }
  }
  line = line ? in.line() : line;
  char ySign = 0, xSign = 0;
  if (!line || std::sscanf(line->c_str(), "%cY %d %cX %d", &ySign, &out.height,
                           &xSign, &out.width) != 4)
    return "it does not say how large it is, or is lying on its side";
  if (!phLightPictureFits(out.width, out.height))
    return "it is too large";
  out.bottomFirst = ySign == '+';
  out.rightFirst = xSign == '-';
  return {};
}

// One line as each of the four bytes by itself, in runs.
bool readRuns(Reader &in, int width, uint8_t *rgbe) {
  for (int c = 0; c < 4; ++c)
    for (int x = 0; x < width;) {
      if (in.left() < 2)
        return false;
      int count = in.byte();
      const bool run = count > 128;
      count = run ? count - 128 : count;
      if (count == 0 || count > width - x ||
          (!run && in.left() < static_cast<size_t>(count)))
        return false;
      const uint8_t same = run ? in.byte() : 0;
      for (int i = 0; i < count; ++i, ++x)
        rgbe[x * 4 + c] = run ? same : in.byte();
    }
  return true;
}

// One line as whole pixels, some said to be the one before so many times over.
bool readPixels(Reader &in, int width, uint8_t *rgbe) {
  int shift = 0;
  for (int x = 0; x < width;) {
    if (in.left() < 4)
      return false;
    const uint8_t *pixel = in.at();
    in.skip(4);
    if (pixel[0] != 1 || pixel[1] != 1 || pixel[2] != 1) {
      std::memcpy(rgbe + x++ * 4, pixel, 4);
      shift = 0;
      continue;
    }
    if (x == 0 || shift > 16)
      return false;
    const int64_t count = static_cast<int64_t>(pixel[3]) << shift;
    if (count > width - x)
      return false;
    for (int64_t i = 0; i < count; ++i, ++x)
      std::memcpy(rgbe + x * 4, rgbe + (x - 1) * 4, 4);
    shift += 8;
  }
  return true;
}

bool readLine(Reader &in, int width, uint8_t *rgbe) {
  if (width >= 8 && width < 32768 && in.left() >= 4) {
    const uint8_t *start = in.at();
    if (start[0] == 2 && start[1] == 2 && start[2] < 128) {
      in.skip(4);
      return (start[2] << 8 | start[3]) == width && readRuns(in, width, rgbe);
    }
  }
  return readPixels(in, width, rgbe);
}

// An empty string, or why not.
std::string read(Reader in, bool asStored, PhImageDecodeResult &out) {
  Header header;
  if (std::string why = readHeader(in, header); !why.empty())
    return why;
  const int width = header.width, height = header.height;
  // A line is two bytes for each of its four parts and every 127 pixels at the
  // least, or four in all: no room is made for what cannot be there.
  if (in.left() / 4 < static_cast<size_t>(height))
    return "a part of it is missing";
  std::vector<uint8_t> rgbe(static_cast<size_t>(width) * height * 4);
  for (int y = 0; y < height; ++y)
    if (!readLine(in, width, rgbe.data() + static_cast<size_t>(y) * width * 4))
      return "a part of it is missing or damaged";

  out.data.resize(rgbe.size() * sizeof(uint16_t));
  auto *halves = reinterpret_cast<uint16_t *>(out.data.data());
  phParallelRows(width, height, [&](int first, int last) {
    for (int y = first; y < last; ++y) {
      const uint8_t *from = rgbe.data() + static_cast<size_t>(y) * width * 4;
      uint16_t *to = halves + static_cast<size_t>(
                                  header.bottomFirst ? height - 1 - y : y) *
                                  width * 4;
      for (int x = 0; x < width; ++x, from += 4) {
        uint16_t *p = to + (header.rightFirst ? width - 1 - x : x) * 4;
        // Three numbers with one exponent, which is 0 for black.
        const float scale = from[3] ? std::ldexp(1.0f, from[3] - 136) : 0.0f;
        for (int c = 0; c < 3; ++c)
          p[c] = phFloatToHalf(from[c] * scale);
        p[3] = kPhHalfOne;
      }
    }
  });

  PhLightPixels light;
  if (asStored) {
    // Whoever asked knows what they are.
  } else if (header.xyz) { // of equal energy at white
    light.setPrimaries({{1, 0}, {0, 1}, {0, 0}, {1.0 / 3, 1.0 / 3}});
  } else if (header.primaries) {
    light.setPrimaries(*header.primaries);
  }
  light.finish(halves, width, height);

  out.width = width;
  out.height = height;
  out.channels = 4;
  out.format = PhPixelFormat::RGBA16F;
  out.colorSpace.transfer = PhColorTransfer::Linear;
  return {};
}

} // namespace

const std::vector<std::string> &PhRadianceCodec::extensions() const {
  static const std::vector<std::string> extensions = {"hdr", "pic"};
  return extensions;
}

bool PhRadianceCodec::canDecode(const uint8_t *header, size_t headerSize,
                                const char *ext) const {
  const std::string_view start(reinterpret_cast<const char *>(header),
                               header ? headerSize : 0);
  if (start.starts_with("#?RADIANCE") || start.starts_with("#?RGBE"))
    return true;
  const std::string extension = ext ? PhString::toLower(ext) : std::string();
  return extension == "hdr" || extension == "pic";
}

bool PhRadianceCodec::decode(const uint8_t *data, size_t size,
                             PhImageDecodeResult &out,
                             const PhImageDecodeParams &params) const {
  const std::string why =
      read(Reader(data, size), phDecodeOption(params, "asStored", false), out);
  if (why.empty())
    return true;
  PH_LOG_WARN("Cannot read a Radiance picture: {}", why);
  return false;
}

PH_REGISTRATION {
  PhType<PhRadianceCodec>("RadianceCodec")
      .module("Codec")
      .constructor<>()
      .base<PhImageCodecInterface>();
}
