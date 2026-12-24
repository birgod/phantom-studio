#include "codec/image/impl/PhJpegCodec.hpp"

#include "core/PhString.hpp"
#include <core/PhByteArray.hpp>
#include <reflection/PhReflection.hpp>

#include <csetjmp>
#include <cstdio> // jpeglib.h uses FILE and does not include it
#include <cstdlib>
#include <cstring>
#include <string>

#include <jpeglib.h>

namespace {

// ⚠️ libjpeg's default error_exit calls exit(): one corrupt JPEG, from a file or
// from a camera, would end the whole process without a word. And its warnings
// go to stderr; a file that can still be read says nothing here.
struct ErrorManager {
  jpeg_error_mgr base;
  std::jmp_buf jump;
};

[[noreturn]] void errorExit(j_common_ptr info) {
  std::longjmp(reinterpret_cast<ErrorManager *>(info->err)->jump, 1);
}

void noOutput(j_common_ptr) {}

jpeg_error_mgr *setUp(ErrorManager &errors) {
  jpeg_error_mgr *base = jpeg_std_error(&errors.base);
  base->error_exit = errorExit;
  base->output_message = noOutput;
  return base;
}

// EXIF's Orientation (tag 0x0112 of IFD0): how the stored picture is to be
// turned to be seen as it was taken. 1 (as stored) when it does not say.
int exifOrientation(const jpeg_decompress_struct &info) {
  for (jpeg_saved_marker_ptr marker = info.marker_list; marker;
       marker = marker->next) {
    const uint8_t *d = marker->data;
    const size_t n = marker->data_length;
    if (marker->marker != JPEG_APP0 + 1 || n < 14 ||
        std::memcmp(d, "Exif\0\0", 6) != 0)
      continue;
    const uint8_t *tiff = d + 6;
    const size_t size = n - 6;
    const bool little = tiff[0] == 'I' && tiff[1] == 'I';
    if (!little && !(tiff[0] == 'M' && tiff[1] == 'M'))
      return 1;
    const auto u16 = [&](size_t at) -> uint32_t {
      return little ? tiff[at] | tiff[at + 1] << 8
                    : tiff[at] << 8 | tiff[at + 1];
    };
    const auto u32 = [&](size_t at) -> uint32_t {
      return little ? u16(at) | u16(at + 2) << 16 : u16(at) << 16 | u16(at + 2);
    };
    const size_t ifd = u32(4);
    if (ifd + 2 > size)
      return 1;
    const uint32_t entries = u16(ifd);
    for (uint32_t i = 0; i < entries; ++i) {
      const size_t at = ifd + 2 + size_t(i) * 12;
      if (at + 12 > size)
        return 1;
      if (u16(at) == 0x0112) {
        const uint32_t value = u16(at + 8);
        return value >= 1 && value <= 8 ? int(value) : 1;
      }
    }
    return 1;
  }
  return 1;
}

// The stored picture turned and mirrored as EXIF's orientation says.
void orient(PhImageDecodeResult &image, int orientation) {
  if (orientation <= 1)
    return;
  const int w = image.width, h = image.height, c = image.channels;
  const bool swaps = orientation >= 5;
  const int outW = swaps ? h : w, outH = swaps ? w : h;
  PhByteArray turned(image.data.size());
  for (int y = 0; y < outH; ++y)
    for (int x = 0; x < outW; ++x) {
      int sx = x, sy = y;
      switch (orientation) {
      case 2:
        sx = w - 1 - x;
        break; // mirrored
      case 3:
        sx = w - 1 - x;
        sy = h - 1 - y;
        break; // half a turn
      case 4:
        sy = h - 1 - y;
        break; // mirrored upside down
      case 5:
        sx = y;
        sy = x;
        break; // transposed
      case 6:
        sx = y;
        sy = h - 1 - x;
        break; // a quarter clockwise
      case 7:
        sx = w - 1 - y;
        sy = h - 1 - x;
        break; // transversed
      case 8:
        sx = w - 1 - y;
        sy = x;
        break; // a quarter anticlockwise
      default:
        break;
      }
      std::memcpy(turned.data() + (size_t(y) * outW + x) * c,
                  image.data.data() + (size_t(sy) * w + sx) * c, size_t(c));
    }
  image.data = std::move(turned);
  image.width = outW;
  image.height = outH;
}

} // namespace

const std::vector<std::string> &PhJpegCodec::extensions() const {
  static const std::vector<std::string> extensions = {"jpg", "jpeg"};
  return extensions;
}

bool PhJpegCodec::canDecode(const uint8_t *header, size_t headerSize,
                            const char *ext) const {
  if (header && headerSize >= 2 && header[0] == 0xFF && header[1] == 0xD8) {
    return true;
  }
  if (ext) {
    std::string e = ext;
    for (char &c : e) {
      c = PhString::toAsciiLower(c);
    }
    if (e == "jpg" || e == "jpeg") {
      return true;
    }
  }
  return false;
}

bool PhJpegCodec::decode(const uint8_t *data, size_t size,
                         PhImageDecodeResult &out,
                         const PhImageDecodeParams &params) const {
  struct jpeg_decompress_struct cinfo;
  ErrorManager errors;

  cinfo.err = setUp(errors);
  if (setjmp(errors.jump)) {
    jpeg_destroy_decompress(&cinfo);
    return false;
  }
  jpeg_create_decompress(&cinfo);
  jpeg_mem_src(&cinfo, const_cast<unsigned char *>(data),
               static_cast<unsigned long>(size));
  // A phone stores a picture as its sensor saw it and says in EXIF how to
  // turn it: read as stored, a photo taken upright lies on its side.
  // "exifOrientation" false keeps it as stored.
  const auto asked = params.find("exifOrientation");
  const bool turn = asked == params.end() || asked->second.toBool();
  if (turn)
    jpeg_save_markers(&cinfo, JPEG_APP0 + 1, 0xFFFF);

  if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
    jpeg_destroy_decompress(&cinfo);
    return false;
  }

  jpeg_start_decompress(&cinfo);

  out.width = static_cast<int>(cinfo.output_width);
  out.height = static_cast<int>(cinfo.output_height);
  out.channels = cinfo.output_components;

  size_t rowStride = static_cast<size_t>(out.width) * out.channels;
  out.data.resize(static_cast<size_t>(out.height) * rowStride);

  while (cinfo.output_scanline < cinfo.output_height) {
    uint8_t *rowPtr = out.data.data() + cinfo.output_scanline * rowStride;
    jpeg_read_scanlines(&cinfo, &rowPtr, 1);
  }

  const int orientation = turn ? exifOrientation(cinfo) : 1;
  jpeg_finish_decompress(&cinfo);
  jpeg_destroy_decompress(&cinfo);
  orient(out, orientation);
  return true;
}

bool PhJpegCodec::canEncode(const char *ext) const {
  if (!ext) {
    return false;
  }
  std::string e = ext;
  for (char &c : e) {
    c = PhString::toAsciiLower(c);
  }
  return e == "jpg" || e == "jpeg";
}

bool PhJpegCodec::encode(const PhImageEncodeInput &in, PhByteArray &out,
                         const PhImageEncodeParams &params) const {
  if (!in.data || in.width <= 0 || in.height <= 0) {
    return false;
  }

  J_COLOR_SPACE colorSpace;
  if (in.channels == 1) {
    colorSpace = JCS_GRAYSCALE;
  } else if (in.channels == 3) {
    colorSpace = JCS_RGB;
  } else {
    return false; // JPEG has no alpha channel.
  }

  int quality = 90;
  if (auto it = params.find("quality"); it != params.end()) {
    quality = static_cast<int>(it->second.toInt64());
  }
  quality = quality < 1 ? 1 : (quality > 100 ? 100 : quality);

  struct jpeg_compress_struct cinfo;
  ErrorManager errors;
  unsigned char *buffer = nullptr;
  unsigned long bufferSize = 0;

  cinfo.err = setUp(errors);
  if (setjmp(errors.jump)) {
    jpeg_destroy_compress(&cinfo);
    if (buffer) {
      free(buffer);
    }
    return false;
  }
  jpeg_create_compress(&cinfo);
  jpeg_mem_dest(&cinfo, &buffer, &bufferSize);

  cinfo.image_width = static_cast<JDIMENSION>(in.width);
  cinfo.image_height = static_cast<JDIMENSION>(in.height);
  cinfo.input_components = in.channels;
  cinfo.in_color_space = colorSpace;
  jpeg_set_defaults(&cinfo);
  jpeg_set_quality(&cinfo, quality, TRUE);
  jpeg_start_compress(&cinfo, TRUE);

  const size_t rowStride = static_cast<size_t>(in.width) * in.channels;
  while (cinfo.next_scanline < cinfo.image_height) {
    JSAMPROW rowPtr = const_cast<JSAMPROW>(
        in.data + static_cast<size_t>(cinfo.next_scanline) * rowStride);
    jpeg_write_scanlines(&cinfo, &rowPtr, 1);
  }

  jpeg_finish_compress(&cinfo);
  out.clear();
  if (buffer && bufferSize > 0) {
    out.append(buffer, bufferSize);
  }
  if (buffer) {
    free(buffer);
  }
  jpeg_destroy_compress(&cinfo);
  return true;
}

PH_REGISTRATION {
  PhType<PhJpegCodec>("JpegCodec")
      .module("Codec")
      .constructor<>()
      .base<PhImageCodecInterface>();
}
