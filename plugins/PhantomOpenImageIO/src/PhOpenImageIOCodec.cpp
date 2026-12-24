#include "PhOpenImageIOCodec.hpp"

#include <codec/PhCodecMeta.hpp>
#include <codec/image/impl/PhLightPixels.hpp>
#include <codec/image/impl/PhPictureOrientation.hpp>
#include <core/PhLog.hpp>
#include <core/PhString.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <OpenImageIO/filesystem.h>
#include <OpenImageIO/imageio.h>

namespace {

using namespace std::string_view_literals;

// The extension OpenImageIO knows the format of these bytes by, or null when
// they do not say. A TGA never does: it begins with its sizes.
const char *formatOf(const uint8_t *data, size_t size) {
  const std::string_view start(reinterpret_cast<const char *>(data),
                               data ? std::min<size_t>(size, 16) : 0);
  struct Known {
    std::string_view start;
    const char *extension;
  };
  static constexpr Known kKnown[] = {
      {"II*\0"sv, "tif"},
      {"MM\0*"sv, "tif"},
      {"II+\0"sv, "tif"}, // BigTIFF
      {"MM\0+"sv, "tif"},
      {"8BPS"sv, "psd"},
      {"GIF87a"sv, "gif"},
      {"GIF89a"sv, "gif"},
      {"DDS "sv, "dds"},
      {"\0\0\0\x0cjP  \r\n\x87\n"sv, "jp2"},
      {"\xff\x4f\xff\x51"sv, "j2k"},
      {"\x01\xda"sv, "sgi"},
      {"BM"sv, "bmp"},
  };
  for (const Known &known : kKnown)
    if (start.starts_with(known.start))
      return known.extension;
  if (start.starts_with("RIFF"sv) && start.substr(4).size() >= 8 &&
      start.substr(8, 4) == "WEBP"sv)
    return "webp";
  if (start.size() >= 3 && start[0] == 'P' &&
      "123456fF"sv.find(start[1]) != std::string_view::npos &&
      " \t\r\n"sv.find(start[2]) != std::string_view::npos)
    return start[1] == 'f' || start[1] == 'F' ? "pfm" : "ppm";
  return nullptr;
}

// What holds for every read. Damaged files ask for the impossible: refused
// before room is made for it.
void configure() {
  static std::once_flag once;
  std::call_once(once, [] {
    // Only the reader of the format asked for, not each in turn.
    OIIO::attribute("try_all_readers", 0);
    OIIO::attribute("limits:resolution", 32768);
    OIIO::attribute("limits:imagesize_MB", 4096);
  });
}

// Where in a pixel of the file the picture's channels are.
struct Channels {
  int colours = 0; // from the first: 1 (grey), 2 (red and green) or 3
  int alpha = -1;
  // How many from the first there are to read.
  int count() const { return std::max(colours, alpha + 1); }
};

Channels channelsOf(const OIIO::ImageSpec &spec) {
  Channels found;
  // By its name where the number is none (the GIF reader's).
  found.alpha = spec.alpha_channel >= 0 && spec.alpha_channel < spec.nchannels
                    ? spec.alpha_channel
                    : spec.channelindex("A");
  const int others = spec.nchannels - (found.alpha >= 0 ? 1 : 0);
  found.colours = std::clamp(others, 1, 3);
  if (found.alpha < found.colours) // the only channel, or among the colours
    found.alpha = -1;
  return found;
}

// Whether the reader leaves the colour scaled by the alpha though asked not to:
// a TIFF that is stored so. The others take it back out, or never have it.
bool scaledByAlpha(const OIIO::ImageInput &in, const OIIO::ImageSpec &spec,
                   const Channels &channels) {
  return channels.alpha >= 0 && std::strcmp(in.format_name(), "tiff") == 0 &&
         spec.get_int_attribute("oiio:UnassociatedAlpha") == 0;
}

template <typename T>
bool readChannels(OIIO::ImageInput &in, const OIIO::ImageSpec &spec,
                  const Channels &channels, OIIO::TypeDesc type,
                  std::vector<T> &pixels) {
  pixels.resize(static_cast<size_t>(spec.width) * spec.height *
                channels.count());
  return in.read_image(0, 0, 0, channels.count(), type, pixels.data());
}

// Linear light, as RGBA halves.
bool readLight(OIIO::ImageInput &in, const OIIO::ImageSpec &spec,
               const Channels &channels, PhImageDecodeResult &out) {
  std::vector<uint16_t> file;
  if (!readChannels(in, spec, channels, OIIO::TypeHalf, file))
    return false;
  const size_t count = static_cast<size_t>(spec.width) * spec.height;
  out.data.resize(count * 4 * sizeof(uint16_t));
  auto *const halves = reinterpret_cast<uint16_t *>(out.data.data());
  for (size_t i = 0; i < count; ++i) {
    const uint16_t *const from = file.data() + i * channels.count();
    uint16_t *const to = halves + i * 4;
    for (int c = 0; c < 3; ++c)
      to[c] = c < channels.colours ? from[c] : uint16_t{0};
    to[3] = channels.alpha >= 0 ? from[channels.alpha] : kPhHalfOne;
  }
  PhLightPixels light;
  light.grey = channels.colours == 1;
  light.scaledByAlpha = scaledByAlpha(in, spec, channels);
  light.finish(halves, spec.width, spec.height);
  out.channels = 4;
  out.format = PhPixelFormat::RGBA16F;
  out.colorSpace.transfer = PhColorTransfer::Linear;
  return true;
}

// A picture for display, 8 bits a channel: grey, RGB or RGBA.
bool readDisplay(OIIO::ImageInput &in, const OIIO::ImageSpec &spec,
                 const Channels &channels, PhImageDecodeResult &out) {
  std::vector<uint8_t> file;
  if (scaledByAlpha(in, spec, channels)) {
    // Taken back out before it is rounded to 8 bits, not after.
    std::vector<float> exact;
    if (!readChannels(in, spec, channels, OIIO::TypeFloat, exact))
      return false;
    file.resize(exact.size());
    const size_t step = static_cast<size_t>(channels.count());
    for (size_t i = 0; i < exact.size(); i += step) {
      const float alpha = exact[i + channels.alpha];
      for (size_t c = 0; c < step; ++c) {
        float value = exact[i + c];
        if (static_cast<int>(c) != channels.alpha && alpha > 0.0f)
          value /= alpha;
        file[i + c] = static_cast<uint8_t>(
            std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
      }
    }
  } else if (!readChannels(in, spec, channels, OIIO::TypeUInt8, file)) {
    return false;
  }

  const size_t count = static_cast<size_t>(spec.width) * spec.height;
  const size_t step = static_cast<size_t>(channels.count());
  int alphaAt = channels.alpha;
  // Most programs leave the fourth byte of a BMP's pixels unused, at zero:
  // taken for an alpha, nothing would be seen of the picture.
  if (alphaAt >= 0 && std::strcmp(in.format_name(), "bmp") == 0) {
    bool used = false;
    for (size_t i = 0; i < count && !used; ++i)
      used = file[i * step + alphaAt] != 0;
    if (!used)
      alphaAt = -1;
  }

  const bool grey = channels.colours == 1;
  out.channels = alphaAt >= 0 ? 4 : grey ? 1 : 3;
  out.data.resize(count * out.channels);
  uint8_t *to = out.data.data();
  for (size_t i = 0; i < count; ++i, to += out.channels) {
    const uint8_t *const from = file.data() + i * step;
    for (int c = 0; c < std::min(out.channels, 3); ++c)
      to[c] = grey ? from[0] : c < channels.colours ? from[c] : uint8_t{0};
    if (alphaAt >= 0)
      to[3] = from[alphaAt];
  }
  return true;
}

// Whole numbers of more than 8 bits, all of them kept: RGBA, 0 to 1.
bool readStored(OIIO::ImageInput &in, const OIIO::ImageSpec &spec,
                const Channels &channels, PhImageDecodeResult &out) {
  std::vector<float> file;
  if (!readChannels(in, spec, channels, OIIO::TypeFloat, file))
    return false;
  const bool scaled = scaledByAlpha(in, spec, channels);
  const size_t count = static_cast<size_t>(spec.width) * spec.height;
  out.data.resize(count * 4 * sizeof(float));
  auto *to = reinterpret_cast<float *>(out.data.data());
  for (size_t i = 0; i < count; ++i, to += 4) {
    const float *const from = file.data() + i * channels.count();
    const float alpha = channels.alpha >= 0 ? from[channels.alpha] : 1.0f;
    for (int c = 0; c < 3; ++c) {
      to[c] = channels.colours == 1  ? from[0]
              : c < channels.colours ? from[c]
                                     : 0.0f;
      if (scaled && alpha > 0.0f)
        to[c] /= alpha;
    }
    to[3] = alpha;
  }
  out.channels = 4;
  out.format = PhPixelFormat::RGBA32F;
  return true;
}

// Empty when it went well, else why not.
std::string read(const uint8_t *data, size_t size, bool turn, bool asStored,
                 PhImageDecodeResult &out) {
  configure();
  const char *format = formatOf(data, size);
  const std::string name = std::string("picture.") + (format ? format : "tga");
  const auto why = [&](std::string said) {
    while (!said.empty() && (said.back() == '\n' || said.back() == ' '))
      said.pop_back();
    if (!format)
      return std::string("it is damaged, or of no format that is read here");
    return said.empty() ? std::string("it is damaged") : said;
  };

  // Before `in`, which reads from it to its end.
  OIIO::Filesystem::IOMemReader memory(data, size);
  OIIO::Filesystem::IOProxy *proxy = &memory;
  OIIO::ImageSpec wishes;
  wishes.attribute("oiio:UnassociatedAlpha", 1);
  // Here as well as in the call: on its way to a reader that is given wishes,
  // the one in the call is lost, and a file of that name looked for.
  wishes.attribute("oiio:ioproxy", OIIO::TypeDesc::PTR, &proxy);
  const auto in = OIIO::ImageInput::open(name, &wishes, &memory);
  if (!in)
    return why(OIIO::geterror());

  const OIIO::ImageSpec spec = in->spec();
  if (spec.deep || spec.depth > 1 || spec.nchannels < 1)
    return "it is not a flat picture";
  if (!phLightPictureFits(spec.width, spec.height))
    return "it is too large";
  const Channels channels = channelsOf(spec);
  if (!(spec.format.is_floating_point() ? readLight(*in, spec, channels, out)
        : asStored && spec.format.basesize() > 1
            ? readStored(*in, spec, channels, out)
            : readDisplay(*in, spec, channels, out)))
    return why(in->geterror());
  out.width = spec.width;
  out.height = spec.height;
  if (turn)
    phOrientPicture(out, spec.get_int_attribute("Orientation", 1));
  return {};
}

} // namespace

const std::vector<std::string> &PhOpenImageIOCodec::extensions() const {
  static const std::vector<std::string> extensions = {
      "tif", "tiff", "psd", "psb", "tga", "bmp", "dib", "webp", "gif",
      "dds", "jp2",  "j2k", "ppm", "pgm", "pbm", "pnm", "pfm",  "sgi"};
  return extensions;
}

bool PhOpenImageIOCodec::canDecode(const uint8_t *header, size_t headerSize,
                                   const char *ext) const {
  return formatOf(header, headerSize) ||
         (ext && std::ranges::find(extensions(), PhString::toLower(ext)) !=
                     extensions().end());
}

bool PhOpenImageIOCodec::decode(const uint8_t *data, size_t size,
                                PhImageDecodeResult &out,
                                const PhImageDecodeParams &params) const {
  std::string why;
  try {
    why = read(data, size, phDecodeOption(params, "exifOrientation", true),
               phDecodeOption(params, "asStored", false), out);
  } catch (const std::exception &error) {
    why = error.what();
  }
  if (why.empty())
    return true;
  PH_LOG_WARN("Cannot read a picture: {}", why);
  return false;
}

PH_REGISTRATION {
  PhType<PhOpenImageIOCodec>("OpenImageIOCodec")
      .module("Codec")
      .constructor<>()
      .base<PhImageCodecInterface>()
      .typeMeta(PhMeta::Priority, -10);
}
