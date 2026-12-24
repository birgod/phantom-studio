#include "media/PhAvbFrame.hpp"

#include "core/PhYuvConversion.hpp"
#include "video/PhVideoFramePool.hpp"

#include <cstring>

PhYuvEncoding phAvbYuvEncoding(const avb_video_frame &frame) {
  PhYuvEncoding encoding;
  switch (frame.color_matrix) {
  case AVB_COLOR_MATRIX_BT601:
    encoding.matrix = PhYuvMatrix::BT601;
    break;
  case AVB_COLOR_MATRIX_BT709:
    encoding.matrix = PhYuvMatrix::BT709;
    break;
  case AVB_COLOR_MATRIX_BT2020_NCL:
    encoding.matrix = PhYuvMatrix::BT2020;
    break;
  default:
    encoding.matrix = phGuessYuvMatrix(frame.width, frame.height);
    break;
  }
  encoding.fullRange = frame.color_range == AVB_COLOR_RANGE_FULL;
  return encoding;
}

PhColorSpace phAvbColorSpace(const avb_video_frame &frame) {
  PhColorSpace space;
  if (frame.color_primaries == AVB_COLOR_PRIMARIES_BT2020)
    space.primaries = PhColorPrimaries::BT2020;
  if (frame.color_transfer == AVB_COLOR_TRANSFER_PQ)
    space.transfer = PhColorTransfer::Pq;
  else if (frame.color_transfer == AVB_COLOR_TRANSFER_HLG)
    space.transfer = PhColorTransfer::Hlg;
  return space;
}

std::shared_ptr<PhImage> phAvbFrameToYuv(const avb_video_frame &frame,
                                         PhVideoFramePool &pool) {
  const int w = frame.width;
  const int h = frame.height;
  const PhPixelFormat format =
      frame.format == AVB_PIXEL_FORMAT_NV12   ? PhPixelFormat::NV12
      : frame.format == AVB_PIXEL_FORMAT_P010 ? PhPixelFormat::P010
                                              : PhPixelFormat::Unknown;
  if (w <= 0 || h <= 0 || frame.memory_type != AVB_VIDEO_MEMORY_CPU ||
      format == PhPixelFormat::Unknown || frame.plane_count < 2 ||
      !frame.plane_data[0] || !frame.plane_data[1])
    return nullptr;

  auto image = pool.acquireImage(w, h, format);
  if (!image || !image->isValid())
    return nullptr;
  for (int plane = 0; plane < 2; ++plane) {
    const size_t rowBytes = phImageRowBytes(phImagePlaneWidth(w, format, plane),
                                            phImagePlaneFormat(format, plane));
    const int rows = phImagePlaneHeight(h, format, plane);
    const size_t srcStride =
        frame.plane_stride[plane] > 0
            ? static_cast<size_t>(frame.plane_stride[plane])
            : rowBytes;
    uint8_t *dst = image->data() + phImagePlaneOffset(w, h, format, plane);
    for (int y = 0; y < rows; ++y)
      std::memcpy(dst + y * rowBytes, frame.plane_data[plane] + y * srcStride,
                  rowBytes);
  }
  image->setYuvEncoding(phAvbYuvEncoding(frame));
  image->setColorSpace(phAvbColorSpace(frame));
  image->setLightCurve(nullptr); // a pooled one may have had another's
  return image;
}
