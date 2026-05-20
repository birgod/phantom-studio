#include "impl/PhPngCodec.hpp"
#include <PhByteArray.hpp>
#include <cctype>
#include <cstring>
#include <iostream>
#include <png.h>
#include <string>
#include <vector>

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

} // namespace

bool PhPngCodec::canDecode(const uint8_t *header, size_t headerSize,
                           const char *ext) const {
  if (header && headerSize >= 4 && header[0] == 0x89 && header[1] == 0x50 &&
      header[2] == 0x4E && header[3] == 0x47) {
    return true;
  }
  if (ext) {
    std::string e = ext;
    for (char &c : e) {
      c = static_cast<char>(tolower(c));
    }
    if (e == "png") {
      return true;
    }
  }
  return false;
}

bool PhPngCodec::decode(const uint8_t *data, size_t size,
                        PhImageDecodeResult &out,
                        const PhImageDecodeParams & /*params*/) const {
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

  if (bitDepth == 16) {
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
    std::cerr << "PhPngCodec: unsupported color type" << std::endl;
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
  return true;
}
