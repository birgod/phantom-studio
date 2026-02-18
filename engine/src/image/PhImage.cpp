#include "PhImage.hpp"
#include "PhByteArray.hpp"
#include "PhReflection.hpp"
#include <cstdio>
#include <cstring>
#include <iostream>
#include <jpeglib.h>
#include <png.h>
#include <vector>

namespace {

// Helper function to detect image format from file extension
enum class ImageType { JPEG, PNG, Unknown };

ImageType detectImageType(const char *filepath) {
  if (!filepath)
    return ImageType::Unknown;

  const char *ext = strrchr(filepath, '.');
  if (!ext)
    return ImageType::Unknown;

  // Convert to lowercase for comparison
  std::string extension = ext + 1;
  for (char &c : extension) {
    c = tolower(c);
  }

  if (extension == "jpg" || extension == "jpeg")
    return ImageType::JPEG;
  if (extension == "png")
    return ImageType::PNG;

  return ImageType::Unknown;
}

// Helper function to detect image format from memory signature
ImageType detectImageTypeFromMemory(const uint8_t *data, size_t size) {
  if (!data || size < 8)
    return ImageType::Unknown;

  // Check PNG signature
  if (data[0] == 0x89 && data[1] == 0x50 && data[2] == 0x4E && data[3] == 0x47)
    return ImageType::PNG;

  // Check JPEG signature
  if (data[0] == 0xFF && data[1] == 0xD8)
    return ImageType::JPEG;

  return ImageType::Unknown;
}

// Load JPEG from file
bool loadJPEG(const char *filepath, PhByteArray &outData, int &outWidth,
              int &outHeight, int &outChannels) {
  FILE *file = fopen(filepath, "rb");
  if (!file) {
    std::cerr << "Error: Failed to open JPEG file: " << filepath << std::endl;
    return false;
  }

  struct jpeg_decompress_struct cinfo;
  struct jpeg_error_mgr jerr;

  cinfo.err = jpeg_std_error(&jerr);
  jpeg_create_decompress(&cinfo);
  jpeg_stdio_src(&cinfo, file);

  jpeg_read_header(&cinfo, TRUE);
  jpeg_start_decompress(&cinfo);

  outWidth = cinfo.output_width;
  outHeight = cinfo.output_height;
  outChannels = cinfo.output_components;

  size_t rowStride = outWidth * outChannels;
  std::vector<uint8_t> buffer(outHeight * rowStride);

  while (cinfo.output_scanline < cinfo.output_height) {
    uint8_t *rowPtr = buffer.data() + cinfo.output_scanline * rowStride;
    jpeg_read_scanlines(&cinfo, &rowPtr, 1);
  }

  jpeg_finish_decompress(&cinfo);
  jpeg_destroy_decompress(&cinfo);
  fclose(file);

  outData = PhByteArray(buffer.data(), buffer.size());
  return true;
}

// Load PNG from file
bool loadPNG(const char *filepath, PhByteArray &outData, int &outWidth,
             int &outHeight, int &outChannels) {
  FILE *file = fopen(filepath, "rb");
  if (!file) {
    std::cerr << "Error: Failed to open PNG file: " << filepath << std::endl;
    return false;
  }

  png_structp png =
      png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (!png) {
    fclose(file);
    return false;
  }

  png_infop info = png_create_info_struct(png);
  if (!info) {
    png_destroy_read_struct(&png, nullptr, nullptr);
    fclose(file);
    return false;
  }

  if (setjmp(png_jmpbuf(png))) {
    png_destroy_read_struct(&png, &info, nullptr);
    fclose(file);
    return false;
  }

  png_init_io(png, file);
  png_read_info(png, info);

  outWidth = png_get_image_width(png, info);
  outHeight = png_get_image_height(png, info);
  png_byte colorType = png_get_color_type(png, info);
  png_byte bitDepth = png_get_bit_depth(png, info);

  // Convert to 8-bit
  if (bitDepth == 16)
    png_set_strip_16(png);

  // Convert palette to RGB
  if (colorType == PNG_COLOR_TYPE_PALETTE)
    png_set_palette_to_rgb(png);

  // Convert grayscale < 8-bit to 8-bit
  if (colorType == PNG_COLOR_TYPE_GRAY && bitDepth < 8)
    png_set_expand_gray_1_2_4_to_8(png);

  // Add alpha channel if needed
  if (png_get_valid(png, info, PNG_INFO_tRNS))
    png_set_tRNS_to_alpha(png);

  png_read_update_info(png, info);

  // Determine channels
  colorType = png_get_color_type(png, info);
  switch (colorType) {
  case PNG_COLOR_TYPE_GRAY:
    outChannels = 1;
    break;
  case PNG_COLOR_TYPE_RGB:
    outChannels = 3;
    break;
  case PNG_COLOR_TYPE_RGBA:
    outChannels = 4;
    break;
  default:
    png_destroy_read_struct(&png, &info, nullptr);
    fclose(file);
    return false;
  }

  size_t rowBytes = png_get_rowbytes(png, info);
  std::vector<uint8_t> buffer(rowBytes * outHeight);
  std::vector<png_bytep> rowPointers(outHeight);

  for (int y = 0; y < outHeight; ++y) {
    rowPointers[y] = buffer.data() + y * rowBytes;
  }

  png_read_image(png, rowPointers.data());
  png_destroy_read_struct(&png, &info, nullptr);
  fclose(file);

  outData = PhByteArray(buffer.data(), buffer.size());
  return true;
}

// Load JPEG from memory
bool loadJPEGFromMemory(const uint8_t *data, size_t size, PhByteArray &outData,
                        int &outWidth, int &outHeight, int &outChannels) {
  struct jpeg_decompress_struct cinfo;
  struct jpeg_error_mgr jerr;

  cinfo.err = jpeg_std_error(&jerr);
  jpeg_create_decompress(&cinfo);
  jpeg_mem_src(&cinfo, const_cast<unsigned char *>(data), size);

  jpeg_read_header(&cinfo, TRUE);
  jpeg_start_decompress(&cinfo);

  outWidth = cinfo.output_width;
  outHeight = cinfo.output_height;
  outChannels = cinfo.output_components;

  size_t rowStride = outWidth * outChannels;
  std::vector<uint8_t> buffer(outHeight * rowStride);

  while (cinfo.output_scanline < cinfo.output_height) {
    uint8_t *rowPtr = buffer.data() + cinfo.output_scanline * rowStride;
    jpeg_read_scanlines(&cinfo, &rowPtr, 1);
  }

  jpeg_finish_decompress(&cinfo);
  jpeg_destroy_decompress(&cinfo);

  outData = PhByteArray(buffer.data(), buffer.size());
  return true;
}

// Custom PNG read function for memory
struct PngMemoryReader {
  const uint8_t *data;
  size_t size;
  size_t offset;
};

static void pngReadFromMemory(png_structp png, png_bytep outBytes,
                               png_size_t byteCountToRead) {
  PngMemoryReader *reader = static_cast<PngMemoryReader *>(png_get_io_ptr(png));
  if (reader->offset + byteCountToRead > reader->size) {
    png_error(png, "Read past end of memory buffer");
  }
  memcpy(outBytes, reader->data + reader->offset, byteCountToRead);
  reader->offset += byteCountToRead;
}

// Load PNG from memory
bool loadPNGFromMemory(const uint8_t *data, size_t size, PhByteArray &outData,
                       int &outWidth, int &outHeight, int &outChannels) {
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

  outWidth = png_get_image_width(png, info);
  outHeight = png_get_image_height(png, info);
  png_byte colorType = png_get_color_type(png, info);
  png_byte bitDepth = png_get_bit_depth(png, info);

  // Convert to 8-bit
  if (bitDepth == 16)
    png_set_strip_16(png);

  // Convert palette to RGB
  if (colorType == PNG_COLOR_TYPE_PALETTE)
    png_set_palette_to_rgb(png);

  // Convert grayscale < 8-bit to 8-bit
  if (colorType == PNG_COLOR_TYPE_GRAY && bitDepth < 8)
    png_set_expand_gray_1_2_4_to_8(png);

  // Add alpha channel if needed
  if (png_get_valid(png, info, PNG_INFO_tRNS))
    png_set_tRNS_to_alpha(png);

  png_read_update_info(png, info);

  // Determine channels
  colorType = png_get_color_type(png, info);
  switch (colorType) {
  case PNG_COLOR_TYPE_GRAY:
    outChannels = 1;
    break;
  case PNG_COLOR_TYPE_RGB:
    outChannels = 3;
    break;
  case PNG_COLOR_TYPE_RGBA:
    outChannels = 4;
    break;
  default:
    png_destroy_read_struct(&png, &info, nullptr);
    return false;
  }

  size_t rowBytes = png_get_rowbytes(png, info);
  std::vector<uint8_t> buffer(rowBytes * outHeight);
  std::vector<png_bytep> rowPointers(outHeight);

  for (int y = 0; y < outHeight; ++y) {
    rowPointers[y] = buffer.data() + y * rowBytes;
  }

  png_read_image(png, rowPointers.data());
  png_destroy_read_struct(&png, &info, nullptr);

  outData = PhByteArray(buffer.data(), buffer.size());
  return true;
}

} // namespace

struct PhImage::Impl {
  PhByteArray pixelData;
  int width = 0;
  int height = 0;
  Format format = Format::Unknown;
};

PhImage::PhImage() : PhObject(), _impl(std::make_unique<Impl>()) {}

PhImage::PhImage(int width, int height, Format format)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  if (width <= 0 || height <= 0 || format == Format::Unknown) {
    return;
  }

  _impl->width = width;
  _impl->height = height;
  _impl->format = format;

  size_t size = width * height * static_cast<int>(format);
  _impl->pixelData.resize(size);
  _impl->pixelData.fill(0);
}

PhImage::PhImage(const char *filepath)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  load(filepath);
}

PhImage::PhImage(const uint8_t *data, size_t size)
    : PhObject(), _impl(std::make_unique<Impl>()) {
  load(data, size);
}

PhImage::~PhImage() = default;
PhImage::PhImage(PhImage &&) noexcept = default;
PhImage &PhImage::operator=(PhImage &&) noexcept = default;

int PhImage::width() const { return _impl->width; }
int PhImage::height() const { return _impl->height; }
PhImage::Format PhImage::format() const { return _impl->format; }
int PhImage::channels() const { return static_cast<int>(_impl->format); }
int PhImage::bytesPerPixel() const { return channels(); }

size_t PhImage::totalBytes() const {
  return static_cast<size_t>(_impl->width) * _impl->height * bytesPerPixel();
}

uint8_t *PhImage::data() { return _impl->pixelData.data(); }
const uint8_t *PhImage::data() const { return _impl->pixelData.data(); }

bool PhImage::isValid() const {
  return _impl->width > 0 && _impl->height > 0 &&
         _impl->format != Format::Unknown && !_impl->pixelData.empty();
}

bool PhImage::load(const char *filepath) {
  if (!filepath)
    return false;

  ImageType type = detectImageType(filepath);
  if (type == ImageType::Unknown) {
    std::cerr << "Error: Unsupported image format: " << filepath << std::endl;
    return false;
  }

  int width, height, channels;
  PhByteArray pixelData;
  bool success = false;

  if (type == ImageType::JPEG) {
    success = loadJPEG(filepath, pixelData, width, height, channels);
  } else if (type == ImageType::PNG) {
    success = loadPNG(filepath, pixelData, width, height, channels);
  }

  if (!success)
    return false;

  Format newFormat = Format::Unknown;
  switch (channels) {
  case 1:
    newFormat = Format::R8;
    break;
  case 3:
    newFormat = Format::RGB8;
    break;
  case 4:
    newFormat = Format::RGBA8;
    break;
  default:
    std::cerr << "Error: Unsupported channel count: " << channels << std::endl;
    return false;
  }

  _impl->pixelData = std::move(pixelData);
  _impl->width = width;
  _impl->height = height;
  _impl->format = newFormat;

  return true;
}

bool PhImage::load(const uint8_t *data, size_t size) {
  if (!data || size == 0)
    return false;

  ImageType type = detectImageTypeFromMemory(data, size);
  if (type == ImageType::Unknown) {
    std::cerr << "Error: Unsupported image format in memory" << std::endl;
    return false;
  }

  int width, height, channels;
  PhByteArray pixelData;
  bool success = false;

  if (type == ImageType::JPEG) {
    success = loadJPEGFromMemory(data, size, pixelData, width, height, channels);
  } else if (type == ImageType::PNG) {
    success = loadPNGFromMemory(data, size, pixelData, width, height, channels);
  }

  if (!success)
    return false;

  Format newFormat = Format::Unknown;
  switch (channels) {
  case 1:
    newFormat = Format::R8;
    break;
  case 3:
    newFormat = Format::RGB8;
    break;
  case 4:
    newFormat = Format::RGBA8;
    break;
  default:
    std::cerr << "Error: Unsupported channel count: " << channels << std::endl;
    return false;
  }

  _impl->pixelData = std::move(pixelData);
  _impl->width = width;
  _impl->height = height;
  _impl->format = newFormat;

  return true;
}

void PhImage::resize(int width, int height, Format format) {
  if (width <= 0 || height <= 0 || format == Format::Unknown) {
    clear();
    return;
  }

  if (width == _impl->width && height == _impl->height &&
      format == _impl->format) {
    return;
  }

  _impl->width = width;
  _impl->height = height;
  _impl->format = format;

  size_t size = static_cast<size_t>(width) * height * static_cast<int>(format);
  _impl->pixelData.resize(size);
  _impl->pixelData.fill(0);
}

void PhImage::fill(const PhColor &color) {
  if (!isValid())
    return;

  switch (_impl->format) {
  case Format::R8: {
    uint8_t gray = PhColor::floatToByte(color.r);
    _impl->pixelData.fill(gray);
    break;
  }
  case Format::RGB8:
    fill(PhColor::floatToByte(color.r), PhColor::floatToByte(color.g),
         PhColor::floatToByte(color.b));
    break;
  case Format::RGBA8:
    fill(PhColor::floatToByte(color.r), PhColor::floatToByte(color.g),
         PhColor::floatToByte(color.b), PhColor::floatToByte(color.a));
    break;
  default:
    break;
  }
}

void PhImage::fill(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  if (!isValid())
    return;

  uint8_t *ptr = _impl->pixelData.data();
  size_t pixelCount = _impl->width * _impl->height;

  switch (_impl->format) {
  case Format::R8:
    _impl->pixelData.fill(r);
    break;
  case Format::RGB8:
    for (size_t i = 0; i < pixelCount; ++i) {
      ptr[i * 3 + 0] = r;
      ptr[i * 3 + 1] = g;
      ptr[i * 3 + 2] = b;
    }
    break;
  case Format::RGBA8:
    for (size_t i = 0; i < pixelCount; ++i) {
      ptr[i * 4 + 0] = r;
      ptr[i * 4 + 1] = g;
      ptr[i * 4 + 2] = b;
      ptr[i * 4 + 3] = a;
    }
    break;
  default:
    break;
  }
}

PhColor PhImage::getPixel(int x, int y) const {
  if (!isValid() || x < 0 || x >= _impl->width || y < 0 || y >= _impl->height) {
    return PhColor::Transparent;
  }

  const uint8_t *ptr = _impl->pixelData.data();
  size_t index = (y * _impl->width + x) * bytesPerPixel();

  switch (_impl->format) {
  case Format::R8: {
    float gray = PhColor::byteToFloat(ptr[index]);
    return PhColor(gray, gray, gray, 1.0f);
  }
  case Format::RGB8:
    return PhColor(PhColor::byteToFloat(ptr[index]),
                   PhColor::byteToFloat(ptr[index + 1]),
                   PhColor::byteToFloat(ptr[index + 2]), 1.0f);
  case Format::RGBA8:
    return PhColor(PhColor::byteToFloat(ptr[index]),
                   PhColor::byteToFloat(ptr[index + 1]),
                   PhColor::byteToFloat(ptr[index + 2]),
                   PhColor::byteToFloat(ptr[index + 3]));
  default:
    return PhColor::Transparent;
  }
}

void PhImage::setPixel(int x, int y, const PhColor &color) {
  if (!isValid() || x < 0 || x >= _impl->width || y < 0 || y >= _impl->height) {
    return;
  }

  uint8_t *ptr = _impl->pixelData.data();
  size_t index = (y * _impl->width + x) * bytesPerPixel();

  switch (_impl->format) {
  case Format::R8:
    ptr[index] = PhColor::floatToByte(color.r);
    break;
  case Format::RGB8:
    ptr[index] = PhColor::floatToByte(color.r);
    ptr[index + 1] = PhColor::floatToByte(color.g);
    ptr[index + 2] = PhColor::floatToByte(color.b);
    break;
  case Format::RGBA8:
    ptr[index] = PhColor::floatToByte(color.r);
    ptr[index + 1] = PhColor::floatToByte(color.g);
    ptr[index + 2] = PhColor::floatToByte(color.b);
    ptr[index + 3] = PhColor::floatToByte(color.a);
    break;
  default:
    break;
  }
}

std::shared_ptr<PhImage> PhImage::createSolid(int width, int height,
                                              const PhColor &color) {
  auto image = std::make_shared<PhImage>(width, height, Format::RGBA8);
  image->fill(color);
  return image;
}

void PhImage::clear() {
  _impl->pixelData.clear();
  _impl->width = 0;
  _impl->height = 0;
  _impl->format = Format::Unknown;
}

// Registration
PH_REGISTRATION {
  PhType<PhImage>("PhImage")
      .constructor<>()
      .constructor<int, int, PhImage::Format>()
      .constructor<const char *>()
      .base_class<PhObject>()
      .begin_enum<PhImage::Format>("Format")
      .value("Unknown", PhImage::Format::Unknown)
      .value("R8", PhImage::Format::R8)
      .value("RGB8", PhImage::Format::RGB8)
      .value("RGBA8", PhImage::Format::RGBA8)
      .end_enum()
      .readonly_property("width", &PhImage::width)
      .readonly_property("height", &PhImage::height)
      .readonly_property("format", &PhImage::format)
      .readonly_property("channels", &PhImage::channels)
      .readonly_property("bytesPerPixel", &PhImage::bytesPerPixel)
      .readonly_property("totalBytes", &PhImage::totalBytes)
      .readonly_property("valid", &PhImage::isValid)
      .method("load", PhOverload<bool(const char *)>::of(&PhImage::load))
      .method("resize", &PhImage::resize)
      .method("fill", PhOverload<void(const PhColor &)>::of(&PhImage::fill))
      .method("fill", PhOverload<void(uint8_t, uint8_t, uint8_t, uint8_t)>::of(
                          &PhImage::fill))
      .method("getPixel", &PhImage::getPixel)
      .method("setPixel", &PhImage::setPixel)
      .method("clear", &PhImage::clear)
      .static_method("createSolid", &PhImage::createSolid);
}
