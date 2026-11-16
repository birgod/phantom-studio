#include "codec/image/impl/PhJpegCodec.hpp"

#include <core/PhByteArray.hpp>
#include <reflection/PhReflection.hpp>

#include <cctype>
#include <csetjmp>
#include <cstdio> // jpeglib.h uses FILE and does not include it
#include <cstdlib>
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

} // namespace

bool PhJpegCodec::canDecode(const uint8_t *header, size_t headerSize,
                            const char *ext) const {
  if (header && headerSize >= 2 && header[0] == 0xFF && header[1] == 0xD8) {
    return true;
  }
  if (ext) {
    std::string e = ext;
    for (char &c : e) {
      c = static_cast<char>(tolower(c));
    }
    if (e == "jpg" || e == "jpeg") {
      return true;
    }
  }
  return false;
}

bool PhJpegCodec::decode(const uint8_t *data, size_t size,
                         PhImageDecodeResult &out,
                         const PhImageDecodeParams & /*params*/) const {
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

  jpeg_finish_decompress(&cinfo);
  jpeg_destroy_decompress(&cinfo);
  return true;
}

bool PhJpegCodec::canEncode(const char *ext) const {
  if (!ext) {
    return false;
  }
  std::string e = ext;
  for (char &c : e) {
    c = static_cast<char>(tolower(c));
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
      .base_class<PhImageCodecInterface>();
}
