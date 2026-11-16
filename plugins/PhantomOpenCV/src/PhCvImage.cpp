#include "PhCvImage.hpp"

#include <core/PhImage.hpp>

#include <cstring>

namespace PhCv {

cv::Mat toMat(const PhImage &image) {
  if (!image.isValid())
    return {};

  int type = 0;
  switch (image.format()) {
  case PhPixelFormat::R8:
    type = CV_8UC1;
    break;
  case PhPixelFormat::RGB8:
    type = CV_8UC3;
    break;
  case PhPixelFormat::RGBA8:
    type = CV_8UC4;
    break;
  default:
    return {}; // float / BGR not supported here
  }

  cv::Mat mat(image.height(), image.width(), type);
  std::memcpy(mat.data, image.data(), image.totalBytes());
  return mat;
}

std::shared_ptr<PhImage> toImage(const cv::Mat &mat) {
  if (mat.empty() || mat.depth() != CV_8U)
    return nullptr;

  PhPixelFormat format;
  switch (mat.channels()) {
  case 1:
    format = PhPixelFormat::R8;
    break;
  case 3:
    format = PhPixelFormat::RGB8;
    break;
  case 4:
    format = PhPixelFormat::RGBA8;
    break;
  default:
    return nullptr;
  }

  auto image = std::make_shared<PhImage>(mat.cols, mat.rows, format);
  if (!image->isValid())
    return nullptr;

  const size_t rowBytes = static_cast<size_t>(mat.cols) * mat.channels();
  uint8_t *dst = image->data();
  for (int y = 0; y < mat.rows; ++y)
    std::memcpy(dst + y * rowBytes, mat.ptr(y), rowBytes);
  return image;
}

} // namespace PhCv
