#include "impl/PhJpegCodec.hpp"
#include <PhByteArray.hpp>
#include <cctype>
#include <iostream>
#include <jpeglib.h>
#include <string>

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
  struct jpeg_error_mgr jerr;

  cinfo.err = jpeg_std_error(&jerr);
  jpeg_create_decompress(&cinfo);
  jpeg_mem_src(&cinfo, const_cast<unsigned char *>(data),
               static_cast<unsigned long>(size));

  if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
    jpeg_destroy_decompress(&cinfo);
    std::cerr << "PhJpegCodec: invalid JPEG header" << std::endl;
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
