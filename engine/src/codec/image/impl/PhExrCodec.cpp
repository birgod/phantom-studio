#include "codec/image/impl/PhExrCodec.hpp"

#include "codec/image/impl/PhLightPixels.hpp"
#include "core/PhColorSpace.hpp"
#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "os/PhParallel.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openexr.h>

namespace {

// The file's bytes, and what the library had to say of them.
struct Source {
  const uint8_t *data = nullptr;
  size_t size = 0;
  std::mutex mutex; // the chunks are read by several threads
  std::string error;

  void fail(std::string_view message) {
    const std::lock_guard lock(mutex);
    if (error.empty()) // what came of it is no news
      error = message;
  }
};

int64_t readSource(exr_const_context_t, void *user, void *buffer, uint64_t size,
                   uint64_t offset, exr_stream_error_func_ptr_t) {
  const auto *source = static_cast<const Source *>(user);
  if (offset >= source->size)
    return 0;
  const uint64_t there = std::min<uint64_t>(size, source->size - offset);
  std::memcpy(buffer, source->data + offset, there);
  return static_cast<int64_t>(there);
}

int64_t sourceSize(exr_const_context_t, void *user) {
  return static_cast<int64_t>(static_cast<const Source *>(user)->size);
}

void keepError(exr_const_context_t file, exr_result_t code,
               const char *message) {
  void *user = nullptr;
  if (file && exr_get_user_data(file, &user) == EXR_ERR_SUCCESS && user)
    static_cast<Source *>(user)->fail(
        message ? message : exr_get_default_error_message(code));
}

class File {
public:
  explicit File(Source &source) {
    exr_context_initializer_t how = EXR_DEFAULT_CONTEXT_INITIALIZER;
    how.error_handler_fn = keepError;
    how.user_data = &source;
    how.read_fn = readSource;
    how.size_fn = sourceSize;
    if (exr_start_read(&_file, "picture", &how) != EXR_ERR_SUCCESS) {
      source.fail("it is not an OpenEXR file, or a damaged one");
      _file = nullptr;
    }
  }
  ~File() {
    if (_file)
      exr_finish(&_file);
  }
  File(const File &) = delete;
  File &operator=(const File &) = delete;

  exr_const_context_t get() const { return _file; }
  explicit operator bool() const { return _file != nullptr; }

private:
  exr_context_t _file = nullptr;
};

// Where in the file the picture is: the names of its red, green, blue and
// alpha, empty where there is none. Grey has its one channel as red.
struct Channels {
  int part = 0;
  std::array<std::string, 4> names;
  bool grey = false;
};

// How sure it is that a layer is the picture, surest first.
enum Kind { Rgb, Grey, SomeOfRgb, OnlyChannel, KindCount };

std::optional<Channels> channelsOf(const exr_attr_chlist_t &all, Kind kind) {
  std::vector<std::string> names;
  // The layers, each the start of its channels' names: "" (none) before those
  // that have one, in the file's order.
  std::vector<std::string> layers{""};
  for (int i = 0; i < all.num_channels; ++i) {
    names.emplace_back(all.entries[i].name.str,
                       static_cast<size_t>(all.entries[i].name.length));
    if (const size_t dot = names.back().rfind('.'); dot != std::string::npos)
      if (std::string layer = names.back().substr(0, dot + 1);
          std::ranges::find(layers, layer) == layers.end())
        layers.push_back(std::move(layer));
  }
  Channels found;
  if (kind == OnlyChannel) {
    if (names.size() != 1)
      return std::nullopt;
    found.names[0] = names.front();
    found.grey = true;
    return found;
  }
  for (const std::string &layer : layers) {
    const auto named = [&](std::string_view channel) {
      const auto it = std::ranges::find(names, layer + std::string(channel));
      return it == names.end() ? std::string() : *it;
    };
    found.names = {named("R"), named("G"), named("B"), named("A")};
    const auto there = std::count_if(found.names.begin(), found.names.end() - 1,
                                     [](const auto &n) { return !n.empty(); });
    if (kind == Rgb && there == 3)
      return found;
    if (kind == SomeOfRgb && there > 0)
      return found;
    // With its colour beside it as differences, the brightness alone would be
    // another picture.
    if (kind == Grey && !named("Y").empty() && named("RY").empty() &&
        named("BY").empty()) {
      found.names = {named("Y"), "", "", named("A")};
      found.grey = true;
      return found;
    }
  }
  return std::nullopt;
}

std::optional<Channels> findPicture(exr_const_context_t file) {
  int parts = 0;
  exr_get_count(file, &parts);
  for (int kind = Rgb; kind < KindCount; ++kind)
    for (int part = 0; part < parts; ++part) {
      exr_storage_t storage = EXR_STORAGE_UNKNOWN;
      const exr_attr_chlist_t *channels = nullptr;
      if (exr_get_storage(file, part, &storage) != EXR_ERR_SUCCESS ||
          (storage != EXR_STORAGE_SCANLINE && storage != EXR_STORAGE_TILED) ||
          exr_get_channels(file, part, &channels) != EXR_ERR_SUCCESS)
        continue;
      if (auto found = channelsOf(*channels, static_cast<Kind>(kind))) {
        found->part = part;
        return found;
      }
    }
  return std::nullopt;
}

// The pieces a part is compressed in: some lines each, or a tile.
struct Chunks {
  bool tiled = false;
  int width = 0, height = 0; // of one
  int across = 1, down = 0;
};

bool chunksOf(exr_const_context_t file, int part, int width, int height,
              Chunks &out) {
  exr_storage_t storage = EXR_STORAGE_UNKNOWN;
  if (exr_get_storage(file, part, &storage) != EXR_ERR_SUCCESS)
    return false;
  out.tiled = storage == EXR_STORAGE_TILED;
  if (out.tiled) {
    uint32_t w = 0, h = 0;
    exr_tile_level_mode_t levels;
    exr_tile_round_mode_t rounding;
    if (exr_get_tile_descriptor(file, part, &w, &h, &levels, &rounding) !=
            EXR_ERR_SUCCESS ||
        w == 0 || h == 0 || w > INT32_MAX || h > INT32_MAX)
      return false;
    out.width = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.across = (width - 1) / out.width + 1;
  } else {
    int32_t lines = 0;
    if (exr_get_scanlines_per_chunk(file, part, &lines) != EXR_ERR_SUCCESS ||
        lines <= 0)
      return false;
    out.width = width;
    out.height = lines;
  }
  out.down = (height - 1) / out.height + 1;
  return true;
}

// Reads the part's rows of chunks from `first` to before `last`.
bool readChunks(exr_const_context_t file, const Channels &picture,
                const Chunks &chunks, int top, int width, uint8_t *pixels,
                int first, int last) {
  constexpr int kPixel = 4 * sizeof(uint16_t);
  exr_decode_pipeline_t pipeline = EXR_DECODE_PIPELINE_INITIALIZER;
  bool begun = false, good = true;
  for (int i = first * chunks.across; good && i < last * chunks.across; ++i) {
    const int column = i % chunks.across, row = i / chunks.across;
    exr_chunk_info_t chunk;
    good = (chunks.tiled ? exr_read_tile_chunk_info(file, picture.part, column,
                                                    row, 0, 0, &chunk)
                         : exr_read_scanline_chunk_info(
                               file, picture.part, top + row * chunks.height,
                               &chunk)) == EXR_ERR_SUCCESS;
    if (!good)
      break;
    good = (begun ? exr_decoding_update(file, picture.part, &chunk, &pipeline)
                  : exr_decoding_initialize(file, picture.part, &chunk,
                                            &pipeline)) == EXR_ERR_SUCCESS;
    if (!good)
      break;
    uint8_t *const at =
        pixels + (static_cast<size_t>(row) * chunks.height * width +
                  static_cast<size_t>(column) * chunks.width) *
                     kPixel;
    for (int c = 0; c < pipeline.channel_count; ++c) {
      exr_coding_channel_info_t &channel = pipeline.channels[c];
      const auto name =
          std::ranges::find(picture.names, std::string(channel.channel_name));
      channel.decode_to_ptr = nullptr;
      if (name == picture.names.end())
        continue;
      channel.decode_to_ptr =
          at + (name - picture.names.begin()) * sizeof(uint16_t);
      channel.user_data_type = EXR_PIXEL_HALF;
      channel.user_bytes_per_element = sizeof(uint16_t);
      channel.user_pixel_stride = kPixel;
      channel.user_line_stride = width * kPixel;
    }
    if (!begun)
      good = exr_decoding_choose_default_routines(file, picture.part,
                                                  &pipeline) == EXR_ERR_SUCCESS;
    begun = true;
    good = good &&
           exr_decoding_run(file, picture.part, &pipeline) == EXR_ERR_SUCCESS;
  }
  exr_decoding_destroy(file, &pipeline);
  return good;
}

// A picture of so much, black: see-through where the file has an alpha.
PhByteArray blackPixels(int width, int height, bool alpha) {
  PhByteArray pixels(static_cast<size_t>(width) * height * 4 *
                     sizeof(uint16_t));
  pixels.fill(0);
  if (!alpha) {
    auto *halves = reinterpret_cast<uint16_t *>(pixels.data());
    for (size_t i = 3; i < pixels.size() / sizeof(uint16_t); i += 4)
      halves[i] = kPhHalfOne;
  }
  return pixels;
}

struct Window {
  int64_t left = 0, top = 0, width = 0, height = 0;

  explicit Window(const exr_attr_box2i_t &box)
      : left(box.min.x), top(box.min.y),
        width(static_cast<int64_t>(box.max.x) - box.min.x + 1),
        height(static_cast<int64_t>(box.max.y) - box.min.y + 1) {}
  bool fits() const { return phLightPictureFits(width, height); }
  bool operator==(const Window &) const = default;
};

// The pixels there are, `from`, in the frame they were made for, `to`.
PhByteArray framed(const PhByteArray &pixels, const Window &from,
                   const Window &to, bool alpha) {
  PhByteArray out = blackPixels(static_cast<int>(to.width),
                                static_cast<int>(to.height), alpha);
  constexpr int64_t kPixel = 4 * sizeof(uint16_t);
  const int64_t left = std::max(from.left, to.left);
  const int64_t right = std::min(from.left + from.width, to.left + to.width);
  const int64_t bottom = std::min(from.top + from.height, to.top + to.height);
  if (right > left)
    for (int64_t y = std::max(from.top, to.top); y < bottom; ++y)
      std::memcpy(out.data() +
                      ((y - to.top) * to.width + left - to.left) * kPixel,
                  pixels.data() +
                      ((y - from.top) * from.width + left - from.left) * kPixel,
                  static_cast<size_t>((right - left) * kPixel));
  return out;
}

bool read(Source &source, bool asStored, PhImageDecodeResult &out) {
  const File opened(source);
  if (!opened)
    return false;
  exr_const_context_t file = opened.get();
  const auto picture = findPicture(file);
  if (!picture) {
    source.fail("it has no layer that is a picture: red, green and blue, or "
                "a single channel (deep pictures, and colour kept as "
                "differences from the brightness, are not read)");
    return false;
  }

  const exr_attr_chlist_t *channels = nullptr;
  exr_attr_box2i_t dataBox{}, displayBox{};
  if (exr_get_channels(file, picture->part, &channels) != EXR_ERR_SUCCESS ||
      exr_get_data_window(file, picture->part, &dataBox) != EXR_ERR_SUCCESS ||
      exr_get_display_window(file, picture->part, &displayBox) !=
          EXR_ERR_SUCCESS)
    return false;
  for (int i = 0; i < channels->num_channels; ++i) {
    const auto &channel = channels->entries[i];
    if ((channel.x_sampling != 1 || channel.y_sampling != 1) &&
        std::ranges::find(picture->names, std::string(channel.name.str)) !=
            picture->names.end()) {
      source.fail("its colours are at less than the full size");
      return false;
    }
  }
  const Window data(dataBox), display(displayBox);
  if (!data.fits() || !display.fits()) {
    source.fail("it is too large");
    return false;
  }
  const int width = static_cast<int>(data.width);
  const int height = static_cast<int>(data.height);
  Chunks chunks;
  if (!chunksOf(file, picture->part, width, height, chunks))
    return false;
  // Each has its place in a table and a head of its own, 8 bytes both: no room
  // is made for what cannot be there.
  if (static_cast<uint64_t>(chunks.across) * chunks.down > source.size / 16) {
    source.fail("a part of it is missing");
    return false;
  }

  const bool alpha = !picture->names[3].empty();
  out.data = blackPixels(width, height, alpha);
  std::atomic<bool> good{true};
  uint8_t *const pixels = out.data.data();
  phParallelRows(std::max(width, chunks.width) *
                     std::min(chunks.height, height),
                 chunks.down, [&](int first, int last) {
                   if (!readChunks(file, *picture, chunks, dataBox.min.y, width,
                                   pixels, first, last))
                     good = false;
                 });
  if (!good) {
    source.fail("a part of it is missing or damaged");
    return false;
  }

  PhLightPixels light;
  light.grey = picture->grey;
  light.scaledByAlpha = alpha;
  exr_attr_chromaticities_t c{};
  if (!asStored &&
      exr_attr_get_chromaticities(file, picture->part, "chromaticities", &c) ==
          EXR_ERR_SUCCESS)
    light.setPrimaries({{c.red_x, c.red_y},
                        {c.green_x, c.green_y},
                        {c.blue_x, c.blue_y},
                        {c.white_x, c.white_y}});
  light.finish(reinterpret_cast<uint16_t *>(pixels), width, height);
  if (display != data)
    out.data = framed(out.data, data, display, alpha);

  out.width = static_cast<int>(display.width);
  out.height = static_cast<int>(display.height);
  out.channels = 4;
  out.format = PhPixelFormat::RGBA16F;
  out.colorSpace.transfer = PhColorTransfer::Linear;
  return true;
}

} // namespace

const std::vector<std::string> &PhExrCodec::extensions() const {
  static const std::vector<std::string> extensions = {"exr"};
  return extensions;
}

bool PhExrCodec::canDecode(const uint8_t *header, size_t headerSize,
                           const char *ext) const {
  constexpr uint8_t kMagic[] = {0x76, 0x2f, 0x31, 0x01};
  if (header && headerSize >= sizeof(kMagic) &&
      std::memcmp(header, kMagic, sizeof(kMagic)) == 0)
    return true;
  return ext && PhString::toLower(ext) == "exr";
}

bool PhExrCodec::decode(const uint8_t *data, size_t size,
                        PhImageDecodeResult &out,
                        const PhImageDecodeParams &params) const {
  Source source;
  source.data = data;
  source.size = size;
  if (read(source, phDecodeOption(params, "asStored", false), out))
    return true;
  PH_LOG_WARN("Cannot read an EXR picture: {}",
              source.error.empty() ? "it is damaged" : source.error);
  return false;
}

PH_REGISTRATION {
  PhType<PhExrCodec>("ExrCodec")
      .module("Codec")
      .constructor<>()
      .base<PhImageCodecInterface>();
}
