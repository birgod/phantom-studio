#include "codec/image/impl/PhPngCodec.hpp"

#include "core/PhString.hpp"
#include <core/PhByteArray.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <png.h>

namespace {

struct PngMemoryReader {
  const uint8_t *data;
  size_t size;
  size_t offset;
};

void pngReadFromMemory(png_structp png, png_bytep outBytes,
                       png_size_t byteCountToRead) {
  auto *reader = static_cast<PngMemoryReader *>(png_get_io_ptr(png));
  if (reader->offset + byteCountToRead > reader->size) {
    png_error(png, "Read past end of memory buffer");
  }
  memcpy(outBytes, reader->data + reader->offset, byteCountToRead);
  reader->offset += byteCountToRead;
}

void pngWriteToMemory(png_structp png, png_bytep data, png_size_t length) {
  auto *out = static_cast<PhByteArray *>(png_get_io_ptr(png));
  out->append(static_cast<const uint8_t *>(data), length);
}

void pngFlushMemory(png_structp) {}

// 16 bits a channel, as this machine has them, for RGBA32F.
void widen(PhImageDecodeResult &out) {
  const size_t channels = static_cast<size_t>(out.channels);
  const size_t count = static_cast<size_t>(out.width) * out.height;
  PhByteArray wide(count * 4 * sizeof(float));
  const uint8_t *from = out.data.data();
  uint8_t *to = wide.data();
  for (size_t i = 0; i < count;
       ++i, from += channels * sizeof(uint16_t), to += 4 * sizeof(float)) {
    uint16_t file[4]{};
    memcpy(file, from, channels * sizeof(uint16_t));
    float pixel[4];
    for (size_t c = 0; c < 3; ++c)
      pixel[c] = file[channels == 1 ? 0 : c] / 65535.0f;
    pixel[3] = channels == 4 ? file[3] / 65535.0f : 1.0f;
    memcpy(to, pixel, sizeof(pixel));
  }
  out.data = std::move(wide);
  out.channels = 4;
  out.format = PhPixelFormat::RGBA32F;
}

} // namespace

const std::vector<std::string> &PhPngCodec::extensions() const {
  static const std::vector<std::string> extensions = {"png"};
  return extensions;
}

bool PhPngCodec::canDecode(const uint8_t *header, size_t headerSize,
                           const char *ext) const {
  if (header && headerSize >= 4 && header[0] == 0x89 && header[1] == 0x50 &&
      header[2] == 0x4E && header[3] == 0x47) {
    return true;
  }
  if (ext) {
    std::string e = ext;
    for (char &c : e) {
      c = PhString::toAsciiLower(c);
    }
    if (e == "png") {
      return true;
    }
  }
  return false;
}

bool PhPngCodec::decode(const uint8_t *data, size_t size,
                        PhImageDecodeResult &out,
                        const PhImageDecodeParams &params) const {
  const bool asStored = phDecodeOption(params, "asStored", false);
  png_structp png =
      png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (!png) {
    return false;
  }

  png_infop info = png_create_info_struct(png);
  if (!info) {
    png_destroy_read_struct(&png, nullptr, nullptr);
    return false;
  }

  if (setjmp(png_jmpbuf(png))) {
    png_destroy_read_struct(&png, &info, nullptr);
    return false;
  }

  PngMemoryReader reader{data, size, 0};
  png_set_read_fn(png, &reader, pngReadFromMemory);
  png_read_info(png, info);

  out.width = static_cast<int>(png_get_image_width(png, info));
  out.height = static_cast<int>(png_get_image_height(png, info));
  png_byte colorType = png_get_color_type(png, info);
  png_byte bitDepth = png_get_bit_depth(png, info);

  const bool fine = bitDepth == 16 && asStored;
  if (fine) {
    if constexpr (std::endian::native == std::endian::little)
      png_set_swap(png);
  } else if (bitDepth == 16) {
    png_set_strip_16(png);
  }
  if (colorType == PNG_COLOR_TYPE_PALETTE) {
    png_set_palette_to_rgb(png);
  }
  if (colorType == PNG_COLOR_TYPE_GRAY && bitDepth < 8) {
    png_set_expand_gray_1_2_4_to_8(png);
  }
  if (png_get_valid(png, info, PNG_INFO_tRNS)) {
    png_set_tRNS_to_alpha(png);
  }
  // Grey that can be seen through: a picture has one, three or four channels.
  if (colorType == PNG_COLOR_TYPE_GRAY_ALPHA ||
      (colorType == PNG_COLOR_TYPE_GRAY &&
       png_get_valid(png, info, PNG_INFO_tRNS))) {
    png_set_gray_to_rgb(png);
  }

  png_read_update_info(png, info);

  colorType = png_get_color_type(png, info);
  switch (colorType) {
  case PNG_COLOR_TYPE_GRAY:
    out.channels = 1;
    break;
  case PNG_COLOR_TYPE_RGB:
    out.channels = 3;
    break;
  case PNG_COLOR_TYPE_RGBA:
    out.channels = 4;
    break;
  default:
    png_destroy_read_struct(&png, &info, nullptr);
    return false;
  }

  size_t rowBytes = png_get_rowbytes(png, info);
  out.data.resize(rowBytes * static_cast<size_t>(out.height));

  std::vector<png_bytep> rowPointers(static_cast<size_t>(out.height));
  for (int y = 0; y < out.height; ++y) {
    rowPointers[static_cast<size_t>(y)] =
        out.data.data() + static_cast<size_t>(y) * rowBytes;
  }

  png_read_image(png, rowPointers.data());
  png_destroy_read_struct(&png, &info, nullptr);
  if (fine)
    widen(out);
  return true;
}

bool PhPngCodec::canEncode(const char *ext) const {
  if (!ext) {
    return false;
  }
  std::string e = ext;
  for (char &c : e) {
    c = PhString::toAsciiLower(c);
  }
  return e == "png";
}

bool PhPngCodec::encode(const PhImageEncodeInput &in, PhByteArray &out,
                        const PhImageEncodeParams &params) const {
  if (!in.data || in.width <= 0 || in.height <= 0) {
    return false;
  }

  int colorType = 0;
  switch (in.channels) {
  case 1:
    colorType = PNG_COLOR_TYPE_GRAY;
    break;
  case 3:
    colorType = PNG_COLOR_TYPE_RGB;
    break;
  case 4:
    colorType = PNG_COLOR_TYPE_RGBA;
    break;
  default:
    return false;
  }

  png_structp png =
      png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (!png) {
    return false;
  }
  png_infop info = png_create_info_struct(png);
  if (!info) {
    png_destroy_write_struct(&png, nullptr);
    return false;
  }

  if (setjmp(png_jmpbuf(png))) {
    png_destroy_write_struct(&png, &info);
    return false;
  }

  out.clear();
  png_set_write_fn(png, &out, pngWriteToMemory, pngFlushMemory);
  png_set_IHDR(png, info, static_cast<png_uint_32>(in.width),
               static_cast<png_uint_32>(in.height), 8, colorType,
               PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
               PNG_FILTER_TYPE_DEFAULT);
  // "compression": 0 (none) to 9 (smallest). A low one is for whoever writes
  // many a second, and does not try every filter on every row either.
  if (const auto it = params.find("compression"); it != params.end()) {
    const auto level =
        static_cast<int>(std::clamp<int64_t>(it->second.toInt64(), 0, 9));
    png_set_compression_level(png, level);
    if (level <= 2)
      png_set_filter(png, PNG_FILTER_TYPE_BASE, PNG_FILTER_SUB);
  }
  png_write_info(png, info);

  const size_t rowBytes = static_cast<size_t>(in.width) * in.channels;
  std::vector<png_bytep> rowPointers(static_cast<size_t>(in.height));
  for (int y = 0; y < in.height; ++y) {
    rowPointers[static_cast<size_t>(y)] =
        const_cast<png_bytep>(in.data + static_cast<size_t>(y) * rowBytes);
  }
  png_write_image(png, rowPointers.data());
  png_write_end(png, nullptr);
  png_destroy_write_struct(&png, &info);
  return true;
}

PH_REGISTRATION {
  PhType<PhPngCodec>("PngCodec")
      .module("Codec")
      .constructor<>()
      .base<PhImageCodecInterface>();
}
